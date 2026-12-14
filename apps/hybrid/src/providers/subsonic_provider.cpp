#include "subsonic_provider.hpp"

#include "crypto.hpp"
#include "http_client.hpp"

#include <stdexcept>

namespace sonit::hybrid {
namespace {

constexpr const char* kSubsonicApiVersion = "1.16.1";
constexpr const char* kSubsonicClient = "sonit";

Track normalize_song(const nlohmann::json& song) {
    Track track;
    if (song.contains("id")) {
        track.id = song["id"].is_string() ? song["id"].get<std::string>()
                                          : song["id"].dump();
    }
    track.title = song.value("title", std::string{});
    track.artist = song.value("artist", std::string{});
    track.album = song.value("album", std::string{});
    track.duration = song.value("duration", 0);
    return track;
}

} // namespace

SubsonicProvider::SubsonicProvider(const std::atomic<bool>* cancel)
    : cancel_(cancel) {
    const std::string raw_url =
        first_env({"SONIT_SUBSONIC_URL", "SONIT_NAVIDROME_URL"});
    if (raw_url.empty()) {
        throw std::invalid_argument(
            "SONIT_SUBSONIC_URL (or SONIT_NAVIDROME_URL) is required");
    }
    base_url_ = normalize_http_base_url(raw_url, "Subsonic server", "/rest");

    username_ = first_env({"SONIT_SUBSONIC_USER", "SONIT_NAVIDROME_USER"});
    if (username_.empty()) {
        throw std::invalid_argument(
            "SONIT_SUBSONIC_USER (or SONIT_NAVIDROME_USER) is required");
    }

    password_ =
        first_env({"SONIT_SUBSONIC_PASSWORD", "SONIT_NAVIDROME_PASSWORD"});
    token_ = env_var("SONIT_SUBSONIC_TOKEN");
    salt_ = env_var("SONIT_SUBSONIC_SALT");
    const std::string legacy = to_lower(env_var("SONIT_SUBSONIC_LEGACY_AUTH"));
    legacy_auth_ = (legacy == "1" || legacy == "true" || legacy == "yes");

    if (password_.empty() && (token_.empty() || salt_.empty())) {
        throw std::invalid_argument(
            "SONIT_SUBSONIC_PASSWORD (or SONIT_SUBSONIC_TOKEN + "
            "SONIT_SUBSONIC_SALT) is required");
    }

    stream_format_ = env_var("SONIT_SUBSONIC_FORMAT");
    max_bitrate_ = env_var("SONIT_SUBSONIC_BITRATE");
    timeout_ = parse_timeout_seconds();
    insecure_tls_ = insecure_tls_enabled();
}

std::string SubsonicProvider::summary() const {
    return "subsonic server " + base_url_ + " (user: " + username_ + ")";
}

std::vector<std::pair<std::string, std::string>> SubsonicProvider::auth_params(
    bool include_json_format) const {
    std::vector<std::pair<std::string, std::string>> params = {
        {"u", username_},
        {"v", kSubsonicApiVersion},
        {"c", kSubsonicClient},
    };
    if (include_json_format) params.emplace_back("f", "json");

    if (!password_.empty()) {
        if (legacy_auth_) {
            params.emplace_back("p", "enc:" + hex_encode(password_));
        } else {
            const std::string salt = random_hex(8);
            const std::string token = md5_hex(password_ + salt);
            params.emplace_back("t", token);
            params.emplace_back("s", salt);
        }
    } else {
        params.emplace_back("t", token_);
        params.emplace_back("s", salt_);
    }
    return params;
}

nlohmann::json SubsonicProvider::call(
    const std::string& endpoint,
    const std::vector<std::pair<std::string, std::string>>& extra) {
    auto params = auth_params(true);
    params.insert(params.end(), extra.begin(), extra.end());

    const std::string url =
        base_url_ + "/rest/" + endpoint + "?" + build_query(params);

    HttpRequestOptions opts;
    opts.headers = {{"Accept", "application/json"}};
    opts.timeout_seconds = timeout_;
    opts.insecure_tls = insecure_tls_;
    opts.cancel = cancel_;

    const HttpResponse resp = http_get(url, opts);
    if (resp.status < 200 || resp.status >= 300) {
        throw std::runtime_error("Subsonic HTTP " +
                                 std::to_string(resp.status) + " on " +
                                 endpoint);
    }

    nlohmann::json payload;
    try {
        payload = nlohmann::json::parse(resp.body);
    } catch (const nlohmann::json::exception& err) {
        throw std::runtime_error(std::string("Subsonic returned invalid JSON: ") +
                                 err.what());
    }

    if (!payload.is_object() || !payload.contains("subsonic-response") ||
        !payload["subsonic-response"].is_object()) {
        throw std::runtime_error("unexpected Subsonic response shape");
    }

    const auto& env = payload["subsonic-response"];
    if (env.value("status", std::string{}) != "ok") {
        std::string message = "request failed";
        if (env.contains("error") && env["error"].is_object()) {
            const auto& err = env["error"];
            message = err.value("message", message);
            if (err.contains("code")) {
                message += " (code " + err["code"].dump() + ")";
            }
        }
        throw std::runtime_error("Subsonic error: " + message);
    }
    return env;
}

void SubsonicProvider::remember_tracks(const std::vector<Track>& tracks) {
    std::lock_guard lock(cache_mutex_);
    if (titles_.size() > 4096) titles_.clear();
    for (const auto& t : tracks) {
        if (!t.id.empty() && !t.title.empty()) titles_[t.id] = t.title;
    }
}

PingResult SubsonicProvider::ping() {
    const auto data = call("ping.view");
    PingResult res;
    res.pong = true;
    res.provider = name();
    res.playback_mode = "mpv";
    res.detail = base_url_;
    res.version = data.value("serverVersion", data.value("version", std::string{}));
    return res;
}

std::vector<Track> SubsonicProvider::search(const std::string& query,
                                            int limit) {
    const int bounded = clamp_limit(limit);
    const std::string cleaned = trim(query);
    nlohmann::json songs = nlohmann::json::array();

    if (!cleaned.empty()) {
        const auto data = call(
            "search3.view",
            {{"query", cleaned},
             {"songCount", std::to_string(bounded)},
             {"artistCount", "0"},
             {"albumCount", "0"}});
        if (data.contains("searchResult3") &&
            data["searchResult3"].is_object() &&
            data["searchResult3"].contains("song") &&
            data["searchResult3"]["song"].is_array()) {
            songs = data["searchResult3"]["song"];
        }
    } else {
        try {
            const auto data = call(
                "search3.view",
                {{"query", ""},
                 {"songCount", std::to_string(bounded)},
                 {"artistCount", "0"},
                 {"albumCount", "0"}});
            if (data.contains("searchResult3") &&
                data["searchResult3"].is_object() &&
                data["searchResult3"].contains("song") &&
                data["searchResult3"]["song"].is_array()) {
                songs = data["searchResult3"]["song"];
            }
        } catch (const std::exception&) {
            songs = nlohmann::json::array();
        }
        if (songs.empty()) {
            const auto data =
                call("getRandomSongs.view", {{"size", std::to_string(bounded)}});
            if (data.contains("randomSongs") &&
                data["randomSongs"].is_object() &&
                data["randomSongs"].contains("song") &&
                data["randomSongs"]["song"].is_array()) {
                songs = data["randomSongs"]["song"];
            }
        }
    }

    std::vector<Track> tracks;
    for (const auto& item : songs) {
        if (!item.is_object()) continue;
        Track track = normalize_song(item);
        if (!track.id.empty()) {
            tracks.push_back(std::move(track));
            if (static_cast<int>(tracks.size()) >= bounded) break;
        }
    }
    remember_tracks(tracks);
    return tracks;
}

std::vector<Playlist> SubsonicProvider::playlists() {
    const auto data = call("getPlaylists.view");
    std::vector<Playlist> out;
    if (data.contains("playlists") && data["playlists"].is_object() &&
        data["playlists"].contains("playlist") &&
        data["playlists"]["playlist"].is_array()) {
        for (const auto& item : data["playlists"]["playlist"]) {
            if (!item.is_object() || !item.contains("id")) continue;
            Playlist pl;
            pl.id = item["id"].is_string() ? item["id"].get<std::string>()
                                           : item["id"].dump();
            pl.name = item.value("name", std::string{});
            pl.track_count = item.value("songCount", 0);
            if (!pl.id.empty()) out.push_back(std::move(pl));
        }
    }
    return out;
}

std::vector<Track> SubsonicProvider::playlist_tracks(
    const std::string& playlist_id, int limit) {
    const std::string clean_id = validate_remote_id(playlist_id, "playlist_id");
    const int bounded = clamp_limit(limit);
    const auto data = call("getPlaylist.view", {{"id", clean_id}});
    std::vector<Track> tracks;
    if (data.contains("playlist") && data["playlist"].is_object() &&
        data["playlist"].contains("entry") &&
        data["playlist"]["entry"].is_array()) {
        for (const auto& item : data["playlist"]["entry"]) {
            if (!item.is_object()) continue;
            Track track = normalize_song(item);
            if (!track.id.empty()) {
                tracks.push_back(std::move(track));
                if (static_cast<int>(tracks.size()) >= bounded) break;
            }
        }
    }
    remember_tracks(tracks);
    return tracks;
}

ResolveResult SubsonicProvider::resolve(const std::string& track_id) {
    const std::string clean_id = validate_remote_id(track_id, "track_id");

    std::string title;
    {
        std::lock_guard lock(cache_mutex_);
        if (auto it = titles_.find(clean_id); it != titles_.end()) {
            title = it->second;
        }
    }
    if (title.empty()) {
        try {
            const auto data = call("getSong.view", {{"id", clean_id}});
            if (data.contains("song") && data["song"].is_object()) {
                title = data["song"].value("title", std::string{});
                if (!title.empty()) {
                    std::lock_guard lock(cache_mutex_);
                    titles_[clean_id] = title;
                }
            }
        } catch (const std::exception&) {
            title = clean_id;
        }
    }

    auto params = auth_params(false);
    params.emplace_back("id", clean_id);
    if (!stream_format_.empty()) params.emplace_back("format", stream_format_);
    if (!max_bitrate_.empty()) params.emplace_back("maxBitRate", max_bitrate_);

    const std::string url =
        base_url_ + "/rest/stream.view?" + build_query(params);
    return {url, title.empty() ? clean_id : title, "stream"};
}

} // namespace sonit::hybrid


#include "jellyfin_provider.hpp"

#include "http_client.hpp"

#include <cstdint>
#include <stdexcept>

namespace sonit::hybrid {
namespace {

constexpr const char* kClientAuthPrefix =
    "MediaBrowser Client=\"SONIT\", Device=\"SONIT\", "
    "DeviceId=\"sonit-hybrid\", Version=\"0.1.0\"";

Track normalize_item(const nlohmann::json& item) {
    Track track;
    track.id = item.value("Id", std::string{});
    track.title = item.value("Name", std::string{});
    if (item.contains("Artists") && item["Artists"].is_array() &&
        !item["Artists"].empty()) {
        for (const auto& a : item["Artists"]) {
            if (!a.is_string()) continue;
            if (!track.artist.empty()) track.artist += ", ";
            track.artist += a.get<std::string>();
        }
    } else {
        track.artist = item.value("AlbumArtist", std::string{});
    }
    track.album = item.value("Album", std::string{});
    const auto ticks = item.value("RunTimeTicks", std::int64_t{0});
    track.duration =
        ticks > 0 ? static_cast<int>(ticks / 10000000LL) : 0;
    return track;
}

} // namespace

JellyfinProvider::JellyfinProvider(const std::atomic<bool>* cancel)
    : cancel_(cancel) {
    const std::string raw_url = env_var("SONIT_JELLYFIN_URL");
    if (raw_url.empty()) {
        throw std::invalid_argument("SONIT_JELLYFIN_URL is required");
    }
    base_url_ = normalize_http_base_url(raw_url, "Jellyfin server");

    api_key_ = first_env({"SONIT_JELLYFIN_API_KEY", "SONIT_JELLYFIN_TOKEN"});
    user_id_ = env_var("SONIT_JELLYFIN_USER_ID");
    username_ = env_var("SONIT_JELLYFIN_USER");
    const auto pw_opt = env_var_opt("SONIT_JELLYFIN_PASSWORD");
    if (pw_opt.has_value()) password_ = *pw_opt;
    has_password_auth_ = !username_.empty() && pw_opt.has_value();

    if (api_key_.empty() && !has_password_auth_) {
        throw std::invalid_argument(
            "SONIT_JELLYFIN_API_KEY (or SONIT_JELLYFIN_USER + "
            "SONIT_JELLYFIN_PASSWORD) is required");
    }

    container_ = env_var("SONIT_JELLYFIN_CONTAINER");
    max_bitrate_ = env_var("SONIT_JELLYFIN_BITRATE");
    timeout_ = parse_timeout_seconds();
    insecure_tls_ = insecure_tls_enabled();
}

std::string JellyfinProvider::summary() const {
    return "jellyfin server " + base_url_;
}

std::vector<std::pair<std::string, std::string>> JellyfinProvider::headers(
    const std::string& token) const {
    std::string auth = kClientAuthPrefix;
    if (!token.empty()) auth += ", Token=\"" + token + "\"";
    std::vector<std::pair<std::string, std::string>> h = {
        {"Accept", "application/json"},
        {"Authorization", auth},
    };
    if (!token.empty()) h.emplace_back("X-Emby-Token", token);
    return h;
}

nlohmann::json JellyfinProvider::request_json(
    const std::string& path,
    const std::vector<std::pair<std::string, std::string>>& params,
    const std::string& token, const nlohmann::json* post_body) {
    std::string url = base_url_ + path;
    if (!params.empty()) url += "?" + build_query(params);

    HttpRequestOptions opts;
    opts.headers = headers(token);
    opts.timeout_seconds = timeout_;
    opts.insecure_tls = insecure_tls_;
    opts.cancel = cancel_;

    HttpResponse resp;
    if (post_body != nullptr) {
        opts.headers.emplace_back("Content-Type", "application/json");
        resp = http_post(url, post_body->dump(), opts);
    } else {
        resp = http_get(url, opts);
    }

    if (resp.status < 200 || resp.status >= 300) {
        throw std::runtime_error("Jellyfin HTTP " +
                                 std::to_string(resp.status) + " on " + path);
    }
    if (trim(resp.body).empty()) return nlohmann::json::object();

    try {
        return nlohmann::json::parse(resp.body);
    } catch (const nlohmann::json::exception& err) {
        throw std::runtime_error(std::string("Jellyfin returned invalid JSON: ") +
                                 err.what());
    }
}

std::pair<std::string, std::string> JellyfinProvider::ensure_auth() {
    std::lock_guard lock(auth_mutex_);
    if (!api_key_.empty() && !user_id_.empty()) {
        return {api_key_, user_id_};
    }

    if (api_key_.empty()) {
        const nlohmann::json body = {{"Username", username_},
                                     {"Pw", password_}};
        const auto resp =
            request_json("/Users/AuthenticateByName", {}, "", &body);
        if (!resp.is_object()) {
            throw std::runtime_error(
                "unexpected Jellyfin authentication response");
        }
        const std::string token = resp.value("AccessToken", std::string{});
        std::string uid;
        if (resp.contains("User") && resp["User"].is_object()) {
            uid = resp["User"].value("Id", std::string{});
        }
        if (token.empty() || uid.empty()) {
            throw std::runtime_error(
                "Jellyfin authentication did not return a token and user id");
        }
        api_key_ = token;
        user_id_ = uid;
        return {api_key_, user_id_};
    }

    try {
        const auto me = request_json("/Users/Me", {}, api_key_);
        if (me.is_object() && me.contains("Id") && me["Id"].is_string()) {
            user_id_ = me["Id"].get<std::string>();
            if (!user_id_.empty()) return {api_key_, user_id_};
        }
    } catch (const std::exception&) {
    }

    const auto users = request_json("/Users", {}, api_key_);
    if (users.is_array() && !users.empty()) {
        const nlohmann::json* chosen = nullptr;
        if (!username_.empty()) {
            const std::string lowered = to_lower(username_);
            for (const auto& u : users) {
                if (u.is_object() &&
                    to_lower(u.value("Name", std::string{})) == lowered) {
                    chosen = &u;
                    break;
                }
            }
        }
        if (!chosen) chosen = &users.front();
        if (chosen->is_object()) {
            user_id_ = chosen->value("Id", std::string{});
            if (!user_id_.empty()) return {api_key_, user_id_};
        }
    }

    throw std::runtime_error(
        "could not determine Jellyfin user id; set SONIT_JELLYFIN_USER_ID");
}

void JellyfinProvider::remember_tracks(const std::vector<Track>& tracks) {
    std::lock_guard lock(cache_mutex_);
    if (titles_.size() > 4096) titles_.clear();
    for (const auto& t : tracks) {
        if (!t.id.empty() && !t.title.empty()) titles_[t.id] = t.title;
    }
}

PingResult JellyfinProvider::ping() {
    const auto info = request_json("/System/Info/Public");
    const auto [token, uid] = ensure_auth();
    (void)request_json("/Users/" + url_encode(uid), {}, token);

    PingResult res;
    res.pong = true;
    res.provider = name();
    res.playback_mode = "mpv";
    res.detail = base_url_;
    if (info.is_object()) {
        res.version = info.value("Version", std::string{});
    }
    return res;
}

std::vector<Track> JellyfinProvider::search(const std::string& query,
                                            int limit) {
    const auto [token, uid] = ensure_auth();
    const int bounded = clamp_limit(limit);
    std::vector<std::pair<std::string, std::string>> params = {
        {"IncludeItemTypes", "Audio"},
        {"Recursive", "true"},
        {"Limit", std::to_string(bounded)},
        {"SortBy", "SortName"},
        {"SortOrder", "Ascending"},
    };
    const std::string cleaned = trim(query);
    if (!cleaned.empty()) params.emplace_back("SearchTerm", cleaned);

    const auto payload =
        request_json("/Users/" + url_encode(uid) + "/Items", params, token);
    std::vector<Track> tracks;
    if (payload.is_object() && payload.contains("Items") &&
        payload["Items"].is_array()) {
        for (const auto& item : payload["Items"]) {
            if (!item.is_object()) continue;
            Track track = normalize_item(item);
            if (!track.id.empty()) {
                tracks.push_back(std::move(track));
                if (static_cast<int>(tracks.size()) >= bounded) break;
            }
        }
    }
    remember_tracks(tracks);
    return tracks;
}

std::vector<Playlist> JellyfinProvider::playlists() {
    const auto [token, uid] = ensure_auth();
    const auto payload = request_json(
        "/Users/" + url_encode(uid) + "/Items",
        {{"IncludeItemTypes", "Playlist"},
         {"Recursive", "true"},
         {"Fields", "ChildCount"}},
        token);
    std::vector<Playlist> out;
    if (payload.is_object() && payload.contains("Items") &&
        payload["Items"].is_array()) {
        for (const auto& item : payload["Items"]) {
            if (!item.is_object()) continue;
            Playlist pl;
            pl.id = item.value("Id", std::string{});
            pl.name = item.value("Name", std::string{});
            pl.track_count = item.value("ChildCount", 0);
            if (!pl.id.empty()) out.push_back(std::move(pl));
        }
    }
    return out;
}

std::vector<Track> JellyfinProvider::playlist_tracks(
    const std::string& playlist_id, int limit) {
    const std::string clean_id = validate_remote_id(playlist_id, "playlist_id");
    const auto [token, uid] = ensure_auth();
    const int bounded = clamp_limit(limit);
    const auto payload = request_json(
        "/Playlists/" + url_encode(clean_id) + "/Items",
        {{"UserId", uid}, {"Limit", std::to_string(bounded)}}, token);
    std::vector<Track> tracks;
    if (payload.is_object() && payload.contains("Items") &&
        payload["Items"].is_array()) {
        for (const auto& item : payload["Items"]) {
            if (!item.is_object()) continue;
            Track track = normalize_item(item);
            if (!track.id.empty()) {
                tracks.push_back(std::move(track));
                if (static_cast<int>(tracks.size()) >= bounded) break;
            }
        }
    }
    remember_tracks(tracks);
    return tracks;
}

ResolveResult JellyfinProvider::resolve(const std::string& track_id) {
    const std::string clean_id = validate_remote_id(track_id, "track_id");
    const auto [token, uid] = ensure_auth();

    std::string title;
    {
        std::lock_guard lock(cache_mutex_);
        if (auto it = titles_.find(clean_id); it != titles_.end()) {
            title = it->second;
        }
    }

    const std::string quoted = url_encode(clean_id);
    std::string url;
    if (!container_.empty() || !max_bitrate_.empty()) {
        std::vector<std::pair<std::string, std::string>> params = {
            {"UserId", uid},
            {"DeviceId", "sonit-hybrid"},
            {"api_key", token},
        };
        if (!container_.empty()) params.emplace_back("container", container_);
        if (!max_bitrate_.empty())
            params.emplace_back("maxStreamingBitrate", max_bitrate_);
        url = base_url_ + "/Audio/" + quoted + "/universal?" +
              build_query(params);
    } else {
        url = base_url_ + "/Audio/" + quoted + "/stream?" +
              build_query({{"static", "true"}, {"api_key", token}});
    }

    return {url, title.empty() ? clean_id : title, "stream"};
}

} // namespace sonit::hybrid


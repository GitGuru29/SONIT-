#include "youtube_music_provider.hpp"

#include "http_client.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace sonit::hybrid {
namespace {

constexpr const char* kDefaultYouTubeApiBase =
    "https://www.googleapis.com/youtube/v3";

} // namespace

int parse_iso8601_duration(std::string_view raw) {
    const std::string cleaned = trim(raw);
    if (cleaned.size() < 3 || cleaned[0] != 'P' || cleaned[1] != 'T') return 0;

    int total = 0;
    int current = 0;
    bool have_digit = false;
    for (std::size_t i = 2; i < cleaned.size(); ++i) {
        const char ch = cleaned[i];
        if (std::isdigit(static_cast<unsigned char>(ch))) {
            current = current * 10 + (ch - '0');
            have_digit = true;
        } else if (have_digit && (ch == 'H' || ch == 'M' || ch == 'S')) {
            if (ch == 'H') total += current * 3600;
            else if (ch == 'M') total += current * 60;
            else total += current;
            current = 0;
            have_digit = false;
        } else {
            return 0;
        }
    }
    return have_digit ? 0 : total;
}

std::string clean_youtube_artist(std::string_view channel_title) {
    std::string cleaned = trim(channel_title);
    constexpr std::string_view suffix = " - Topic";
    if (cleaned.size() > suffix.size() && cleaned.ends_with(suffix)) {
        cleaned = trim(cleaned.substr(0, cleaned.size() - suffix.size()));
    }
    return cleaned;
}

std::string official_youtube_music_url(const std::string& video_id) {
    return "https://music.youtube.com/watch?v=" + url_encode(video_id);
}

YouTubeMusicProvider::YouTubeMusicProvider(const std::atomic<bool>* cancel)
    : api_base_(env_var("SONIT_YOUTUBE_API_BASE")),
      timeout_(parse_timeout_seconds()),
      insecure_tls_(insecure_tls_enabled()),
      cancel_(cancel),
      auth_(cancel) {
    if (api_base_.empty()) api_base_ = kDefaultYouTubeApiBase;
    while (!api_base_.empty() && api_base_.back() == '/') api_base_.pop_back();
}

std::string YouTubeMusicProvider::summary() const {
    return "YouTube Data API v3 companion";
}

nlohmann::json YouTubeMusicProvider::api_get(
    const std::string& path,
    const std::vector<std::pair<std::string, std::string>>& params) {
    const std::string token = auth_.get_access_token();
    return api_get_with_token(path, params, token, true);
}

nlohmann::json YouTubeMusicProvider::api_get_with_token(
    const std::string& path,
    const std::vector<std::pair<std::string, std::string>>& params,
    const std::string& token, bool allow_retry) {
    std::string clean_path = path;
    while (!clean_path.empty() && clean_path.front() == '/') {
        clean_path.erase(clean_path.begin());
    }
    const std::string url =
        api_base_ + "/" + clean_path + "?" + build_query(params);

    HttpRequestOptions opts;
    opts.headers = {
        {"Authorization", "Bearer " + token},
        {"Accept", "application/json"},
    };
    opts.timeout_seconds = timeout_;
    opts.insecure_tls = insecure_tls_;
    opts.cancel = cancel_;

    const HttpResponse resp = http_get(url, opts);
    if (resp.status == 401 && allow_retry) {
        const std::string fresh = auth_.get_access_token(true);
        return api_get_with_token(path, params, fresh, false);
    }
    if (resp.status < 200 || resp.status >= 300) {
        std::string detail;
        try {
            const auto err = nlohmann::json::parse(resp.body);
            if (err.is_object() && err.contains("error") &&
                err["error"].is_object()) {
                detail = err["error"].value("message", std::string{});
            }
        } catch (...) {
        }
        const std::string suffix = detail.empty() ? "" : (": " + detail);
        throw std::runtime_error("YouTube API HTTP " +
                                 std::to_string(resp.status) + " on " + path +
                                 suffix);
    }

    try {
        const auto payload = nlohmann::json::parse(resp.body);
        if (!payload.is_object()) {
            throw std::runtime_error("unexpected YouTube API response shape");
        }
        return payload;
    } catch (const nlohmann::json::exception& err) {
        throw std::runtime_error(
            std::string("YouTube API returned invalid JSON: ") + err.what());
    }
}

void YouTubeMusicProvider::remember_tracks(const std::vector<Track>& tracks) {
    std::lock_guard lock(cache_mutex_);
    if (titles_.size() > 4096) titles_.clear();
    for (const auto& t : tracks) {
        if (!t.id.empty() && !t.title.empty()) titles_[t.id] = t.title;
    }
}

PingResult YouTubeMusicProvider::ping() {
    const auto data = api_get("channels", {{"part", "snippet"}, {"mine", "true"}});
    std::string channel_title;
    if (data.contains("items") && data["items"].is_array() &&
        !data["items"].empty() && data["items"][0].is_object() &&
        data["items"][0].contains("snippet") &&
        data["items"][0]["snippet"].is_object()) {
        channel_title = data["items"][0]["snippet"].value("title", std::string{});
    }
    const auto info = auth_.account_info();
    std::string display = !info.email.empty()
                              ? info.email
                              : (!channel_title.empty() ? channel_title
                                                        : info.name);

    PingResult res;
    res.pong = true;
    res.provider = name();
    res.playback_mode = playback_mode();
    res.account = std::move(display);
    res.channel = std::move(channel_title);
    res.detail = api_base_;
    return res;
}

std::vector<Track> YouTubeMusicProvider::liked_songs(int limit) {
    const int bounded = clamp_limit(limit);
    std::vector<Track> tracks;
    std::string page_token;

    while (static_cast<int>(tracks.size()) < bounded) {
        const int page_size =
            std::min(50, bounded - static_cast<int>(tracks.size()));
        std::vector<std::pair<std::string, std::string>> params = {
            {"part", "snippet,contentDetails"},
            {"myRating", "like"},
            {"maxResults", std::to_string(page_size)},
        };
        if (!page_token.empty()) params.emplace_back("pageToken", page_token);

        const auto data = api_get("videos", params);
        if (data.contains("items") && data["items"].is_array()) {
            for (const auto& item : data["items"]) {
                if (!item.is_object()) continue;
                const std::string vid = trim(item.value("id", std::string{}));
                if (vid.empty()) continue;

                Track track;
                track.id = vid;
                if (item.contains("snippet") && item["snippet"].is_object()) {
                    const auto& s = item["snippet"];
                    track.title = s.value("title", std::string{});
                    track.artist =
                        clean_youtube_artist(s.value("channelTitle", std::string{}));
                }
                if (item.contains("contentDetails") &&
                    item["contentDetails"].is_object()) {
                    track.duration = parse_iso8601_duration(
                        item["contentDetails"].value("duration", std::string{}));
                }
                track.album = "Liked Songs";
                track.url = official_youtube_music_url(vid);
                tracks.push_back(std::move(track));
            }
        }
        page_token = data.value("nextPageToken", std::string{});
        if (page_token.empty()) break;
    }

    remember_tracks(tracks);
    if (static_cast<int>(tracks.size()) > bounded) tracks.resize(bounded);
    return tracks;
}

std::vector<Track> YouTubeMusicProvider::search(const std::string& query,
                                                int limit) {
    const int bounded = clamp_limit(limit);
    const std::string cleaned = trim(query);
    if (cleaned.empty()) return liked_songs(bounded);

    const auto data = api_get(
        "search",
        {{"part", "snippet"},
         {"type", "video"},
         {"videoCategoryId", "10"},
         {"q", cleaned},
         {"maxResults", std::to_string(std::min(50, bounded))}});

    std::vector<Track> tracks;
    if (data.contains("items") && data["items"].is_array()) {
        for (const auto& item : data["items"]) {
            if (!item.is_object()) continue;
            std::string vid;
            if (item.contains("id")) {
                if (item["id"].is_object()) {
                    vid = trim(item["id"].value("videoId", std::string{}));
                } else if (item["id"].is_string()) {
                    vid = trim(item["id"].get<std::string>());
                }
            }
            if (vid.empty()) continue;

            Track track;
            track.id = vid;
            if (item.contains("snippet") && item["snippet"].is_object()) {
                const auto& s = item["snippet"];
                track.title = s.value("title", std::string{});
                track.artist =
                    clean_youtube_artist(s.value("channelTitle", std::string{}));
            }
            track.album = "YouTube Music";
            track.url = official_youtube_music_url(vid);
            tracks.push_back(std::move(track));
        }
    }
    remember_tracks(tracks);
    if (static_cast<int>(tracks.size()) > bounded) tracks.resize(bounded);
    return tracks;
}

std::vector<Playlist> YouTubeMusicProvider::playlists() {
    std::vector<Playlist> result;
    result.push_back({"LL", "Liked Songs", 0});

    const auto data = api_get(
        "playlists",
        {{"part", "snippet,contentDetails"},
         {"mine", "true"},
         {"maxResults", "50"}});
    if (data.contains("items") && data["items"].is_array()) {
        for (const auto& item : data["items"]) {
            if (!item.is_object()) continue;
            const std::string pid = trim(item.value("id", std::string{}));
            if (pid.empty()) continue;
            Playlist pl;
            pl.id = pid;
            if (item.contains("snippet") && item["snippet"].is_object()) {
                pl.name = item["snippet"].value("title", std::string{});
            }
            if (item.contains("contentDetails") &&
                item["contentDetails"].is_object()) {
                pl.track_count = item["contentDetails"].value("itemCount", 0);
            }
            result.push_back(std::move(pl));
        }
    }
    return result;
}

std::vector<Track> YouTubeMusicProvider::playlist_tracks(
    const std::string& playlist_id, int limit) {
    const std::string clean_id = validate_remote_id(playlist_id, "playlist_id");
    const int bounded = clamp_limit(limit);
    if (clean_id == "LL") return liked_songs(bounded);

    std::vector<Track> tracks;
    std::string page_token;
    while (static_cast<int>(tracks.size()) < bounded) {
        const int page_size =
            std::min(50, bounded - static_cast<int>(tracks.size()));
        std::vector<std::pair<std::string, std::string>> params = {
            {"part", "snippet,contentDetails"},
            {"playlistId", clean_id},
            {"maxResults", std::to_string(page_size)},
        };
        if (!page_token.empty()) params.emplace_back("pageToken", page_token);

        const auto data = api_get("playlistItems", params);
        if (data.contains("items") && data["items"].is_array()) {
            for (const auto& item : data["items"]) {
                if (!item.is_object()) continue;
                std::string vid;
                std::string title;
                std::string artist;
                if (item.contains("snippet") && item["snippet"].is_object()) {
                    const auto& s = item["snippet"];
                    title = s.value("title", std::string{});
                    if (s.contains("resourceId") && s["resourceId"].is_object()) {
                        vid = trim(s["resourceId"].value("videoId", std::string{}));
                    }
                    const std::string owner =
                        s.value("videoOwnerChannelTitle", std::string{});
                    artist = clean_youtube_artist(
                        !owner.empty() ? owner
                                       : s.value("channelTitle", std::string{}));
                }
                if (vid.empty() && item.contains("contentDetails") &&
                    item["contentDetails"].is_object()) {
                    vid = trim(
                        item["contentDetails"].value("videoId", std::string{}));
                }
                if (vid.empty()) continue;

                Track track;
                track.id = vid;
                track.title = std::move(title);
                track.artist = std::move(artist);
                track.url = official_youtube_music_url(vid);
                tracks.push_back(std::move(track));
            }
        }
        page_token = data.value("nextPageToken", std::string{});
        if (page_token.empty()) break;
    }

    remember_tracks(tracks);
    if (static_cast<int>(tracks.size()) > bounded) tracks.resize(bounded);
    return tracks;
}

ResolveResult YouTubeMusicProvider::resolve(const std::string& track_id) {
    const std::string clean_id = validate_remote_id(track_id, "track_id");
    std::string title;
    {
        std::lock_guard lock(cache_mutex_);
        if (auto it = titles_.find(clean_id); it != titles_.end()) {
            title = it->second;
        }
    }
    return {official_youtube_music_url(clean_id),
            title.empty() ? clean_id : title, "handoff"};
}

} // namespace sonit::hybrid


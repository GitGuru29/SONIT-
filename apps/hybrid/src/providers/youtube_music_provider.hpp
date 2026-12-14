#pragma once

#include "google_auth.hpp"
#include "provider.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sonit::hybrid {

int parse_iso8601_duration(std::string_view raw);
std::string clean_youtube_artist(std::string_view channel_title);
std::string official_youtube_music_url(const std::string& video_id);

class YouTubeMusicProvider final : public Provider {
public:
    explicit YouTubeMusicProvider(const std::atomic<bool>* cancel = nullptr);

    std::string name() const override { return "youtube_music"; }
    std::string playback_mode() const override { return "handoff_mpris"; }
    std::string summary() const override;

    PingResult ping() override;
    std::vector<Track> search(const std::string& query, int limit = 50) override;
    std::vector<Track> liked_songs(int limit = 50) override;
    std::vector<Playlist> playlists() override;
    std::vector<Track> playlist_tracks(const std::string& playlist_id,
                                       int limit = 200) override;
    ResolveResult resolve(const std::string& track_id) override;

private:
    nlohmann::json api_get(
        const std::string& path,
        const std::vector<std::pair<std::string, std::string>>& params);
    nlohmann::json api_get_with_token(
        const std::string& path,
        const std::vector<std::pair<std::string, std::string>>& params,
        const std::string& token, bool allow_retry);
    void remember_tracks(const std::vector<Track>& tracks);

    std::string api_base_;
    long timeout_{15};
    bool insecure_tls_{false};
    const std::atomic<bool>* cancel_{nullptr};
    GoogleAuthManager auth_;

    std::mutex cache_mutex_;
    std::unordered_map<std::string, std::string> titles_;
};

} // namespace sonit::hybrid


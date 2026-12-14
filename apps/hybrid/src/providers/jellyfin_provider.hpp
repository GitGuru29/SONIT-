#pragma once

#include "provider.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sonit::hybrid {

class JellyfinProvider final : public Provider {
public:
    explicit JellyfinProvider(const std::atomic<bool>* cancel = nullptr);

    std::string name() const override { return "jellyfin"; }
    std::string summary() const override;

    PingResult ping() override;
    std::vector<Track> search(const std::string& query, int limit = 50) override;
    std::vector<Playlist> playlists() override;
    std::vector<Track> playlist_tracks(const std::string& playlist_id,
                                       int limit = 200) override;
    ResolveResult resolve(const std::string& track_id) override;

private:
    std::vector<std::pair<std::string, std::string>> headers(
        const std::string& token = {}) const;
    nlohmann::json request_json(
        const std::string& path,
        const std::vector<std::pair<std::string, std::string>>& params = {},
        const std::string& token = {},
        const nlohmann::json* post_body = nullptr);
    std::pair<std::string, std::string> ensure_auth();
    void remember_tracks(const std::vector<Track>& tracks);

    std::string base_url_;
    std::string api_key_;
    std::string user_id_;
    std::string username_;
    std::string password_;
    bool has_password_auth_{false};
    std::string container_;
    std::string max_bitrate_;
    long timeout_{15};
    bool insecure_tls_{false};
    const std::atomic<bool>* cancel_{nullptr};

    std::mutex auth_mutex_;
    std::mutex cache_mutex_;
    std::unordered_map<std::string, std::string> titles_;
};

} // namespace sonit::hybrid


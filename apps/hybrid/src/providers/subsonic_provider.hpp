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

class SubsonicProvider final : public Provider {
public:
    explicit SubsonicProvider(const std::atomic<bool>* cancel = nullptr);

    std::string name() const override { return "subsonic"; }
    std::string summary() const override;

    PingResult ping() override;
    std::vector<Track> search(const std::string& query, int limit = 50) override;
    std::vector<Playlist> playlists() override;
    std::vector<Track> playlist_tracks(const std::string& playlist_id,
                                       int limit = 200) override;
    ResolveResult resolve(const std::string& track_id) override;

private:
    std::vector<std::pair<std::string, std::string>> auth_params(
        bool include_json_format = true) const;
    nlohmann::json call(
        const std::string& endpoint,
        const std::vector<std::pair<std::string, std::string>>& extra = {});
    void remember_tracks(const std::vector<Track>& tracks);

    std::string base_url_;
    std::string username_;
    std::string password_;
    std::string token_;
    std::string salt_;
    bool legacy_auth_{false};
    std::string stream_format_;
    std::string max_bitrate_;
    long timeout_{15};
    bool insecure_tls_{false};
    const std::atomic<bool>* cancel_{nullptr};

    std::mutex cache_mutex_;
    std::unordered_map<std::string, std::string> titles_;
};

} // namespace sonit::hybrid


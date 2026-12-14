#pragma once

#include "provider.hpp"

#include <filesystem>
#include <unordered_map>
#include <vector>

namespace sonit::hybrid {

class LocalProvider final : public Provider {
public:
    explicit LocalProvider(std::filesystem::path root = {});

    std::string name() const override { return "local"; }
    std::string summary() const override;

    PingResult ping() override;
    std::vector<Track> search(const std::string& query, int limit = 50) override;
    std::vector<Playlist> playlists() override;
    std::vector<Track> playlist_tracks(const std::string& playlist_id,
                                       int limit = 200) override;
    ResolveResult resolve(const std::string& track_id) override;

private:
    std::filesystem::path root_;
    std::vector<Track> tracks_;
    std::unordered_map<std::string, std::size_t> index_by_id_;
};

} // namespace sonit::hybrid


#pragma once

#include "common.hpp"

#include <string>
#include <vector>

namespace sonit::hybrid {

class Provider {
public:
    virtual ~Provider() = default;

    virtual std::string name() const = 0;
    virtual std::string playback_mode() const { return "mpv"; }
    virtual std::string summary() const { return name(); }

    virtual PingResult ping() = 0;
    virtual std::vector<Track> search(const std::string& query, int limit = 50) = 0;
    virtual std::vector<Track> liked_songs(int limit = 50) {
        return search("", limit);
    }
    virtual std::vector<Playlist> playlists() = 0;
    virtual std::vector<Track> playlist_tracks(const std::string& playlist_id,
                                               int limit = 200) = 0;
    virtual ResolveResult resolve(const std::string& track_id) = 0;
};

} // namespace sonit::hybrid


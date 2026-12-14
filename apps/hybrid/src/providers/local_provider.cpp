#include "local_provider.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace sonit::hybrid {
namespace {

bool is_audio_extension(const std::filesystem::path& path) {
    const std::string ext = to_lower(path.extension().string());
    return ext == ".mp3" || ext == ".flac" || ext == ".ogg" ||
           ext == ".opus" || ext == ".m4a" || ext == ".aac" || ext == ".wav";
}

std::pair<std::string, std::string> guess_metadata(
    const std::filesystem::path& path) {
    const std::string stem = trim(path.stem().string());
    const std::size_t sep = stem.find(" - ");
    if (sep != std::string::npos) {
        const std::string artist = trim(stem.substr(0, sep));
        const std::string title = trim(stem.substr(sep + 3));
        if (!artist.empty() && !title.empty()) return {title, artist};
    }
    return {stem, ""};
}

bool matches_tokens(const Track& track, const std::vector<std::string>& tokens) {
    if (tokens.empty()) return true;
    const std::string haystack =
        to_lower(track.title + " " + track.artist + " " + track.album + " " +
                 track.id);
    for (const auto& token : tokens) {
        if (haystack.find(token) == std::string::npos) return false;
    }
    return true;
}

} // namespace

LocalProvider::LocalProvider(std::filesystem::path root) {
    if (!root.empty()) {
        root_ = std::move(root);
    } else {
        const std::string configured = env_var("SONIT_LIBRARY");
        root_ = configured.empty() ? (expand_user("~") / "Music")
                                   : expand_user(configured);
    }

    std::error_code ec;
    if (!std::filesystem::is_directory(root_, ec)) return;

    std::vector<std::filesystem::path> files;
    for (std::filesystem::recursive_directory_iterator it(
             root_, std::filesystem::directory_options::skip_permission_denied,
             ec),
         end;
         it != end && !ec; it.increment(ec)) {
        std::error_code file_ec;
        if (!it->is_regular_file(file_ec) || file_ec) continue;
        if (!is_audio_extension(it->path())) continue;
        files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());

    tracks_.reserve(files.size());
    for (const auto& path : files) {
        auto [title, artist] = guess_metadata(path);
        Track track;
        track.id = path.string();
        track.title = std::move(title);
        track.artist = std::move(artist);
        track.album = path.parent_path().filename().string();
        track.duration = 0;
        track.url = track.id;
        index_by_id_.emplace(track.id, tracks_.size());
        tracks_.push_back(std::move(track));
    }
}

std::string LocalProvider::summary() const {
    return "local library " + root_.string() + " (" +
           std::to_string(tracks_.size()) + " tracks)";
}

PingResult LocalProvider::ping() {
    PingResult res;
    res.pong = true;
    res.provider = name();
    res.playback_mode = "mpv";
    res.detail = root_.string();
    res.tracks = static_cast<int>(tracks_.size());
    return res;
}

std::vector<Track> LocalProvider::search(const std::string& query, int limit) {
    const int bounded = clamp_limit(limit);
    const auto tokens = split_whitespace(to_lower(query));
    std::vector<Track> found;
    found.reserve(std::min<std::size_t>(tracks_.size(), bounded));
    for (const auto& track : tracks_) {
        if (matches_tokens(track, tokens)) {
            found.push_back(track);
            if (static_cast<int>(found.size()) >= bounded) break;
        }
    }
    return found;
}

std::vector<Playlist> LocalProvider::playlists() {
    return {{"local", "Local Library", static_cast<int>(tracks_.size())}};
}

std::vector<Track> LocalProvider::playlist_tracks(
    const std::string& playlist_id, int limit) {
    if (playlist_id != "local") {
        throw std::invalid_argument("unknown local playlist: " + playlist_id);
    }
    const int bounded = clamp_limit(limit);
    const std::size_t count =
        std::min<std::size_t>(tracks_.size(), static_cast<std::size_t>(bounded));
    return std::vector<Track>(tracks_.begin(), tracks_.begin() + count);
}

ResolveResult LocalProvider::resolve(const std::string& track_id) {
    if (track_id.empty()) {
        throw std::invalid_argument("resolve requires a non-empty track id");
    }

    auto it = index_by_id_.find(track_id);
    if (it != index_by_id_.end()) {
        const Track& track = tracks_[it->second];
        std::error_code ec;
        const std::filesystem::path p(track.id);
        if (!std::filesystem::is_regular_file(p, ec) || !is_audio_extension(p)) {
            throw std::runtime_error("not a playable local track: " + track_id);
        }
        return {track.id, track.title.empty() ? p.stem().string() : track.title,
                "stream"};
    }

    std::error_code ec;
    const std::filesystem::path p(track_id);
    if (!std::filesystem::is_regular_file(p, ec) || !is_audio_extension(p)) {
        throw std::runtime_error("not a playable local track: " + track_id);
    }
    const auto canon_root = std::filesystem::weakly_canonical(root_, ec);
    const auto canon_file = std::filesystem::weakly_canonical(p, ec);
    if (ec) throw std::runtime_error("not a playable local track: " + track_id);

    const auto root_str = canon_root.string();
    const auto file_str = canon_file.string();
    const bool inside =
        file_str.starts_with(root_str) &&
        (file_str.size() == root_str.size() ||
         (!root_str.empty() && root_str.back() == '/') ||
         file_str[root_str.size()] == '/');
    if (!inside) {
        throw std::runtime_error("not a playable local track: " + track_id);
    }
    return {p.string(), p.stem().string(), "stream"};
}

} // namespace sonit::hybrid


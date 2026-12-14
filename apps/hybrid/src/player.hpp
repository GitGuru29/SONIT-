#pragma once

#include <mpv/client.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace sonit::hybrid {

class Sidecar;

struct Track {
    std::string id;
    std::string title;
    std::string artist;
};

struct PlayerOptions {
    // libmpv audio output. "null" is useful for headless tests.
    std::string audio_output = "auto";
    double speed = 1.0;
};

struct PlayerState {
    std::string title;
    std::string artist;
    double position = 0.0;
    double duration = 0.0;
    bool loading = false;
    bool playing = false;
    bool paused = false;
    bool idle = true;
    std::string error;
};

// Owns one libmpv handle and a queue of tracks.
//
// Track resolution and loading run on a dedicated load worker thread so
// set_queue(), next(), previous(), and EOF transitions never block the UI
// thread or mpv event loop on network-backed resolvers. Rapid track changes
// coalesce via a monotonic load generation counter, discarding stale resolves.
//
// start() must be called before set_queue()/play(). Commands are safe to call
// from any thread. Callbacks run on player threads and should be short:
// on_prefetched runs on the pre-fetch worker, on_track_started on the load
// worker, and on_finished/on_error on the load or event thread.
class Player {
public:
    // Returns a playable URL or local path for a track, or std::nullopt.
    using Resolver = std::function<std::optional<std::string>(const Track&)>;

    explicit Player(Sidecar* sidecar = nullptr, PlayerOptions options = {});
    ~Player();

    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    void start();
    void stop();

    // Overrides the default sidecar-backed resolver.
    void set_resolver(Resolver resolver);

    void set_queue(std::vector<Track> tracks, std::size_t start = 0);
    void enqueue(Track track);
    void clear();

    void play();
    void pause();
    void toggle();
    void next();
    void previous();

    PlayerState state() const;
    bool has_track() const;

    // Snapshot of the queue and the index of the current track, for the UI.
    std::vector<Track> queue() const;
    std::optional<std::size_t> current_index() const;

    void set_on_track_started(std::function<void(const Track&)> callback);
    void set_on_finished(std::function<void()> callback);
    void set_on_error(std::function<void(const std::string&)> callback);
    void set_on_prefetched(std::function<void(const Track&)> callback);

private:
    struct Prefetched {
        std::string id;
        std::string url;
    };

    struct LoadRequest {
        Track track;
        std::uint64_t generation = 0;
        std::optional<std::string> prefetched;
    };

    void event_loop(std::stop_token token);
    void load_loop(std::stop_token token);
    void prefetch_loop(std::stop_token token);

    void on_property(mpv_event* event);
    void on_end_file(mpv_event* event);

    void schedule_load(Track track, std::uint64_t generation,
                       std::optional<std::string> prefetched = std::nullopt);
    void cancel_pending_load();
    void advance_to_next(std::optional<std::uint64_t> expected_generation);
    void finish_queue();
    void fail_load(std::uint64_t generation, const std::string& message);

    void maybe_prefetch();
    void clear_prefetch();

    std::optional<std::string> resolve_track(const Track& track) const;
    std::optional<std::string> default_resolve(const Track& track) const;

    int command(std::initializer_list<const char*> args);
    void set_paused(bool paused);
    void set_error(const std::string& message);
    void notify_started(const Track& track);
    void notify_finished();
    void notify_error(const std::string& message) const;
    void notify_prefetched(const Track& track);

    Sidecar* sidecar_{nullptr};
    PlayerOptions options_;
    mpv_handle* mpv_{nullptr};
    std::mutex mpv_mutex_;

    mutable std::mutex mutex_;
    std::vector<Track> queue_;
    std::size_t index_{0};
    bool loaded_{false};
    std::uint64_t load_generation_{0};
    std::uint64_t active_generation_{0};
    Track current_;
    PlayerState state_;
    Resolver resolver_;
    std::function<void(const Track&)> on_track_started_;
    std::function<void()> on_finished_;
    std::function<void(const std::string&)> on_error_;
    std::function<void(const Track&)> on_prefetched_;

    std::mutex load_mutex_;
    std::condition_variable load_cv_;
    bool load_stop_{false};
    std::optional<LoadRequest> load_request_;

    std::mutex prefetch_mutex_;
    std::condition_variable prefetch_cv_;
    bool prefetch_stop_{false};
    std::optional<Track> prefetch_request_;
    std::string prefetch_requested_id_;
    std::optional<Prefetched> prefetched_;

    std::atomic<bool> running_{false};
    std::jthread event_thread_;
    std::jthread load_thread_;
    std::jthread prefetch_thread_;
};

} // namespace sonit::hybrid

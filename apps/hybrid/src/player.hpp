#pragma once

#include <mpv/client.h>

#include <atomic>
#include <condition_variable>
#include <cstddef>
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
    bool playing = false;
    bool paused = false;
    bool idle = true;
    std::string error;
};

// Owns one libmpv handle and a queue of tracks.
//
// The event thread is the only reader of mpv events, and it drives queue
// transitions: an EOF advances to the next track. The resolver is called off
// the UI thread; the 75% pre-fetch asks for the next track's URL early so the
// EOF transition usually does not resolve synchronously.
//
// start() must be called before set_queue()/play(). Commands are safe to call
// from another thread. Callbacks run on player threads and should be short:
// on_prefetched fires on the pre-fetch worker, the rest on the event thread.
class Player {
public:
    // Returns a playable URL for a track, or std::nullopt if it cannot.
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

    void event_loop(std::stop_token token);
    void prefetch_loop(std::stop_token token);

    void on_property(mpv_event* event);
    void on_end_file(mpv_event* event);

    void begin_track(const Track& track,
                     std::optional<std::string> prefetched = std::nullopt);
    void advance_after_eof();
    void advance_to_next(); // requires transition_mutex_
    void finish_queue();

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

    mutable std::mutex mutex_;
    std::vector<Track> queue_;
    std::size_t index_{0};
    bool loaded_{false};
    Track current_;
    PlayerState state_;
    Resolver resolver_;
    std::function<void(const Track&)> on_track_started_;
    std::function<void()> on_finished_;
    std::function<void(const std::string&)> on_error_;
    std::function<void(const Track&)> on_prefetched_;

    std::mutex transition_mutex_;

    std::mutex prefetch_mutex_;
    std::condition_variable prefetch_cv_;
    bool prefetch_stop_{false};
    std::optional<Track> prefetch_request_;
    std::string prefetch_requested_id_;
    std::optional<Prefetched> prefetched_;

    std::atomic<bool> running_{false};
    std::jthread event_thread_;
    std::jthread prefetch_thread_;
};

} // namespace sonit::hybrid

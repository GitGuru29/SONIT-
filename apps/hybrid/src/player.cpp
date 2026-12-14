#include "player.hpp"

#include "sidecar.hpp"

#include <algorithm>
#include <clocale>
#include <cstdio>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace sonit::hybrid {
namespace {

void configure(mpv_handle* mpv, const char* name, const char* value) {
    // An unsupported option is not fatal here; the defaults still play audio.
    (void)mpv_set_option_string(mpv, name, value);
}

bool looks_like_url(std::string_view value) {
    return value.find("://") != std::string_view::npos ||
           value.find('?') != std::string_view::npos;
}

} // namespace

Player::Player(Sidecar* sidecar, PlayerOptions options)
    : sidecar_(sidecar), options_(std::move(options)) {}

Player::~Player() { stop(); }

void Player::start() {
    if (running_.load()) return;

    if (!mpv_) {
        // libmpv parses floats in the C locale.
        std::setlocale(LC_NUMERIC, "C");

        mpv_ = mpv_create();
        if (!mpv_) throw std::runtime_error("mpv_create() failed");

        configure(mpv_, "vid", "no");
        configure(mpv_, "audio-display", "no");
        configure(mpv_, "idle", "yes");
        configure(mpv_, "terminal", "no");
        configure(mpv_, "input-default-bindings", "no");
        configure(mpv_, "input-vo-keyboard", "no");
        configure(mpv_, "osc", "no");
        configure(mpv_, "ytdl", "no");
        // Smooth buffering for HTTP(S) audio streams (Subsonic/Jellyfin).
        configure(mpv_, "cache", "yes");
        configure(mpv_, "demuxer-max-bytes", "32MiB");
        configure(mpv_, "demuxer-max-back-bytes", "16MiB");
        if (!options_.audio_output.empty())
            configure(mpv_, "ao", options_.audio_output.c_str());

        char speed[32];
        std::snprintf(speed, sizeof speed, "%.4f", options_.speed);
        configure(mpv_, "speed", speed);

        if (const int status = mpv_initialize(mpv_); status < 0) {
            const std::string message = mpv_error_string(status);
            mpv_terminate_destroy(mpv_);
            mpv_ = nullptr;
            throw std::runtime_error("mpv_initialize() failed: " + message);
        }

        mpv_observe_property(mpv_, 0, "time-pos", MPV_FORMAT_DOUBLE);
        mpv_observe_property(mpv_, 0, "duration", MPV_FORMAT_DOUBLE);
        mpv_observe_property(mpv_, 0, "pause", MPV_FORMAT_FLAG);
        mpv_observe_property(mpv_, 0, "idle-active", MPV_FORMAT_FLAG);
        mpv_observe_property(mpv_, 0, "media-title", MPV_FORMAT_STRING);
    }

    {
        std::lock_guard lock(prefetch_mutex_);
        prefetch_stop_ = false;
    }
    {
        std::lock_guard lock(load_mutex_);
        load_stop_ = false;
    }

    running_.store(true);
    event_thread_ =
        std::jthread([this](std::stop_token token) { event_loop(token); });
    load_thread_ =
        std::jthread([this](std::stop_token token) { load_loop(token); });
    prefetch_thread_ =
        std::jthread([this](std::stop_token token) { prefetch_loop(token); });
}

void Player::stop() {
    if (!running_.exchange(false) && !mpv_) return;

    {
        std::lock_guard lock(prefetch_mutex_);
        prefetch_stop_ = true;
    }
    prefetch_cv_.notify_all();
    if (prefetch_thread_.joinable()) prefetch_thread_.join();

    {
        std::lock_guard lock(load_mutex_);
        load_stop_ = true;
        load_request_.reset();
    }
    load_cv_.notify_all();
    if (load_thread_.joinable()) load_thread_.join();

    if (event_thread_.joinable()) event_thread_.request_stop();
    if (mpv_) mpv_wakeup(mpv_);
    if (event_thread_.joinable()) event_thread_.join();

    if (mpv_) {
        std::lock_guard lock(mpv_mutex_);
        mpv_terminate_destroy(mpv_);
        mpv_ = nullptr;
    }
}

void Player::set_resolver(Resolver resolver) {
    std::lock_guard lock(mutex_);
    resolver_ = std::move(resolver);
}

void Player::set_queue(std::vector<Track> tracks, std::size_t start) {
    Track first;
    bool empty = false;
    std::uint64_t generation = 0;
    {
        std::lock_guard lock(mutex_);
        queue_ = std::move(tracks);
        index_ = queue_.empty() ? 0 : std::min(start, queue_.size() - 1);
        loaded_ = false;
        generation = ++load_generation_;
        state_.position = 0.0;
        state_.duration = 0.0;
        state_.loading = !queue_.empty();
        state_.playing = false;
        state_.paused = false;
        state_.idle = queue_.empty();
        state_.error.clear();
        if (!queue_.empty()) {
            first = queue_[index_];
            state_.title = first.title;
            state_.artist = first.artist;
        } else {
            active_generation_ = generation;
            state_.title.clear();
            state_.artist.clear();
        }
        empty = queue_.empty();
    }

    clear_prefetch();
    if (empty) {
        cancel_pending_load();
        command({"stop"});
        return;
    }
    schedule_load(std::move(first), generation);
}

void Player::enqueue(Track track) {
    std::lock_guard lock(mutex_);
    queue_.push_back(std::move(track));
}

void Player::clear() {
    {
        std::lock_guard lock(mutex_);
        queue_.clear();
        index_ = 0;
        loaded_ = false;
        active_generation_ = ++load_generation_;
        state_ = PlayerState{};
    }
    clear_prefetch();
    cancel_pending_load();
    command({"stop"});
}

void Player::play() {
    Track track;
    std::uint64_t generation = 0;
    bool should_load = false;
    bool should_unpause = false;
    {
        std::lock_guard lock(mutex_);
        if (queue_.empty()) return;
        if (loaded_) {
            should_unpause = true;
        } else if (!state_.loading) {
            track = queue_[index_];
            generation = ++load_generation_;
            state_.title = track.title;
            state_.artist = track.artist;
            state_.loading = true;
            state_.idle = false;
            state_.playing = false;
            state_.paused = false;
            state_.error.clear();
            should_load = true;
        }
    }

    if (should_load) {
        schedule_load(std::move(track), generation);
    } else if (should_unpause) {
        set_paused(false);
    }
}

void Player::pause() {
    bool loaded = false;
    {
        std::lock_guard lock(mutex_);
        loaded = loaded_;
    }
    if (loaded) set_paused(true);
}

void Player::toggle() {
    bool loaded = false;
    bool paused = false;
    {
        std::lock_guard lock(mutex_);
        loaded = loaded_;
        paused = state_.paused;
    }
    if (!loaded) return;
    set_paused(!paused);
}

void Player::next() { advance_to_next(std::nullopt); }

void Player::previous() {
    Track track;
    std::uint64_t generation = 0;
    {
        std::lock_guard lock(mutex_);
        if (queue_.empty()) return;
        if (index_ > 0) --index_;
        track = queue_[index_];
        loaded_ = false;
        generation = ++load_generation_;
        state_.title = track.title;
        state_.artist = track.artist;
        state_.position = 0.0;
        state_.duration = 0.0;
        state_.loading = true;
        state_.playing = false;
        state_.paused = false;
        state_.idle = false;
        state_.error.clear();
    }

    // A pre-fetched URL belongs to the track we were about to play next.
    clear_prefetch();
    schedule_load(std::move(track), generation);
}

PlayerState Player::state() const {
    std::lock_guard lock(mutex_);
    return state_;
}

bool Player::has_track() const {
    std::lock_guard lock(mutex_);
    return !queue_.empty();
}

std::vector<Track> Player::queue() const {
    std::lock_guard lock(mutex_);
    return queue_;
}

std::optional<std::size_t> Player::current_index() const {
    std::lock_guard lock(mutex_);
    if (queue_.empty()) return std::nullopt;
    return index_;
}

void Player::set_on_track_started(
    std::function<void(const Track&)> callback) {
    std::lock_guard lock(mutex_);
    on_track_started_ = std::move(callback);
}

void Player::set_on_finished(std::function<void()> callback) {
    std::lock_guard lock(mutex_);
    on_finished_ = std::move(callback);
}

void Player::set_on_error(std::function<void(const std::string&)> callback) {
    std::lock_guard lock(mutex_);
    on_error_ = std::move(callback);
}

void Player::set_on_prefetched(std::function<void(const Track&)> callback) {
    std::lock_guard lock(mutex_);
    on_prefetched_ = std::move(callback);
}

void Player::event_loop(std::stop_token token) {
    while (!token.stop_requested()) {
        mpv_event* event = mpv_wait_event(mpv_, 0.1);
        if (!event) break;
        if (event->event_id == MPV_EVENT_NONE) continue;

        switch (event->event_id) {
        case MPV_EVENT_PROPERTY_CHANGE:
            on_property(event);
            break;
        case MPV_EVENT_END_FILE:
            on_end_file(event);
            break;
        case MPV_EVENT_SHUTDOWN:
            return;
        default:
            break;
        }
    }
}

void Player::on_property(mpv_event* event) {
    auto* property = static_cast<mpv_event_property*>(event->data);
    if (!property || !property->data) return;

    const std::string_view name =
        property->name ? std::string_view(property->name) : std::string_view{};

    if (name == "time-pos" && property->format == MPV_FORMAT_DOUBLE) {
        const double position = *static_cast<double*>(property->data);
        bool active = false;
        {
            std::lock_guard lock(mutex_);
            if (!state_.loading && active_generation_ == load_generation_) {
                state_.position = position;
                active = true;
            }
        }
        if (active) maybe_prefetch();
    } else if (name == "duration" && property->format == MPV_FORMAT_DOUBLE) {
        const double duration = *static_cast<double*>(property->data);
        bool active = false;
        {
            std::lock_guard lock(mutex_);
            if (!state_.loading && active_generation_ == load_generation_) {
                state_.duration = duration;
                active = true;
            }
        }
        if (active) maybe_prefetch();
    } else if (name == "pause" && property->format == MPV_FORMAT_FLAG) {
        const bool paused = *static_cast<int*>(property->data) != 0;
        std::lock_guard lock(mutex_);
        state_.paused = paused;
        state_.playing = !paused && !state_.idle && !state_.loading;
    } else if (name == "idle-active" && property->format == MPV_FORMAT_FLAG) {
        const bool idle = *static_cast<int*>(property->data) != 0;
        std::lock_guard lock(mutex_);
        if (!state_.loading && active_generation_ == load_generation_) {
            state_.idle = idle;
            state_.playing = !state_.paused && !idle;
        }
    } else if (name == "media-title" && property->format == MPV_FORMAT_STRING) {
        const char* title = *static_cast<char**>(property->data);
        if (title && *title) {
            const std::string_view value(title);
            // Never replace clean provider metadata with raw HTTP stream URLs
            // (which may carry signed query tokens).
            if (!looks_like_url(value)) {
                std::lock_guard lock(mutex_);
                if (state_.title.empty()) state_.title = title;
            }
        }
    }
}

void Player::on_end_file(mpv_event* event) {
    auto* end = static_cast<mpv_event_end_file*>(event->data);
    if (!end) return;

    if (end->reason == MPV_END_FILE_REASON_EOF) {
        std::optional<std::uint64_t> expected;
        {
            std::lock_guard lock(mutex_);
            if (loaded_ && !state_.loading &&
                active_generation_ == load_generation_) {
                expected = active_generation_;
            }
        }
        if (expected) advance_to_next(expected);
    } else if (end->reason == MPV_END_FILE_REASON_ERROR) {
        {
            std::lock_guard lock(mutex_);
            if (state_.loading || active_generation_ != load_generation_) {
                return;
            }
        }
        const std::string message =
            std::string("playback error: ") + mpv_error_string(end->error);
        set_error(message);
        notify_error(message);
        finish_queue();
    }
}

void Player::schedule_load(Track track, std::uint64_t generation,
                           std::optional<std::string> prefetched) {
    {
        std::lock_guard lock(load_mutex_);
        load_request_ =
            LoadRequest{std::move(track), generation, std::move(prefetched)};
    }
    load_cv_.notify_one();
}

void Player::cancel_pending_load() {
    std::lock_guard lock(load_mutex_);
    load_request_.reset();
}

void Player::advance_to_next(std::optional<std::uint64_t> expected_generation) {
    Track next;
    std::uint64_t generation = 0;
    bool have = false;
    {
        std::lock_guard lock(mutex_);
        if (expected_generation &&
            (*expected_generation != load_generation_ ||
             *expected_generation != active_generation_)) {
            return;
        }
        if (index_ + 1 < queue_.size()) {
            ++index_;
            next = queue_[index_];
            loaded_ = false;
            generation = ++load_generation_;
            state_.title = next.title;
            state_.artist = next.artist;
            state_.position = 0.0;
            state_.duration = 0.0;
            state_.loading = true;
            state_.playing = false;
            state_.paused = false;
            state_.idle = false;
            state_.error.clear();
            have = true;
        }
    }
    if (!have) {
        finish_queue();
        return;
    }

    std::optional<std::string> url;
    {
        std::lock_guard lock(prefetch_mutex_);
        if (prefetched_ && prefetched_->id == next.id) {
            url = prefetched_->url;
            prefetched_.reset();
        }
    }
    schedule_load(std::move(next), generation, std::move(url));
}

void Player::load_loop(std::stop_token token) {
    while (!token.stop_requested()) {
        LoadRequest request;
        {
            std::unique_lock lock(load_mutex_);
            load_cv_.wait(lock, [&] {
                return load_stop_ || load_request_.has_value() ||
                       token.stop_requested();
            });
            if (load_stop_ || token.stop_requested()) return;
            request = std::move(*load_request_);
            load_request_.reset();
        }

        auto is_current = [&]() -> bool {
            std::lock_guard lock(mutex_);
            return running_.load() && request.generation == load_generation_;
        };
        if (!is_current()) continue;

        std::optional<std::string> url = std::move(request.prefetched);
        if (!url) {
            try {
                url = resolve_track(request.track);
            } catch (const std::exception& error) {
                fail_load(request.generation, error.what());
                continue;
            }
        }

        if (!is_current()) continue;

        if (!url || url->empty()) {
            fail_load(request.generation,
                      "no stream url for track: " + request.track.title);
            continue;
        }

        clear_prefetch();
        const int status = command({"loadfile", url->c_str(), "replace"});
        if (status < 0) {
            fail_load(request.generation,
                      std::string("playback error: ") +
                          mpv_error_string(status));
            continue;
        }

        bool started = false;
        {
            std::lock_guard lock(mutex_);
            if (running_.load() && request.generation == load_generation_) {
                active_generation_ = request.generation;
                current_ = request.track;
                loaded_ = true;
                state_.title = request.track.title;
                state_.artist = request.track.artist;
                state_.position = 0.0;
                state_.duration = 0.0;
                state_.loading = false;
                state_.paused = false;
                state_.idle = false;
                state_.playing = true;
                state_.error.clear();
                started = true;
            }
        }
        if (started) notify_started(request.track);
    }
}

void Player::fail_load(std::uint64_t generation, const std::string& message) {
    bool notify = false;
    {
        std::lock_guard lock(mutex_);
        if (running_.load() && generation == load_generation_) {
            active_generation_ = generation;
            loaded_ = false;
            state_.loading = false;
            state_.idle = true;
            state_.playing = false;
            state_.position = 0.0;
            state_.error = message;
            notify = true;
        }
    }
    if (notify) {
        notify_error(message);
        notify_finished();
    }
}

void Player::finish_queue() {
    {
        std::lock_guard lock(mutex_);
        loaded_ = false;
        state_.loading = false;
        state_.idle = true;
        state_.playing = false;
        state_.position = 0.0;
    }
    notify_finished();
}

void Player::maybe_prefetch() {
    Track next;
    {
        std::lock_guard lock(mutex_);
        if (state_.loading || active_generation_ != load_generation_) return;
        if (index_ + 1 >= queue_.size()) return;
        if (state_.duration <= 0.0) return;
        if (state_.position < 0.75 * state_.duration) return;
        next = queue_[index_ + 1];
    }

    {
        std::lock_guard lock(prefetch_mutex_);
        if (prefetch_requested_id_ == next.id) return;
        if (prefetched_ && prefetched_->id == next.id) return;
        prefetch_requested_id_ = next.id;
        prefetch_request_ = next;
    }
    prefetch_cv_.notify_one();
}

void Player::clear_prefetch() {
    std::lock_guard lock(prefetch_mutex_);
    prefetched_.reset();
    prefetch_request_.reset();
    prefetch_requested_id_.clear();
}

void Player::prefetch_loop(std::stop_token token) {
    while (!token.stop_requested()) {
        Track track;
        {
            std::unique_lock lock(prefetch_mutex_);
            prefetch_cv_.wait(lock, [&] {
                return prefetch_stop_ || prefetch_request_.has_value() ||
                       token.stop_requested();
            });
            if (prefetch_stop_ || token.stop_requested()) return;
            track = *prefetch_request_;
            prefetch_request_.reset();
        }

        try {
            const auto url = resolve_track(track);
            if (!url || url->empty()) continue;
            bool stored = false;
            {
                std::lock_guard lock(prefetch_mutex_);
                // Only keep the result if it still describes the pending track.
                if (prefetch_requested_id_ == track.id) {
                    prefetched_ = Prefetched{track.id, *url};
                    stored = true;
                }
            }
            if (stored) notify_prefetched(track);
        } catch (const std::exception&) {
            // Leave the id marked; the EOF path resolves on the load worker.
        }
    }
}

std::optional<std::string> Player::resolve_track(const Track& track) const {
    Resolver resolver;
    {
        std::lock_guard lock(mutex_);
        resolver = resolver_;
    }
    if (resolver) return resolver(track);
    return default_resolve(track);
}

std::optional<std::string> Player::default_resolve(const Track& track) const {
    if (!sidecar_) throw std::runtime_error("player has no resolver configured");

    nlohmann::json request = {{"cmd", "resolve"}};
    request["id"] = track.id;
    const auto reply = sidecar_->request(request);

    if (auto it = reply.find("url"); it != reply.end() && it->is_string())
        return it->get<std::string>();
    return std::nullopt;
}

int Player::command(std::initializer_list<const char*> args) {
    std::lock_guard lock(mpv_mutex_);
    if (!mpv_) return MPV_ERROR_UNINITIALIZED;
    std::vector<const char*> argv(args.begin(), args.end());
    argv.push_back(nullptr);
    return mpv_command(mpv_, argv.data());
}

void Player::set_paused(bool paused) {
    {
        std::lock_guard lock(mpv_mutex_);
        if (mpv_) {
            int flag = paused ? 1 : 0;
            mpv_set_property(mpv_, "pause", MPV_FORMAT_FLAG, &flag);
        }
    }
    std::lock_guard lock(mutex_);
    state_.paused = paused;
    state_.playing = !paused && !state_.idle && !state_.loading;
}

void Player::set_error(const std::string& message) {
    std::lock_guard lock(mutex_);
    state_.error = message;
}

void Player::notify_started(const Track& track) {
    std::function<void(const Track&)> callback;
    {
        std::lock_guard lock(mutex_);
        callback = on_track_started_;
    }
    if (callback) callback(track);
}

void Player::notify_finished() {
    std::function<void()> callback;
    {
        std::lock_guard lock(mutex_);
        callback = on_finished_;
    }
    if (callback) callback();
}

void Player::notify_error(const std::string& message) const {
    std::function<void(const std::string&)> callback;
    {
        std::lock_guard lock(mutex_);
        callback = on_error_;
    }
    if (callback) callback(message);
}

void Player::notify_prefetched(const Track& track) {
    std::function<void(const Track&)> callback;
    {
        std::lock_guard lock(mutex_);
        callback = on_prefetched_;
    }
    if (callback) callback(track);
}

} // namespace sonit::hybrid

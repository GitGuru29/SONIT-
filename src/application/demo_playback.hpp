#pragma once
#include <algorithm>
#include <chrono>
#include "domain/playback/snapshot.hpp"

namespace sonit {

class DemoPlayback {
public:
    using Clock = std::chrono::steady_clock;
    PlaybackSnapshot snapshot(Clock::time_point now) const {
        auto elapsed = position(now);
        return {"Midnight Architecture", "Example Artist",
                static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(elapsed).count()),
                278, started && elapsed < length};
    }

    void toggle(Clock::time_point now) {
        offset = position(now);
        if (offset == length) {
            offset = {};
            started = false;
        }
        started = !started;
        anchor = now;
    }

    int timeout_ms(Clock::time_point now) const {
        auto elapsed = position(now);
        if (!started || elapsed >= length) return -1;
        auto boundary = std::chrono::floor<std::chrono::seconds>(elapsed) + std::chrono::seconds(1);
        return static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(boundary - elapsed).count());
    }
private:
    static constexpr Clock::duration length = std::chrono::seconds(278);
    Clock::duration position(Clock::time_point now) const {
        return std::min(length, offset + (started ? now - anchor : Clock::duration::zero()));
    }
    Clock::duration offset{};
    Clock::time_point anchor{};
    bool started{};
};

}

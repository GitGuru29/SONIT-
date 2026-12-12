#pragma once
#include <string_view>

namespace sonit {
struct PlaybackSnapshot {
    std::string_view title, artist;
    int elapsed, duration;
    bool playing;
};
}

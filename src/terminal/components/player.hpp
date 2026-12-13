#pragma once
#include "domain/playback/snapshot.hpp"
#include "terminal/graphics/kitty_cover.hpp"
#include "terminal/renderer/ansi.hpp"
#include "terminal/layout/hit_map.hpp"

namespace sonit::terminal {
struct PlayerScene {
    Frame frame;
    HitMap hits;
    std::optional<ImageArea> cover;
};

struct PlayerView {
    std::string_view title;
    std::string_view artist;
    bool exit_focused{};
    std::optional<PlaybackSnapshot> playback{};
    bool image_ready{};
};

PlayerScene compose_player(unsigned rows, unsigned columns, ColorMode colors, PlayerView view);
}

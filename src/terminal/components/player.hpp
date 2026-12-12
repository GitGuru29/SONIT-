#pragma once
#include "terminal/renderer/ansi.hpp"
#include "terminal/layout/hit_map.hpp"

namespace sonit::terminal {
struct PlayerScene {
    Frame frame;
    HitMap hits;
};

struct PlayerView {
    std::string_view title;
    std::string_view artist;
    bool exit_focused{};
};

PlayerScene compose_player(unsigned rows, unsigned columns, ColorMode colors, PlayerView view);
}

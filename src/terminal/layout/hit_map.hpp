#pragma once
#include <optional>
#include <vector>

namespace sonit::terminal {

enum class Control { Exit, TogglePlayback, Help, Back, ConfirmExit, Commands };

struct HitRegion {
    int column, row, width, height;
    Control control;
};

using HitMap = std::vector<HitRegion>;

inline std::optional<Control> hit_test(const HitMap& regions, int column, int row) {
    for (auto it = regions.rbegin(); it != regions.rend(); ++it) {
        if (column >= it->column && column - it->column < it->width &&
            row >= it->row && row - it->row < it->height)
            return it->control;
    }
    return {};
}
}

#pragma once
#include <optional>
#include <string_view>

namespace sonit::terminal {

enum class MouseAction { Press, Release, ScrollUp, ScrollDown };
enum class MouseButton { None, Left, Middle, Right };

struct MouseEvent {
    MouseAction action;
    MouseButton button;
    int column;
    int row;
    bool operator==(const MouseEvent&) const = default;
};

std::optional<MouseEvent> parse_mouse(std::string_view parameters, char final);
bool supports_sgr_mouse();

}

#include "mouse.hpp"
#include <charconv>

namespace sonit::terminal {

std::optional<MouseEvent> parse_mouse(std::string_view parameters, char final) {
    if (!parameters.starts_with('<') || (final != 'M' && final != 'm')) return {};
    parameters.remove_prefix(1);
    int fields[3]{};
    for (int i = 0; i < 3; ++i) {
        const char* end = parameters.data() + parameters.size();
        auto [next, error] = std::from_chars(parameters.data(), end, fields[i]);
        if (error != std::errc{} || fields[i] < 0) return {};
        if (i == 2) {
            if (next != end) return {};
        } else {
            if (next == end || *next != ';') return {};
            parameters.remove_prefix(next - parameters.data() + 1);
        }
    }
    if (!fields[1] || !fields[2]) return {};
    const int button = fields[0] & ~28; // Shift, Alt and Ctrl do not change button identity.
    MouseEvent event{MouseAction::Press, MouseButton::None, fields[1]-1, fields[2]-1};
    if (button == 64 || button == 65) {
        if (final != 'M') return {};
        event.action = button == 64 ? MouseAction::ScrollUp : MouseAction::ScrollDown;
    } else {
        if (button > 2) return {};
        constexpr MouseButton buttons[]{MouseButton::Left, MouseButton::Middle, MouseButton::Right};
        event.button = buttons[button];
        event.action = final == 'M' ? MouseAction::Press : MouseAction::Release;
    }
    return event;
}
}

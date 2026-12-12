#pragma once

#include "mouse.hpp"
#include "terminal/graphics/kitty_probe.hpp"
#include <variant>
#include <chrono>
#include <string>
#include <string_view>
#include <vector>

namespace sonit::terminal {

enum class Key { Text, Enter, Escape, Tab, Backspace, Up, Down, Right, Left, Interrupt, Suspend };

struct KeyEvent {
    Key key;
    std::string text{};
    bool operator==(const KeyEvent&) const = default;
};

using InputEvent = std::variant<KeyEvent, MouseEvent, GraphicsReply>;

class Keyboard {
public:
    using Clock = std::chrono::steady_clock;
    std::vector<InputEvent> read(std::string_view bytes, Clock::time_point now);
    int timeout_ms(Clock::time_point now) const;

private:
    enum class State { Ground, Escape, Csi, Ss3, ControlString, StringEscape };
    State state = State::Ground;
    Clock::time_point deadline{};
    std::string utf8;
    unsigned remaining = 0;
    std::string parameters;
    bool plain_sequence = false;
    bool collect_apc = false;
    std::string apc;
    bool osc = false;
};

}

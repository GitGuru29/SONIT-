#pragma once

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

class Keyboard {
public:
    using Clock = std::chrono::steady_clock;
    std::vector<KeyEvent> read(std::string_view bytes, Clock::time_point now);
    int timeout_ms(Clock::time_point now) const;

private:
    enum class State { Ground, Escape, Csi, Ss3, ControlString, StringEscape };
    State state = State::Ground;
    Clock::time_point deadline{};
    std::string utf8;
    unsigned remaining = 0;
    bool plain_sequence = false;
    bool osc = false;
};

}

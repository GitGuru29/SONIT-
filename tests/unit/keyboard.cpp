#include "terminal/input/keyboard.hpp"
#include <stdexcept>

using namespace sonit::terminal;
using namespace std::chrono_literals;

int main() {
    const Keyboard::Clock::time_point start{};
    const std::string input = " N/?\r\t\x7f\033[A\033OB\033[C\033ODé界🎵"
                              "\033[<0;1;1M\033_Gi=42;OK\033\\\x03\x1a";
    const std::vector<KeyEvent> expected{
        {Key::Text," "}, {Key::Text,"N"}, {Key::Text,"/"}, {Key::Text,"?"},
        {Key::Enter}, {Key::Tab}, {Key::Backspace}, {Key::Up}, {Key::Down},
        {Key::Right}, {Key::Left}, {Key::Text,"é"}, {Key::Text,"界"},
        {Key::Text,"🎵"}, {Key::Interrupt}, {Key::Suspend}
    };
    for (size_t split = 0; split <= input.size(); ++split) {
        Keyboard keyboard;
        auto events = keyboard.read(input.substr(0, split), start);
        auto tail = keyboard.read(input.substr(split), start + 1ms);
        events.insert(events.end(), tail.begin(), tail.end());
        if (events != expected) throw std::runtime_error("split input mismatch");
    }
    Keyboard keyboard;
    if (!keyboard.read("\033", start).empty() || keyboard.timeout_ms(start) <= 0)
        throw std::runtime_error("expected pending escape");
    if (keyboard.read("", start + 40ms) != std::vector<KeyEvent>{{Key::Escape}}
        || keyboard.timeout_ms(start + 40ms) != -1)
        throw std::runtime_error("escape timeout");
    if (keyboard.read("\033_Gunfinished\x03", start) != std::vector<KeyEvent>{{Key::Interrupt}})
        throw std::runtime_error("interrupt during incomplete reply");
    if (keyboard.read("\xf0x", start) != std::vector<KeyEvent>{{Key::Text,"�"}, {Key::Text,"x"}})
        throw std::runtime_error("invalid UTF-8 recovery");
}

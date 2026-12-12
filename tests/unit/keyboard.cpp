#include "terminal/input/keyboard.hpp"
#include <stdexcept>

using namespace sonit::terminal;
using namespace std::chrono_literals;

int main() {
    const Keyboard::Clock::time_point start{};
    const std::string input = " N/?\r\t\x7f\033[A\033OB\033[C\033ODé界🎵"
                              "\033[<0;1;1M\033_Gi=42;OK\033\\\x03\x1a";
    const std::vector<InputEvent> expected{
        KeyEvent{Key::Text," "}, KeyEvent{Key::Text,"N"}, KeyEvent{Key::Text,"/"}, KeyEvent{Key::Text,"?"},
        KeyEvent{Key::Enter}, KeyEvent{Key::Tab}, KeyEvent{Key::Backspace}, KeyEvent{Key::Up}, KeyEvent{Key::Down},
        KeyEvent{Key::Right}, KeyEvent{Key::Left}, KeyEvent{Key::Text,"é"}, KeyEvent{Key::Text,"界"},
        KeyEvent{Key::Text,"🎵"}, MouseEvent{MouseAction::Press, MouseButton::Left, 0, 0}, GraphicsReply{42, true}, KeyEvent{Key::Interrupt}, KeyEvent{Key::Suspend}
    };
    for (size_t split = 0; split <= input.size(); ++split) {
        Keyboard keyboard;
        auto events = keyboard.read(input.substr(0, split), start);
        auto tail = keyboard.read(input.substr(split), start + 1ms);
        events.insert(events.end(), tail.begin(), tail.end());
        if (events != expected) throw std::runtime_error("split input mismatch");
    }
    Keyboard keyboard;
    const std::string reports = "\033[<65;10;3M\033[<2;1;9m\033[<0;0;1M"
                                "\033[<0;99999999999;1M";
    const std::vector<InputEvent> pointer{
        MouseEvent{MouseAction::ScrollDown, MouseButton::None, 9, 2},
        MouseEvent{MouseAction::Release, MouseButton::Right, 0, 8}
    };
    if (keyboard.read(reports, start) != pointer)
        throw std::runtime_error("mouse event decoding");
    if (!keyboard.read("\033", start).empty() || keyboard.timeout_ms(start) <= 0)
        throw std::runtime_error("expected pending escape");
    if (keyboard.read("", start + 40ms) != std::vector<InputEvent>{KeyEvent{Key::Escape}}
        || keyboard.timeout_ms(start + 40ms) != -1)
        throw std::runtime_error("escape timeout");
    if (keyboard.read("\033_Gunfinished\x03", start) != std::vector<InputEvent>{KeyEvent{Key::Interrupt}})
        throw std::runtime_error("interrupt during incomplete reply");
    if (keyboard.read("\xf0x", start) != std::vector<InputEvent>{KeyEvent{Key::Text,"�"}, KeyEvent{Key::Text,"x"}})
        throw std::runtime_error("invalid UTF-8 recovery");
}

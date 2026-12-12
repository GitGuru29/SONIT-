#include "keyboard.hpp"

namespace sonit::terminal {

int Keyboard::timeout_ms(Clock::time_point now) const {
    if (state != State::Escape) return -1;
    if (now >= deadline) return 0;
    return static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(deadline - now).count());
}

std::vector<InputEvent> Keyboard::read(std::string_view bytes, Clock::time_point now) {
    std::vector<InputEvent> events;
    if (state == State::Escape && now >= deadline) {
        events.push_back(KeyEvent{Key::Escape});
        state = State::Ground;
    }

    for (unsigned char byte : bytes) {
        if (byte == 3 || byte == 26) {
            state = State::Ground;
            remaining = 0;
            events.push_back(KeyEvent{byte == 3 ? Key::Interrupt : Key::Suspend});
            continue;
        }
        if (state == State::ControlString || state == State::StringEscape) {
            if ((state == State::StringEscape && byte == '\\') || (osc && byte == 7)) {
                if (collect_apc) {
                    if (auto reply = parse_graphics_reply(apc)) events.emplace_back(*reply);
                }
                state = State::Ground;
            } else {
                if (state == State::StringEscape || apc.size() >= 256) collect_apc = false;
                if (collect_apc && byte != 27) apc += static_cast<char>(byte);
                state = byte == 27 ? State::StringEscape : State::ControlString;
            }
            continue;
        }

        if (remaining) {
            if (byte >= 0x80 && byte <= 0xbf) {
                utf8 += static_cast<char>(byte);
                if (--remaining == 0) {
                    const auto lead = static_cast<unsigned char>(utf8[0]);
                    const auto second = static_cast<unsigned char>(utf8[1]);
                    const bool invalid = (lead == 0xe0 && second < 0xa0)
                        || (lead == 0xed && second >= 0xa0)
                        || (lead == 0xf0 && second < 0x90)
                        || (lead == 0xf4 && second >= 0x90);
                    events.push_back(KeyEvent{Key::Text, invalid ? "�" : utf8});
                }
                continue;
            }
            events.push_back(KeyEvent{Key::Text, "�"});
            remaining = 0;
        }

        if (state == State::Escape) {
            state = State::Ground;
            if (byte == '[' || byte == 'O') {
                state = byte == '[' ? State::Csi : State::Ss3;
                parameters.clear();
                plain_sequence = true;
                continue;
            }
            if (byte == '_' || byte == ']' || byte == 'P' || byte == '^' || byte == 'X') {
                osc = byte == ']';
                collect_apc = byte == '_';
                apc.clear();
                state = State::ControlString;
                continue;
            }
            events.push_back(KeyEvent{Key::Escape});
        }

        if (state == State::Csi || state == State::Ss3) {
            if (byte >= 0x20 && byte <= 0x3f) {
                if (parameters.size() < 64) parameters += static_cast<char>(byte);
                plain_sequence = false;
                continue;
            }
            if (state == State::Csi && parameters.size() < 64) {
                if (auto mouse = parse_mouse(parameters, byte)) events.emplace_back(*mouse);
            }
            state = State::Ground;
            if (byte >= 0x40 && byte <= 0x7e) {
                if (plain_sequence && byte >= 'A' && byte <= 'D') {
                    constexpr Key arrows[] = {Key::Up, Key::Down, Key::Right, Key::Left};
                    events.push_back(KeyEvent{arrows[byte - 'A']});
                }
                continue;
            }
        }

        switch (byte) {
        case 27:
            state = State::Escape;
            deadline = now + std::chrono::milliseconds(35);
            break;
        case '\r': case '\n': events.push_back(KeyEvent{Key::Enter}); break;
        case 8: case 127: events.push_back(KeyEvent{Key::Backspace}); break;
        case '\t': events.push_back(KeyEvent{Key::Tab}); break;
        default:
            if (byte >= 0xc2 && byte <= 0xf4) {
                utf8.assign(1, static_cast<char>(byte));
                remaining = byte < 0xe0 ? 1 : byte < 0xf0 ? 2 : 3;
            } else if (byte >= 0x80) {
                events.push_back(KeyEvent{Key::Text, "�"});
            } else if (byte >= 0x20) {
                events.push_back(KeyEvent{Key::Text, std::string(1, static_cast<char>(byte))});
            }
        }
    }
    return events;
}

}

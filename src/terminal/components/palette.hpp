#pragma once
#include "player.hpp"
#include "terminal/input/keyboard.hpp"

namespace sonit::terminal {
enum class Overlay { Closed, Palette, Help, ConfirmExit };

class Palette {
public:
    Overlay mode = Overlay::Closed;
    void open(Overlay next);
    std::optional<Control> key(const KeyEvent& event, bool demo, bool playing);
    PlayerScene compose(unsigned rows, unsigned columns, ColorMode colors, bool demo, bool playing) const;
    void remember(Control command);

private:
    std::string query;
    unsigned selected{};
    std::vector<Control> recent;
    std::vector<Control> matches(bool demo, bool playing) const;
};
}

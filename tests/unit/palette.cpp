#include "terminal/components/palette.hpp"
#include <stdexcept>

using namespace sonit::terminal;

int main() {
    Palette palette;
    palette.open(Overlay::Palette);
    auto press = [&](Key key, std::string text = {}) {
        return palette.key({key, text}, true, false);
    };
    press(Key::Text, "shp");
    if (press(Key::Enter) != Control::Help) throw std::runtime_error("fuzzy help");
    press(Key::Text, "x");
    if (press(Key::Enter)) throw std::runtime_error("empty result activated");
    press(Key::Backspace);
    if (press(Key::Enter) != Control::Help) throw std::runtime_error("query edit");
    palette.remember(Control::Help);
    palette.open(Overlay::Palette);
    if (press(Key::Enter) != Control::Help) throw std::runtime_error("recent command lost");
    press(Key::Down);
    if (press(Key::Enter) != Control::TogglePlayback) throw std::runtime_error("arrow selection");
    auto scene = palette.compose(24,80,ColorMode::Monochrome,true,false);
    if (hit_test(scene.hits, 0, 3) != Control::TogglePlayback || scene.cover)
        throw std::runtime_error("modal hit map or artwork");
    palette.open(Overlay::Palette);
    palette.key({Key::Text,"play"}, false, false);
    if (palette.key({Key::Enter}, false, false)) throw std::runtime_error("unavailable playback");
    palette.open(Overlay::ConfirmExit);
    if (press(Key::Enter) != Control::ConfirmExit) throw std::runtime_error("confirm quit");
    press(Key::Escape);
    if (palette.mode != Overlay::Closed) throw std::runtime_error("escape");
}

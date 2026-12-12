#include "terminal/components/player.hpp"
#include <stdexcept>

using namespace sonit::terminal;

int main() {
    for (auto mode : {ColorMode::TrueColor, ColorMode::Indexed, ColorMode::Monochrome}) {
        PlayerView view{"夜明け", "Example Artist", false};
        auto scene = compose_player(6, 16, mode, view);
        auto output = scene.frame.diff(nullptr);
        if (output.find("夜明け") == output.npos || output.find("Example Artist") == output.npos)
            throw std::runtime_error("track metadata missing");
        view.exit_focused = true;
        auto selected = compose_player(6, 16, mode, view);
        auto delta = selected.frame.diff(&scene.frame);
        std::string expected = "\033[6;1H";
        expected += rendition(Style::Focus, mode);
        if (delta != expected + "Ctrl+C to exit\033[0m")
            throw std::runtime_error("focus must repaint only the footer");
    }
    auto narrow = compose_player(2, 4, ColorMode::TrueColor, {});
    if (hit_test(narrow.hits, 3, 1) != Control::Exit || hit_test(narrow.hits, 4, 1))
        throw std::runtime_error("clipped footer hit region");
    if (!compose_player(1, 4, ColorMode::Monochrome, {}).hits.empty())
        throw std::runtime_error("hidden footer hit region");
}

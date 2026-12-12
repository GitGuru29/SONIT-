#include "player.hpp"

namespace sonit::terminal {
namespace {
void brand_header(Frame& frame) {
    frame.write(0, 0, "SONIT", Style::Heading);
}

void track_metadata(Frame& frame, unsigned rows, PlayerView view) {
    if (rows < 5) return;
    frame.write(2, 0, view.title.empty() ? "Nothing playing" : view.title, Style::Heading);
    if (rows >= 6) frame.write(3, 0, view.artist, Style::Secondary);
}

void exit_footer(PlayerScene& scene, unsigned row, bool focused) {
    unsigned width = scene.frame.write(row, 0, "Ctrl+C to exit", focused ? Style::Focus : Style::Normal);
    if (width) scene.hits.push_back({0, static_cast<int>(row), static_cast<int>(width), 1, Control::Exit});
}
}

PlayerScene compose_player(unsigned rows, unsigned columns, ColorMode colors, PlayerView view) {
    PlayerScene scene{Frame(rows, columns, colors), {}};
    brand_header(scene.frame);
    track_metadata(scene.frame, rows, view);
    if (rows > 1) exit_footer(scene, rows - 1, view.exit_focused);
    return scene;
}
}

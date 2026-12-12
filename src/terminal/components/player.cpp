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

std::string timestamp(int seconds) {
    auto remainder = seconds % 60;
    return std::to_string(seconds / 60) + (remainder < 10 ? ":0" : ":") + std::to_string(remainder);
}

void transport(PlayerScene& scene, unsigned rows, const PlaybackSnapshot& playback) {
    if (rows < 3) return;
    unsigned row = rows >= 7 ? 5 : 1;
    auto label = playback.playing ? "[Space] Pause" : "[Space] Play";
    auto width = scene.frame.write(row, 0, label, playback.playing ? Style::Focus : Style::Normal);
    if (width) scene.hits.push_back({0, static_cast<int>(row), static_cast<int>(width), 1, Control::TogglePlayback});
    scene.frame.write(row, 16, timestamp(playback.elapsed) + " / " + timestamp(playback.duration));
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
    if (view.playback) transport(scene, rows, *view.playback);
    if (rows > 1) exit_footer(scene, rows - 1, view.exit_focused);
    return scene;
}
}

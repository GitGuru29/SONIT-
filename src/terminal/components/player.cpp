#include "player.hpp"
#include <algorithm>

namespace sonit::terminal {
namespace {
void brand_header(Frame& frame) {
    frame.write(0, 0, "SONIT", Style::Heading);
}

void track_metadata(Frame& frame, unsigned rows, unsigned columns, PlayerView view) {
    if (rows < 5) return;
    auto write_line = [&](unsigned row, std::string_view text, Style style) {
        CellRow line(columns);
        line.write(0, text);
        frame.write(row, 0, line.text(), style);
    };
    write_line(2, view.title.empty() ? "Nothing playing" : view.title, Style::Heading);
    if (rows >= 6) write_line(3, view.artist, Style::Secondary);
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
    if (columns >= 40 && rows > 1) {
        auto width = scene.frame.write(0, columns - 20, "/ Commands", Style::Secondary);
        scene.hits.push_back({static_cast<int>(columns - 20), 0, static_cast<int>(width), 1, Control::Commands});
        width = scene.frame.write(0, columns - 7, "? Help", Style::Secondary);
        scene.hits.push_back({static_cast<int>(columns - 7), 0, static_cast<int>(width), 1, Control::Help});
    }
    const bool show_cover = view.playback && columns >= 58 && rows >= 9;
    if (show_cover) {
        unsigned height = std::min({20u, rows - 2, (columns - 30) / 4});
        scene.cover = ImageArea{columns - 2 * height - 2, 1, 2 * height, height};
    }
    track_metadata(scene.frame, rows, show_cover ? scene.cover->column - 2 : columns, view);
    if (show_cover && !view.image_ready) {
        // Keep the transport and metadata in the left pane.
        unsigned x = columns - 16;
        scene.frame.write(1, x, "    ▄████▄", Style::Secondary);
        scene.frame.write(2, x, "  ▄██▀  ▀██▄", Style::Secondary);
        scene.frame.write(3, x, "  ███ ▪▪ ███", Style::Secondary);
        scene.frame.write(4, x, "  ▀██▄  ▄██▀", Style::Secondary);
        scene.frame.write(5, x, "    ▀████▀", Style::Secondary);
    }
    if (view.playback) transport(scene, rows, *view.playback);
    if (rows > 1) exit_footer(scene, rows - 1, view.exit_focused);
    return scene;
}
}

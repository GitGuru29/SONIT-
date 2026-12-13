#include "palette.hpp"
#include <algorithm>
#include <cctype>

namespace sonit::terminal {
namespace {
struct Entry { std::string_view name, description; };

Entry entry(Control action, bool playing) {
    switch (action) {
    case Control::TogglePlayback: return playing ? Entry{"Pause", "Pause the demo clock"} : Entry{"Play", "Resume the demo clock"};
    case Control::Help: return {"Show help", "View keyboard controls"};
    case Control::Exit: return {"Quit SONIT", "Close this session"};
    default: return {};
    }
}

bool fuzzy(std::string_view text, std::string_view query) {
    for (unsigned char letter : text) {
        if (query.empty()) break;
        if (std::tolower(letter) == std::tolower(static_cast<unsigned char>(query.front())))
            query.remove_prefix(1);
    }
    return query.empty();
}
}

void Palette::open(Overlay next) {
    mode = next;
    query.clear();
    selected = 0;
}

void Palette::remember(Control action) {
    std::erase(recent, action);
    recent.insert(recent.begin(), action);
}

std::vector<Control> Palette::matches(bool demo, bool playing) const {
    auto actions = recent;
    for (auto command : {Control::TogglePlayback, Control::Help, Control::Exit})
        if (std::find(actions.begin(), actions.end(), command) == actions.end()) actions.push_back(command);
    std::erase_if(actions, [&](Control action) {
        return (!demo && action == Control::TogglePlayback) || !fuzzy(entry(action, playing).name, query);
    });
    return actions;
}

std::optional<Control> Palette::key(const KeyEvent& event, bool demo, bool playing) {
    if (event.key == Key::Escape) {
        open(Overlay::Closed);
        return {};
    }
    if (mode == Overlay::ConfirmExit && event.key == Key::Enter) return Control::ConfirmExit;
    if (mode != Overlay::Palette) return {};
    auto actions = matches(demo, playing);
    switch (event.key) {
    case Key::Text:
        if (query.size() + event.text.size() <= 256) query += event.text;
        selected = 0;
        break;
    case Key::Backspace:
        if (!query.empty()) {
            auto last = query.size() - 1;
            while (last && (static_cast<unsigned char>(query[last]) & 0xc0) == 0x80) --last;
            query.resize(last);
        }
        selected = 0;
        break;
    case Key::Up: if (selected) --selected; break;
    case Key::Down: if (selected + 1 < actions.size()) ++selected; break;
    case Key::Enter: if (selected < actions.size()) return actions[selected]; break;
    default: break;
    }
    return {};
}

PlayerScene Palette::compose(unsigned rows, unsigned columns, ColorMode colors, bool demo, bool playing) const {
    PlayerScene scene{Frame(rows, columns, colors), {}, {}};
    auto button = [&](unsigned row, std::string_view text, Control action, Style style) {
        auto width = scene.frame.write(row, 0, text, style);
        if (width) scene.hits.push_back({0, static_cast<int>(row), static_cast<int>(width), 1, action});
    };
    if (mode == Overlay::Help) {
        scene.frame.write(0, 0, "Keyboard controls", Style::Heading);
        scene.frame.write(1, 0, "/  Commands     ?  Help");
        if (demo) scene.frame.write(2, 0, "Space  Play / pause");
        scene.frame.write(3, 0, "Tab  Focus exit     Ctrl+C  Quit");
        button(4, "Esc  Back", Control::Back, Style::Focus);
    } else if (mode == Overlay::ConfirmExit) {
        scene.frame.write(0, 0, "Quit SONIT?", Style::Heading);
        button(1, "Enter  Quit", Control::ConfirmExit, Style::Focus);
        button(2, "Esc  Cancel", Control::Back, Style::Normal);
    } else {
        scene.frame.write(0, 0, "Commands", Style::Heading);
        scene.frame.write(1, 0, "> " + query);
        auto actions = matches(demo, playing);
        unsigned visible = rows > 3 ? rows - 3 : 0;
        unsigned first = selected >= visible && visible ? selected - visible + 1 : 0;
        for (unsigned i = first; i < actions.size() && i - first < visible; ++i) {
            auto item = entry(actions[i], playing);
            std::string label = i == selected ? "> " : "  ";
            label += item.name;
            label += "   ";
            label += item.description;
            button(2 + i - first, label, actions[i], i == selected ? Style::Focus : Style::Normal);
        }
        if (actions.empty()) scene.frame.write(2, 0, "No matching commands", Style::Secondary);
        if (rows > 2) button(rows - 1, "Esc  Back", Control::Back, Style::Secondary);
    }
    return scene;
}
}

#include "theme.hpp"
#include <cstdlib>

namespace sonit::terminal {
namespace {
std::string_view environment(const char* name) {
    const char* value = std::getenv(name);
    return value ? value : "";
}
}

ColorMode terminal_colors() {
    if (!environment("NO_COLOR").empty()) return ColorMode::Monochrome;
    auto color = environment("COLORTERM");
    if (color == "truecolor" || color == "24bit") return ColorMode::TrueColor;
    if (environment("TERM").ends_with("256color")) return ColorMode::Indexed;
    return ColorMode::Monochrome;
}

std::string_view rendition(Style style, ColorMode colors) {
    // Each rendition fully specifies its attributes, independent of the preceding cell.
    switch (style) {
    case Style::Heading:
        if (colors == ColorMode::TrueColor) return "\033[0;1;38;2;205;214;244m";
        if (colors == ColorMode::Indexed) return "\033[0;1;38;5;189m";
        return "\033[1m";
    case Style::Secondary:
        if (colors == ColorMode::TrueColor) return "\033[0;38;2;166;173;200m";
        if (colors == ColorMode::Indexed) return "\033[0;38;5;146m";
        return "\033[0m";
    case Style::Focus:
        if (colors == ColorMode::TrueColor) return "\033[0;1;38;2;249;226;175m";
        if (colors == ColorMode::Indexed) return "\033[0;1;38;5;223m";
        return "\033[1m";
    case Style::Bold:
        return colors == ColorMode::Monochrome ? "\033[1m" : "\033[0;1m";
    case Style::Normal:
        return "\033[0m";
    }
    return "\033[0m";
}
}

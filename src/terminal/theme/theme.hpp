#pragma once
#include <string_view>

namespace sonit::terminal {

enum class ColorMode { Monochrome, Indexed, TrueColor };
enum class Style { Normal, Bold, Heading, Secondary, Focus };

ColorMode terminal_colors();
std::string_view rendition(Style style, ColorMode colors);

}

#include "ansi.hpp"

namespace sonit::terminal {
unsigned Frame::write(unsigned row, unsigned column, std::string_view text, Style style) {
    if (row >= rows_ || column >= columns_ || text.empty()) return 0;
    auto line = lines_.try_emplace(row, columns_).first;
    return line->second.write(column, text, style);
}

namespace {
void append_row(std::string& output, unsigned row, unsigned columns,
                const CellRow* before, const CellRow* after, ColorMode colors) {
    const Cell blank;
    // On fresh rows write internal spaces with the text in one run.
    if (!before && after) {
        while (columns && (*after)[columns - 1] == blank) --columns;
    }
    bool positioned = false;
    Style style = Style::Normal;
    for (unsigned column = 0; column < columns;) {
        const Cell& cell = after ? (*after)[column] : blank;
        const Cell& old = before ? (*before)[column] : blank;
        // Visit leading cells only. Writing a wide glyph covers its continuation.
        if (cell != old || (!before && positioned)) {
            if (!positioned) {
                output += "\033[" + std::to_string(row + 1) + ";" + std::to_string(column + 1) + "H";
                positioned = true;
            }
            if (cell.style != style) {
                output += rendition(cell.style, colors);
                style = cell.style;
            }
            output += cell.text;
        } else {
            positioned = false;
        }
        column += cell.width;
    }
    if (style != Style::Normal) output += "\033[0m";
}
}

std::string Frame::diff(const Frame* previous, bool preserve_images) const {
    std::string output;
    if (!previous || rows_ != previous->rows_ || columns_ != previous->columns_ || colors_ != previous->colors_) {
        output = "\033[0m";
        if (preserve_images) {
            // ED 2 also drops Kitty's resident image data.
            for (unsigned row = 1; row <= rows_; ++row)
                output += "\033[" + std::to_string(row) + ";1H\033[2K";
        } else {
            output += "\033[2J";
        }
        previous = nullptr;
    }
    for (const auto& [row, line] : lines_) {
        const CellRow* baseline = nullptr;
        if (previous) {
            auto old = previous->lines_.find(row);
            if (old != previous->lines_.end()) baseline = &old->second;
        }
        append_row(output, row, columns_, baseline, &line, colors_);
    }
    if (previous) {
        for (const auto& [row, line] : previous->lines_) {
            if (!lines_.contains(row)) append_row(output, row, columns_, &line, nullptr, colors_);
        }
    }
    return output;
}
}

#pragma once
#include "terminal/theme/theme.hpp"
#include <string>
#include <string_view>
#include <vector>

namespace sonit::terminal {


struct Cell {
    std::string text = " ";
    int width = 1; // A continuation cell has width zero.
    Style style = Style::Normal;
    bool operator==(const Cell&) const = default;
};

class CellRow {
public:
    explicit CellRow(unsigned columns) : cells(columns) {}
    // Write complete graphemes that fit. Return the number of columns written.
    unsigned write(unsigned column, std::string_view text, Style style = Style::Normal);
    const Cell& operator[](unsigned column) const { return cells.at(column); }
    // Serialize the row, omitting blank cells after the last glyph.
    std::string text() const;

private:
    void erase_glyph(unsigned column);
    std::vector<Cell> cells;
};

}

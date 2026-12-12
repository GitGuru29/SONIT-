#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace sonit::terminal {

struct Cell {
    std::string text = " ";
    int width = 1; // A continuation cell has width zero.
};

class CellRow {
public:
    explicit CellRow(unsigned columns) : cells(columns) {}
    // Write complete graphemes that fit. Return the number of columns written.
    unsigned write(unsigned column, std::string_view text);
    // Serialize the row, omitting blank cells after the last glyph.
    std::string text() const;

private:
    void erase_glyph(unsigned column);
    std::vector<Cell> cells;
};

}

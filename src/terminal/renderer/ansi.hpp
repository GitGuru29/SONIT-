#pragma once
#include "terminal/layout/cell_row.hpp"
#include <map>

namespace sonit::terminal {

class Frame {
public:
    Frame(unsigned rows, unsigned columns, ColorMode colors = ColorMode::Monochrome)
        : rows_(rows), columns_(columns), colors_(colors) {}
    unsigned write(unsigned row, unsigned column, std::string_view text, Style style = Style::Normal);

    // A null baseline requests a full repaint. The caller commits this frame
    // only after the entire returned byte string reaches the terminal.
    std::string diff(const Frame* previous, bool preserve_images = false) const;

private:
    unsigned rows_, columns_;
    ColorMode colors_;
    std::map<unsigned, CellRow> lines_;
};

}

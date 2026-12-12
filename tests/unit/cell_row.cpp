#include "terminal/layout/cell_row.hpp"
#include <stdexcept>

using sonit::terminal::CellRow;

void check(std::string_view input, unsigned columns, std::string_view expected, unsigned width) {
    CellRow row(columns);
    if (row.write(0, input) != width || row.text() != expected)
        throw std::runtime_error("layout mismatch for " + std::string(input));
}

int main() {
    check("SONIT", 3, "SON", 3);
    check("a界", 2, "a", 1);
    check("界", 0, "", 0);
    check("界a", 3, "界a", 3);
    check("e\u0301x", 1, "e\u0301", 1);
    check("\u0301", 1, "◌\u0301", 1);
    check("👩🏽‍💻", 1, "", 0);
    check("👩🏽‍💻!", 3, "👩🏽‍💻!", 3);
    check("🇱🇰", 2, "🇱🇰", 2);
    check("♥️", 2, "♥️", 2);
    check("·", 1, "·", 1);
    check("\033\n\xff", 3, "���", 3);

    CellRow row(5);
    row.write(0, "界界!");
    row.write(1, "語");
    if (row.text() != " 語 !") throw std::runtime_error("overlapping wide glyphs");
    row.write(1, "A");
    if (row.text() != " A  !") throw std::runtime_error("stale continuation");
    if (row.write(5, "X") != 0) throw std::runtime_error("outside viewport");
}

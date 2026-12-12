#include "cell_row.hpp"

#include <unicode/brkiter.h>
#include <unicode/uchar.h>
#include <unicode/utf8.h>
#include <limits>
#include <algorithm>
#include <utility>
#include <memory>
#include <stdexcept>

namespace sonit::terminal {
namespace {
icu::UnicodeString sanitize(std::string_view input) {
    if (input.size() > std::numeric_limits<int32_t>::max())
        throw std::length_error("terminal text exceeds ICU length limit");
    icu::UnicodeString result;
    const auto length = static_cast<int32_t>(input.size());
    const auto* bytes = reinterpret_cast<const uint8_t*>(input.data());
    for (int32_t i = 0; i < length;) {
        UChar32 cp;
        U8_NEXT_OR_FFFD(bytes, i, length, cp);
        const auto type = u_charType(cp);
        if (type == U_CONTROL_CHAR || type == U_LINE_SEPARATOR || type == U_PARAGRAPH_SEPARATOR
            || u_hasBinaryProperty(cp, UCHAR_BIDI_CONTROL))
            cp = 0xfffd;
        result.append(cp);
    }
    return result;
}

Cell make_cell(const icu::UnicodeString& cluster) {
    bool has_base = false;
    bool wide = false;
    bool default_emoji = false;
    bool emoji = false;
    bool emoji_style = false;
    bool text_style = false;
    for (int32_t i = 0; i < cluster.length();) {
        const auto cp = cluster.char32At(i);
        i += U16_LENGTH(cp);
        const auto category = u_charType(cp);
        emoji_style |= cp == 0xfe0f || cp == 0x20e3;
        text_style |= cp == 0xfe0e;
        if (category == U_NON_SPACING_MARK || category == U_ENCLOSING_MARK
            || category == U_COMBINING_SPACING_MARK || category == U_FORMAT_CHAR)
            continue;
        has_base = true;
        const auto width = u_getIntPropertyValue(cp, UCHAR_EAST_ASIAN_WIDTH);
        wide |= width == U_EA_WIDE || width == U_EA_FULLWIDTH;
        default_emoji |= u_hasBinaryProperty(cp, UCHAR_EMOJI_PRESENTATION);
        emoji |= u_hasBinaryProperty(cp, UCHAR_EMOJI);
    }
    std::string text = has_base ? "" : "◌";
    cluster.toUTF8String(text);
    return {std::move(text), wide || (!text_style && (default_emoji || (emoji && emoji_style))) ? 2 : 1};
}
}

void CellRow::erase_glyph(unsigned column) {
    if (cells[column].width == 0) cells[column - 1] = {};
    if (cells[column].width == 2) cells[column + 1] = {};
    cells[column] = {};
}

unsigned CellRow::write(unsigned column, std::string_view text, Style style) {
    if (column >= cells.size() || text.empty()) return 0;
    auto clean = sanitize(text);
    UErrorCode error = U_ZERO_ERROR;
    std::unique_ptr<icu::BreakIterator> breaks(
        icu::BreakIterator::createCharacterInstance(icu::Locale::getRoot(), error));
    if (U_FAILURE(error)) throw std::runtime_error(u_errorName(error));
    breaks->setText(clean);
    unsigned cursor = column;
    for (auto start = breaks->first(), end = breaks->next();
         end != icu::BreakIterator::DONE; start = end, end = breaks->next()) {
        auto glyph = make_cell(clean.tempSubStringBetween(start, end));
        glyph.style = style;
        const unsigned width = glyph.width;
        if (width > cells.size() - cursor) break;
        erase_glyph(cursor);
        if (width == 2) {
            erase_glyph(cursor + 1);
            cells[cursor + 1] = {"", 0, style};
        }
        cells[cursor] = std::move(glyph);
        cursor += width;
    }
    return cursor - column;
}

std::string CellRow::text() const {
    std::string result;
    auto end = std::find_if(cells.rbegin(), cells.rend(),
                            [](const Cell& cell) { return cell.text != " "; }).base();
    for (auto it = cells.begin(); it != end; ++it) result += it->text;
    return result;
}
}

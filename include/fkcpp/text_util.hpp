#pragma once

#include <cstddef>
#include <string>

namespace fkcpp {

// Terminal cell-width helpers. Text is a u32string (code points) throughout
// fkcpp-term; width is the number of terminal cells needed to render it.
// Logic mirrors pyterm.terminal.char_width exactly.

// Terminal cell width of one code point:
//   0 for zero-width joiners/selectors and combining marks (they attach to a
//     preceding glyph, occupying no cell of their own)
//   2 for East-Asian Wide/Fullwidth characters (CJK, wide emoji, ...)
//   1 for everything else
int char_width(char32_t code_point);

// Total terminal cells needed to render text (0 for empty).
int display_width(const std::u32string& text);

}  // namespace fkcpp

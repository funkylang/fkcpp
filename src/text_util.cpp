#include <fkcpp/text_util.hpp>

#include <unicode/uchar.h>   // ICU: u_charType, u_getIntPropertyValue, EAW enum

namespace fkcpp {

namespace {

// Zero-width characters pyterm treats specially (ZWSP, ZWNJ, ZWJ, VS15, VS16).
constexpr char32_t kZeroWidthSet[] = {0x200B, 0x200C, 0x200D, 0xFE0E, 0xFE0F};

bool in_zero_width_set(char32_t code_point) {
  for (const char32_t candidate : kZeroWidthSet) {
    if (code_point == candidate) {
      return true;
    }
  }
  return false;
}

// True when the character is a combining mark (Mn, Mc, or Me): it attaches
// to a preceding glyph and occupies no cell of its own.
bool is_combining_mark(char32_t code_point) {
  UCharCategory category = static_cast<UCharCategory>(u_charType(code_point));
  return category == U_NON_SPACING_MARK ||
         category == U_COMBINING_SPACING_MARK ||
         category == U_ENCLOSING_MARK;
}

// True for East-Asian Wide (W) or Fullwidth (F): two terminal cells.
bool is_wide_or_fullwidth(char32_t code_point) {
  int east_asian_width =
      u_getIntPropertyValue(code_point, UCHAR_EAST_ASIAN_WIDTH);
  return east_asian_width == U_EA_WIDE || east_asian_width == U_EA_FULLWIDTH;
}

}  // namespace

int char_width(char32_t code_point) {
  if (is_combining_mark(code_point) || in_zero_width_set(code_point)) {
    return 0;
  }
  if (is_wide_or_fullwidth(code_point)) {
    return 2;
  }
  return 1;
}

int display_width(const std::u32string& text) {
  int total = 0;
  for (const char32_t code_point : text) {
    total += char_width(code_point);
  }
  return total;
}

}  // namespace fkcpp

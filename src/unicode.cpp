#include <fkcpp/unicode.hpp>

#include <unicode/uchar.h>  // ICU: u_charType, u_getIntPropertyValue, EAW enum

namespace fkcpp::unicode {

namespace {

constexpr char32_t REPLACEMENT_CHARACTER =
    0xFFFD;  // U+FFFD REPLACEMENT CHARACTER

// Advance past a single invalid leading byte and signal replacement.
char32_t consume_invalid(std::size_t* position) {
  (*position)++;  // drop the one invalid byte so decoding always progresses
  return REPLACEMENT_CHARACTER;
}

// Zero-width characters pyterm treats specially (ZWSP, ZWNJ, ZWJ, VS15, VS16).
constexpr char32_t ZERO_WIDTH_SET[] = {0x200B, 0x200C, 0x200D, 0xFE0E, 0xFE0F};

bool in_zero_width_set(char32_t code_point) {
  for (const char32_t candidate : ZERO_WIDTH_SET) {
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
         category == U_COMBINING_SPACING_MARK || category == U_ENCLOSING_MARK;
}

// True for East-Asian Wide (W) or Fullwidth (F): two terminal cells.
bool is_wide_or_fullwidth(char32_t code_point) {
  int east_asian_width =
      u_getIntPropertyValue(code_point, UCHAR_EAST_ASIAN_WIDTH);
  return east_asian_width == U_EA_WIDE || east_asian_width == U_EA_FULLWIDTH;
}

}  // namespace

// ------------------------------------------------------------------ UTF-8
// codec

void encode(std::string& out, char32_t code_point) {
  if (code_point > 0x10FFFF || (code_point >= 0xD800 && code_point <= 0xDFFF)) {
    code_point = REPLACEMENT_CHARACTER;
  }

  if (code_point < 0x80) {
    out += static_cast<char>(code_point);
  } else if (code_point < 0x800) {
    out += static_cast<char>(0xC0 | (code_point >> 6));
    out += static_cast<char>(0x80 | (code_point & 0x3F));
  } else if (code_point < 0x10000) {
    out += static_cast<char>(0xE0 | (code_point >> 12));
    out += static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (code_point & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (code_point >> 18));
    out += static_cast<char>(0x80 | ((code_point >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (code_point & 0x3F));
  }
}

std::string encode(const std::u32string& text) {
  std::string result;
  for (const char32_t code_point : text) {
    encode(result, code_point);
  }
  return result;
}

char32_t decode_next(const uint8_t* bytes, std::size_t length,
                     std::size_t* position) {
  if (*position >= length) {
    return REPLACEMENT_CHARACTER;  // nothing left to read
  }

  const uint8_t lead = bytes[*position];
  char32_t code_point = 0;

  if (lead < 0x80) {
    code_point = lead;
    *position += 1;
  } else if ((lead & 0xE0) == 0xC0) {
    // Two-byte: reject overlong ASCII encodings.
    if (*position + 1 >= length || (lead & 0x1E) == 0) {
      return consume_invalid(position);
    }
    code_point = (static_cast<char32_t>(lead & 0x1F) << 6) |
                 (bytes[*position + 1] & 0x3F);
    if (code_point < 0x80) {
      return consume_invalid(position);
    }
    *position += 2;
  } else if ((lead & 0xF0) == 0xE0) {
    // Three-byte: reject overlong and UTF-16 surrogates.
    if (*position + 2 >= length) {
      return consume_invalid(position);
    }
    code_point = (static_cast<char32_t>(lead & 0x0F) << 12) |
                 (static_cast<char32_t>(bytes[*position + 1] & 0x3F) << 6) |
                 (static_cast<char32_t>(bytes[*position + 2] & 0x3F));
    if (code_point < 0x800 || (code_point >= 0xD800 && code_point <= 0xDFFF)) {
      return consume_invalid(position);
    }
    *position += 3;
  } else if ((lead & 0xF8) == 0xF0) {
    // Four-byte: reject overlong and > U+10FFFF.
    if (*position + 3 >= length) {
      return consume_invalid(position);
    }
    code_point = (static_cast<char32_t>(lead & 0x07) << 18) |
                 (static_cast<char32_t>(bytes[*position + 1] & 0x3F) << 12) |
                 (static_cast<char32_t>(bytes[*position + 2] & 0x3F) << 6) |
                 (bytes[*position + 3] & 0x3F);
    if (code_point < 0x10000 || code_point > 0x10FFFF) {
      return consume_invalid(position);
    }
    *position += 4;
  } else {
    // Continuation byte without a lead: invalid.
    return consume_invalid(position);
  }

  return code_point;
}

std::u32string decode(const uint8_t* bytes, std::size_t length) {
  std::u32string result;
  result.reserve(length / 2 + 1);  // average-case hint
  std::size_t position = 0;
  while (position < length) {
    result += decode_next(bytes, length, &position);
  }
  return result;
}

// ---------------------------------------------------------------- Cell width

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

}  // namespace fkcpp::unicode

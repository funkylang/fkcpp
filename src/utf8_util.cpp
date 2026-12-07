#include <fkcpp/utf8_util.hpp>

namespace fkcpp::utf8 {

namespace {

constexpr char32_t kReplacement = 0xFFFD;   // U+FFFD REPLACEMENT CHARACTER

// Advance past a single invalid leading byte and signal replacement.
char32_t consume_invalid(const uint8_t* /*bytes*/, std::size_t /*length*/,
                         std::size_t* position) {
  (*position)++;   // drop the one invalid byte so decoding always progresses
  return kReplacement;
}

}  // namespace

void encode(std::string& out, char32_t code_point) {
  if (code_point > 0x10FFFF || (code_point >= 0xD800 && code_point <= 0xDFFF)) {
    code_point = kReplacement;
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

char32_t decode_next(const uint8_t* bytes, std::size_t length,
                     std::size_t* position) {
  if (*position >= length) {
    return kReplacement;   // nothing left to read
  }

  const uint8_t lead = bytes[*position];
  char32_t code_point = 0;

  if (lead < 0x80) {
    code_point = lead;
    *position += 1;
  } else if ((lead & 0xE0) == 0xC0) {
    // Two-byte: reject overlong ASCII encodings.
    if (*position + 1 >= length || (lead & 0x1E) == 0) {
      return consume_invalid(bytes, length, position);
    }
    code_point = (static_cast<char32_t>(lead & 0x1F) << 6) |
                 (bytes[*position + 1] & 0x3F);
    if (code_point < 0x80) {
      return consume_invalid(bytes, length, position);
    }
    *position += 2;
  } else if ((lead & 0xF0) == 0xE0) {
    // Three-byte: reject overlong and UTF-16 surrogates.
    if (*position + 2 >= length) {
      return consume_invalid(bytes, length, position);
    }
    code_point = (static_cast<char32_t>(lead & 0x0F) << 12) |
                 (static_cast<char32_t>(bytes[*position + 1] & 0x3F) << 6) |
                 (bytes[*position + 2] & 0x3F);
    if (code_point < 0x800 || (code_point >= 0xD800 && code_point <= 0xDFFF)) {
      return consume_invalid(bytes, length, position);
    }
    *position += 3;
  } else if ((lead & 0xF8) == 0xF0) {
    // Four-byte: reject overlong and > U+10FFFF.
    if (*position + 3 >= length) {
      return consume_invalid(bytes, length, position);
    }
    code_point = (static_cast<char32_t>(lead & 0x07) << 18) |
                 (static_cast<char32_t>(bytes[*position + 1] & 0x3F) << 12) |
                 (static_cast<char32_t>(bytes[*position + 2] & 0x3F) << 6) |
                 (bytes[*position + 3] & 0x3F);
    if (code_point < 0x10000 || code_point > 0x10FFFF) {
      return consume_invalid(bytes, length, position);
    }
    *position += 4;
  } else {
    // Continuation byte without a lead: invalid.
    return consume_invalid(bytes, length, position);
  }

  return code_point;
}

std::u32string decode(const uint8_t* bytes, std::size_t length) {
  std::u32string result;
  result.reserve(length / 2 + 1);   // average-case hint
  std::size_t position = 0;
  while (position < length) {
    result += decode_next(bytes, length, &position);
  }
  return result;
}

}  // namespace fkcpp::utf8

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace fkcpp::unicode {

// Unicode character utilities. Pure, dependency-free functions over code
// points: UTF-8 codec (byte-level representation) and terminal cell width
// (rendering metadata from the Unicode standard). No terminal logic here.

// ------------------------------------------------------------------ UTF-8
// codec

// Maximum bytes one code point may occupy in UTF-8.
constexpr int MAX_CODE_POINT_BYTES = 4;

// Append the UTF-8 encoding of one code point to out. Invalid code points
// (surrogates, > U+10FFFF) are encoded as U+FFFD so callers stay total.
void encode(std::string& out, char32_t code_point);

// Encode an entire code-point string as UTF-8 bytes.
std::string encode(const std::u32string& text);

// Decode the longest valid code point at the start of a byte buffer.
// Returns the code point and advances *position past it (returns U+FFFD when
// none remain or on an invalid leading sequence).
char32_t decode_next(const uint8_t* bytes, std::size_t length,
                     std::size_t* position);

// Decode an entire byte buffer into code points (replacement semantics).
std::u32string decode(const uint8_t* bytes, std::size_t length);

// ---------------------------------------------------------------- Cell width

// Terminal cell width of one code point:
//   0 for zero-width joiners/selectors and combining marks (they attach to a
//     preceding glyph, occupying no cell of their own)
//   2 for East-Asian Wide/Fullwidth characters (CJK, wide emoji, ...)
//   1 for everything else
int char_width(char32_t code_point);

// Total terminal cells needed to render text (0 for empty).
int display_width(const std::u32string& text);

}  // namespace fkcpp::unicode

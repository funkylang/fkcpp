#pragma once

#include <cstdint>
#include <cstddef>
#include <string>

namespace fkcpp {

// UTF-8 codec shared at the I/O boundary. Decoding turns raw keyboard bytes
// into code points (KeyScanner); encoding turns code points into the UTF-8
// bytes a terminal expects (Terminal). Both are pure, dependency-free.

namespace utf8 {

// Append the UTF-8 encoding of one code point to out. Invalid code points
// (surrogates, > U+10FFFF) are encoded as U+FFFD so callers stay total.
void encode(std::string& out, char32_t code_point);

// Maximum bytes one code point may occupy in UTF-8.
constexpr int kMaxCodePointBytes = 4;

// Decode the longest valid code point at the start of a byte buffer.
// Returns the code point and advances *position past it (0 if none remain).
// On an invalid or truncated leading sequence, returns U+FFFD and advances
// past the single invalid byte so decoding never stalls.
char32_t decode_next(const uint8_t* bytes, std::size_t length,
                     std::size_t* position);

// Decode an entire byte buffer into code points (replacement semantics).
std::u32string decode(const uint8_t* bytes, std::size_t length);

}  // namespace utf8

}  // namespace fkcpp

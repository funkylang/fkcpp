//
//  Tests for fkcpp::unicode UTF-8 codec (include/fkcpp/unicode.hpp).
//
//  Covers: whole-string encode known vectors (ASCII, 2/3/4-byte boundaries,
//  emoji, CJK, combining marks), the total-function replacement contract
//  (surrogates, out-of-range code points), empty input, single-code-point
//  decode_next stepping, and full decode round trips.
//

#include <fkcpp/unicode.hpp>

#include <cstdint>
#include <iostream>
#include <string>

namespace {

int failures = 0;

void check(bool condition, const char *what) {
  if (condition) {
    std::cout << "ok   " << what << "\n";
  } else {
    std::cout << "FAIL " << what << "\n";
    ++failures;
  }
}

// Mixed known vector: 'A', rocket emoji (U+1F680), CJK (U+4E16),
// 'e' + combining acute (U+0301).
const std::u32string kMixedText = U"A\U0001F680\u4E16e\u0301";

// Expected UTF-8 bytes for kMixedText. Literals are split so no hex escape
// is directly followed by a hexadecimal digit character (which the compiler
// would swallow into the escape).
const char *kMixedUtf8 = "A\xF0\x9F\x9A\x80\xE4\xB8\x96" "e\xCC\x81";

}  // namespace

int main() {
  // --- whole-string encode -------------------------------------------
  check(fkcpp::unicode::encode(U"A") == "A", "ASCII encodes to itself");
  check(fkcpp::unicode::encode(U"\u00A2") == "\xC2\xA2",
        "2-byte boundary (U+00A2)");
  check(fkcpp::unicode::encode(U"\u4E16") == "\xE4\xB8\x96",
        "3-byte boundary (U+4E16)");
  check(fkcpp::unicode::encode(U"\U0001F680") == "\xF0\x9F\x9A\x80",
        "4-byte boundary (U+1F680 rocket)");
  check(fkcpp::unicode::encode(kMixedText) == kMixedUtf8,
        "mixed known vector (emoji + CJK + combining)");
  check(fkcpp::unicode::encode(U"").empty(), "empty string encodes to empty");

  // Byte-length contract per code-point size.
  check(fkcpp::unicode::encode(U"A").size() == 1, "ASCII occupies 1 byte");
  check(fkcpp::unicode::encode(U"\u00A2").size() == 2,
        "U+00A2 occupies 2 bytes");
  check(fkcpp::unicode::encode(U"\u4E16").size() == 3,
        "U+4E16 occupies 3 bytes");
  check(fkcpp::unicode::encode(U"\U0001F680").size() == 4,
        "U+1F680 occupies 4 bytes");

  // --- total-function replacement contract ----------------------------
  const std::string replacement = "\xEF\xBF\xBD";  // U+FFFD in UTF-8
  check(fkcpp::unicode::encode(std::u32string(1, char32_t(0xD800))) ==
        replacement,
        "surrogate encodes as U+FFFD");
  check(fkcpp::unicode::encode(std::u32string(1, char32_t(0x110000))) ==
        replacement,
        "out-of-range code point encodes as U+FFFD");

  // --- decode round trip ------------------------------------------------
  const std::string mixed_utf8 = fkcpp::unicode::encode(kMixedText);
  const std::u32string decoded_mixed = fkcpp::unicode::decode(
    reinterpret_cast<const uint8_t *>(mixed_utf8.data()), mixed_utf8.size());
  check(decoded_mixed == kMixedText, "decode(encode(text)) round trip");

  // --- decode_next stepping ---------------------------------------------
  const uint8_t bytes[] = {0x41, 0xF0, 0x9F, 0x9A, 0x80};
  std::size_t position = 0;
  const char32_t first = fkcpp::unicode::decode_next(bytes, sizeof(bytes),
                                                     &position);
  check(first == U'A' && position == 1, "decode_next returns 'A', advances 1");
  const char32_t second =
    fkcpp::unicode::decode_next(bytes, sizeof(bytes), &position);
  check(second == U'\U0001F680' && position == 5,
        "decode_next returns rocket, advances 4");
  const char32_t exhausted =
    fkcpp::unicode::decode_next(bytes, sizeof(bytes), &position);
  check(exhausted == 0xFFFD, "decode_next past the end yields U+FFFD");

  if (failures == 0) {
    std::cout << "\nall unicode codec tests passed\n";
    return 0;
  }
  std::cout << "\n" << failures << " test(s) FAILED\n";
  return 1;
}
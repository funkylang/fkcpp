// Verify fkcpp-term char_width/display_width against known Unicode widths,
// including modern emoji and CJK (the ICU integration).
#include <fkcpp/unicode.hpp>
#include <cstdio>
#include <string>

namespace {
int failures = 0;

void expect(int actual, int expected, const char* label) {
  bool ok = (actual == expected);
  if (!ok) {
    ++failures;
  }
  std::printf("%-24s width=%d (expected %d) %s\n", label, actual, expected,
              ok ? "OK" : "FAIL");
}

void check_width(char32_t code_point, int expected, const char* label) {
  expect(fkcpp::unicode::char_width(code_point), expected, label);
}
}  // namespace

int main() {
  // Narrow ASCII.
  check_width('a', 1, "letter a");
  // Combining diaeresis (U+0308) -> 0 cells.
  check_width(0x0308, 0, "combining diaeresis");
  // CJK Unified Ideograph -> 2 cells.
  check_width(0x4E2D, 2, "CJK hanzi");
  // Rocket emoji (U+1F680) -> 2 cells (modern Unicode EAW).
  check_width(0x1F680, 2, "rocket emoji");
  // Zero-width joiner (U+200D) -> 0 cells.
  check_width(0x200D, 0, "zero width joiner");

  // display_width of a short mixed string "hi" (narrow x2).
  const char32_t hi_chars[] = {'h', 'i'};
  std::u32string hi_text(hi_chars, 2);
  expect(fkcpp::unicode::display_width(hi_text), 2, "display 'hi'");

  // display_width of a string with one emoji + space (2 + 1).
  const char32_t rocket_space_chars[] = {0x1F680, ' '};
  std::u32string rocket_text(rocket_space_chars, 2);
  expect(fkcpp::unicode::display_width(rocket_text), 3, "display rocket+space");

  std::printf("\nchar_width test: %s (%d failures)\n",
              failures == 0 ? "ALL PASS" : "FAILURES", failures);

  return failures > 0;
}

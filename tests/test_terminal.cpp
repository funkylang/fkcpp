//
//  Tests for fkcpp::term text attributes — Cell attribute state, Canvas
//  drawing-state API, and Terminal::update()'s toggle-pair SGR emission
//  (design doc fkcpp-wm §B.1). update() is PURE (no io, no PTY): a resized
//  Terminal with drawn cells is the whole fixture; hardware tracking
//  resumes across updates exactly as it does in an application loop.
//

#include <fkcpp/terminal.hpp>

#include <iostream>
#include <string>

using fkcpp::term::text_attribute;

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

bool contains(const std::string &haystack, const std::string &needle) {
  return haystack.find(needle) != std::string::npos;
}

// ---------------------------------------------------------------------------
// Canvas side: the drawing-state API and cell-level attribute state.
void test_canvas_drawing_state() {
  fkcpp::term::Canvas canvas(10, 2);

  const uint16_t bold_italic =
      static_cast<uint16_t>(text_attribute::bold | text_attribute::italic);
  canvas.set_text_attributes(text_attribute::bold | text_attribute::italic);
  canvas.draw_text(0, 0, U"Hi");
  check(canvas.get_cell(0, 0).text_attributes == bold_italic &&
            canvas.get_cell(1, 0).text_attributes == bold_italic,
        "drawn cells carry the current attribute drawing state");
  check(canvas.get_cell(5, 0).text_attributes == 0, "undrawn cells stay plain");

  canvas.add_text_attributes(text_attribute::underline);
  canvas.draw_text(0, 1, U"U");
  check(canvas.get_cell(0, 1).text_attributes ==
            (bold_italic | static_cast<uint16_t>(text_attribute::underline)),
        "add_text_attributes ORs into the mask");

  canvas.clear_text_attributes();
  canvas.draw_text(1, 1, U"C");
  check(canvas.get_cell(1, 1).text_attributes == 0,
        "clear_text_attributes resets the mask");

  // Attribute-only differences participate in the cell equality that
  // Terminal::update() diffs on.
  fkcpp::term::Cell plain_cell(U'A', 0x000000, 0xFFFFFF);
  fkcpp::term::Cell styled_cell = plain_cell;
  styled_cell.text_attributes = static_cast<uint16_t>(text_attribute::bold);
  check(!(plain_cell == styled_cell),
        "operator== distinguishes an attribute-only difference");
}

// ---------------------------------------------------------------------------
// Emission side: toggle pairs across updates (Funky terminal.fky:1131-1190).
void test_attribute_emission_toggle_pairs() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 2);

  // First emission: tracking is undefined (a fresh Terminal starts with the
  // sentinels initialize() would set), so only the on-codes go out — and
  // colours come first, attribute codes after (Funky's order).
  terminal.set_text_attributes(text_attribute::bold | text_attribute::italic);
  terminal.draw_text(0, 0, U"AB");
  const std::string first = terminal.update();
  check(contains(first, "\x1b[1m") && contains(first, "\x1b[3m"),
        "first emission sends on-codes for the set attributes");
  const auto colour_position = first.find("\x1b[38;2;");
  const auto bold_position = first.find("\x1b[1m");
  check(colour_position != std::string::npos &&
            bold_position != std::string::npos &&
            colour_position < bold_position,
        "colours are emitted before attribute codes (Funky order)");

  // Nothing changed: no output at all.
  check(terminal.update().empty(), "unchanged canvas emits nothing");

  // Addition: only the new attribute's on-code — never a blanket reset
  // (the colour-inversion lesson).
  terminal.set_text_attributes(text_attribute::bold | text_attribute::italic |
                               text_attribute::underline);
  terminal.draw_text(0, 0, U"AB");
  const std::string added = terminal.update();
  check(contains(added, "\x1b[4m") && !contains(added, "\x1b[0m"),
        "addition emits only the new attribute's on-code");

  // Removal: the off-codes of every cleared attribute (22/23/24).
  terminal.clear_text_attributes();
  terminal.draw_text(0, 0, U"AB");
  const std::string removed = terminal.update();
  check(contains(removed, "\x1b[22m") && contains(removed, "\x1b[23m") &&
            contains(removed, "\x1b[24m"),
        "removal emits the off-codes for cleared attributes");
}

// ---------------------------------------------------------------------------
// Reverse swaps fg/bg at emission time — cells keep semantic colours.
void test_reverse_swaps_colours() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 2);

  terminal.set_fg_color(fkcpp::term::RED);   // 0xFF0000
  terminal.set_bg_color(fkcpp::term::BLUE);  // 0x0000FF
  terminal.set_text_attributes(text_attribute::reverse);
  terminal.draw_text(0, 0, U"R");
  const std::string output = terminal.update();

  check(contains(output, "\x1b[38;2;0;0;255m"),
        "reverse emits the background colour as the draw colour");
  check(contains(output, "\x1b[48;2;255;0;0m"),
        "reverse emits the foreground colour as the clear colour");
  check(contains(output, "\x1b[7m"), "reverse emits its on-code");

  // Removing reverse restores the semantic order.
  terminal.clear_text_attributes();
  terminal.draw_text(0, 0, U"R");
  const std::string restored = terminal.update();
  check(contains(restored, "\x1b[27m"), "clearing reverse emits its off-code");
  check(contains(restored, "\x1b[38;2;255;0;0m") &&
            contains(restored, "\x1b[48;2;0;0;255m"),
        "the swap is undone: semantic colours are re-emitted");
}

}  // namespace

int main() {
  std::cout << "fkcpp::term text attribute tests\n";
  test_canvas_drawing_state();
  test_attribute_emission_toggle_pairs();
  test_reverse_swaps_colours();

  if (failures == 0) {
    std::cout << "\nall terminal attribute tests passed\n";
    return 0;
  }
  std::cout << "\n" << failures << " test(s) FAILED\n";
  return 1;
}
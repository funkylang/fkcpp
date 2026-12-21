//
//  Tests for fkcpp::wm — window core (concept doc fkcpp-wm C1a').
//  WindowManager owns Windows with stamped identity, cycles focus, and
//  paints focus-tinted title bars into the Terminal's Canvas; update()
//  returns the pure diff string. No io, no PTY needed — cell-level
//  assertions on the shared Canvas plus diff-contract checks.
//

#include <fkcpp/wm/window.hpp>
#include <fkcpp/wm/window_manager.hpp>

#include <fkcpp/terminal.hpp>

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

bool contains(const std::string &haystack, const std::string &needle) {
  return haystack.find(needle) != std::string::npos;
}

// ---------------------------------------------------------------------------
void test_skeleton_update_contract() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 5);
  fkcpp::wm::WindowManager windows(terminal);

  // No windows: the manager passes the Terminal's diff through unchanged.
  check(!windows.update().empty(), "first pass emits the full-canvas redraw");
  check(windows.update().empty(),
        "an unchanged canvas emits nothing after the baseline");

  terminal.draw_text(0, 0, "wmtext");
  const std::string redraw = windows.update();
  check(!redraw.empty() && contains(redraw, "wmtext"),
        "canvas content flows through windows.update()");
  check(windows.update().empty(),
        "the pass after content emits nothing (diff model)");
}

// ---------------------------------------------------------------------------
void test_window_identity_and_ownership() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 5);
  fkcpp::wm::WindowManager windows(terminal);

  check(windows.focused_window() == nullptr,
        "a manager without windows has no focused window");

  fkcpp::wm::Window &first = windows.create_window("First");
  fkcpp::wm::Window &second = windows.create_window("Second");

  check(windows.focused_window() == &second, "creating a window focuses it");
  check(first.window_identity() != second.window_identity(),
        "every window carries a unique stamped identity");

  // Identity survives across unrelated operations (nothing is copied).
  const std::uint64_t first_identity = first.window_identity();
  windows.focus_next_window();
  windows.focus_previous_window();
  check(first.window_identity() == first_identity,
        "identity is stable across focus cycling");

  // Closing the focused window moves focus to its successor.
  windows.close_window(second);
  check(windows.focused_window() == &first,
        "closing the focused window focuses the successor");

  // Closing the last window leaves no focus; focus calls stay inert.
  windows.close_window(first);
  check(windows.focused_window() == nullptr,
        "closing the last window clears focus");
  windows.focus_next_window();
  windows.focus_previous_window();
  check(windows.focused_window() == nullptr,
        "focus cycling with no windows is inert");

  // A foreign window (owned by ANOTHER manager) is rejected, not silently
  // accepted — the ownership guard does pointer identity against the list.
  fkcpp::wm::WindowManager other_manager(terminal);
  fkcpp::wm::Window &foreign_window = other_manager.create_window("Foreign");
  bool threw_on_close = false;
  try {
    windows.close_window(foreign_window);
  } catch (const std::invalid_argument &) {
    threw_on_close = true;
  }
  check(threw_on_close, "closing a foreign window throws");
  bool threw_on_focus = false;
  try {
    windows.focus_window(foreign_window);
  } catch (const std::invalid_argument &) {
    threw_on_focus = true;
  }
  check(threw_on_focus, "focusing a foreign window throws");
}

// ---------------------------------------------------------------------------
void test_focus_cycling() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 5);
  fkcpp::wm::WindowManager windows(terminal);

  fkcpp::wm::Window &first = windows.create_window("First");
  fkcpp::wm::Window &second = windows.create_window("Second");
  fkcpp::wm::Window &third = windows.create_window("Third");

  windows.focus_next_window();
  check(windows.focused_window() == &first,
        "focus_next from the last window wraps to the first");
  windows.focus_previous_window();
  check(windows.focused_window() == &third,
        "focus_previous from the first window wraps to the last");
  windows.focus_previous_window();
  check(windows.focused_window() == &second,
        "focus_previous steps back one window");

  windows.focus_window(third);
  check(windows.focused_window() == &third, "focus_window sets focus directly");
}

// ---------------------------------------------------------------------------
void test_full_screen_geometry() {
  fkcpp::term::Terminal terminal;
  terminal.resize(24, 8);
  fkcpp::wm::WindowManager windows(terminal);

  fkcpp::wm::Window &window = windows.create_window("Geo");
  check(window.x == 0 && window.y == 0 && window.width == 24 &&
            window.height == 8,
        "C1a' geometry: the window covers the whole canvas");
}

// ---------------------------------------------------------------------------
void test_title_bar_painting() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 5);
  fkcpp::wm::WindowManager windows(terminal);

  windows.create_window("Hello");
  windows.update();  // baseline: sentinel-forced full redraw

  // The title bar is row 0 (the window's top row): tinted background,
  // BLACK text, attributes cleared — Funky parity.
  const fkcpp::term::Cell &title_cell = terminal.get_cell(0, 0);
  check(title_cell.character == U'H', "the title draws left-aligned at x");
  check(title_cell.bg_color == 0x00C0C0u,
        "the focused title bar carries the focused tint");
  check(title_cell.fg_color == fkcpp::term::BLACK, "title-bar text is black");
  check(title_cell.text_attributes == 0,
        "title-bar attributes are cleared (NORMAL)");

  // An unchanged canvas emits nothing — the diff model holds with windows.
  check(windows.update().empty(), "repainting identical state emits nothing");
}

// ---------------------------------------------------------------------------
void test_focus_tint_switching() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 5);
  fkcpp::wm::WindowManager windows(terminal);

  fkcpp::wm::Window &first = windows.create_window("First");
  windows.create_window("Second");  // focused, painted over the first
  windows.update();

  check(terminal.get_cell(0, 0).bg_color == 0x00C0C0u,
        "the focused window's title bar is tinted focused");

  // Focus moves to the first window: it repaints UNDER the second (paint
  // order = creation order until C3), so the visible top bar becomes the
  // second window's — now UNFOCUSED tint.
  windows.focus_window(first);
  windows.update();
  check(terminal.get_cell(0, 0).bg_color == 0x70A0A0u,
        "an unfocused title bar carries the unfocused tint");
}

// ---------------------------------------------------------------------------
void test_minimized_shows_title_bar_only() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 5);
  fkcpp::wm::WindowManager windows(terminal);

  fkcpp::wm::Window &window = windows.create_window("Mini");
  terminal.draw_text(0, 2, "content");
  windows.update();  // baseline: title bar + app content on the canvas

  check(terminal.get_cell(0, 0).character == U'M',
        "the title bar is painted from a fresh window");
  check(terminal.get_cell(0, 2).character == U'c',
        "app content lives in the window's band");

  // Minimize (R3): the title line stays, the content band is skipped —
  // NOT cleared; the freed rows belong to siblings once the pane tree
  // lands in C3, and until then they simply keep their cells.
  window.size_state = fkcpp::wm::window_size_state::minimized;
  windows.update();

  check(terminal.get_cell(0, 0).character == U'M',
        "a minimized window keeps its title bar");
  check(terminal.get_cell(0, 0).bg_color == 0x00C0C0u,
        "the minimized title bar keeps the focus tint");
  check(terminal.get_cell(0, 2).character == U'c',
        "minimized paint skips the content band entirely");
  check(windows.update().empty(),
        "a second minimized pass emits nothing (diff model)");
}

// ---------------------------------------------------------------------------
void test_closed_window_stops_being_painted() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 5);
  fkcpp::wm::WindowManager windows(terminal);

  windows.create_window("Doomed");
  windows.update();
  check(terminal.get_cell(0, 0).character == U'D',
        "the window's title bar is on the canvas");

  // Close it and create a replacement: the new window paints over the
  // closed one's stale cells (full-screen geometry until C3), proving the
  // manager stopped owning and painting the closed window.
  windows.close_window(*windows.focused_window());
  windows.create_window("New");
  windows.update();
  check(terminal.get_cell(0, 0).character == U'N',
        "after close+create the new window owns the title row");
}

}  // namespace

int main() {
  std::cout << "fkcpp::wm window-core tests\n";
  test_skeleton_update_contract();
  test_window_identity_and_ownership();
  test_focus_cycling();
  test_full_screen_geometry();
  test_title_bar_painting();
  test_focus_tint_switching();
  test_minimized_shows_title_bar_only();
  test_closed_window_stops_being_painted();

  if (failures == 0) {
    std::cout << "\nall wm window-core tests passed\n";
    return 0;
  }
  std::cout << "\n" << failures << " test(s) FAILED\n";
  return 1;
}
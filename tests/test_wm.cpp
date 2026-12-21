//
//  Tests for fkcpp::wm — window core (concept doc fkcpp-wm C1a').
//  WindowManager owns Windows with stamped identity, cycles focus, and
//  paints focus-tinted title bars into the Terminal's Canvas; update()
//  returns the pure diff string. No io, no PTY needed — cell-level
//  assertions on the shared Canvas plus diff-contract checks.
//

#include <fkcpp/wm/window.hpp>
#include <fkcpp/wm/window_manager.hpp>

#include <fkcpp/keys.hpp>  // KeyEvent / MouseEvent / KC (C2 routing tests)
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

// ---------------------------------------------------------------------------
// C2 — scrolling, scroll-follow and event routing
// ---------------------------------------------------------------------------

// Feed one navigation key through the WM's routing; returns consumed-or-not.
bool press_key(fkcpp::wm::WindowManager &windows, int key_code) {
  fkcpp::term::KeyEvent key_event(static_cast<fkcpp::term::Key>(key_code));
  return windows.handle_event(key_event);
}

// ---------------------------------------------------------------------------
void test_navigation_routing() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);
  fkcpp::wm::WindowManager windows(terminal);

  // No windows: navigation is inert and passes through.
  fkcpp::term::KeyEvent cursor_down(fkcpp::term::KC::CURSOR_DOWN);
  check(!windows.handle_event(cursor_down),
        "with no windows navigation passes through");

  fkcpp::wm::Window &window = windows.create_window("Nav");
  window.content_width = 40;
  window.content_height = 40;

  // The ten navigation keys are consumed (Funky handle_window_event's set).
  const int nav_keys[] = {
      fkcpp::term::KC::CURSOR_LEFT, fkcpp::term::KC::CURSOR_RIGHT,
      fkcpp::term::KC::CURSOR_UP,   fkcpp::term::KC::CURSOR_DOWN,
      fkcpp::term::KC::PAGE_UP,     fkcpp::term::KC::PAGE_DOWN,
      fkcpp::term::KC::HOME,        fkcpp::term::KC::END,
      fkcpp::term::KC::CTRL_HOME,   fkcpp::term::KC::CTRL_END};
  bool all_consumed = true;
  for (int key_code : nav_keys) {
    all_consumed = all_consumed && press_key(windows, key_code);
  }
  check(all_consumed, "all ten navigation keys are consumed");

  // Everything else passes through to the app.
  fkcpp::term::KeyEvent letter(U'q');
  check(!windows.handle_event(letter), "ordinary keys pass through");
  fkcpp::term::KeyEvent escape(fkcpp::term::KC::ESCAPE);
  check(!windows.handle_event(escape), "ESCAPE passes through (app quits)");

  // Wheel parity: the term layer promotes wheel to CURSOR_UP/DOWN, so at
  // the WM those ARE the routing keys — one stream (B.2's design).
  window.first_visible_row = 5;
  press_key(windows, fkcpp::term::KC::CURSOR_DOWN);
  check(window.first_visible_row == 6,
        "a promoted wheel key scrolls the band like a cursor key");
}

// ---------------------------------------------------------------------------
void test_band_scrolling_without_cursor() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);  // band = 9 rows (title takes one)
  fkcpp::wm::WindowManager windows(terminal);

  fkcpp::wm::Window &window = windows.create_window("Scroll");
  check(window.first_visible_row == 1 && window.first_visible_column == 1,
        "scroll offsets start at Funky's 1-based top-left");
  check(!window.cursor_row.has_value(),
        "a fresh window has no cursor (Funky undefined)");

  window.content_height = 40;
  window.content_width = 60;

  // Band scrolls down while a full band fits inside the content.
  press_key(windows, fkcpp::term::KC::CURSOR_DOWN);
  check(window.first_visible_row == 2, "CURSOR_DOWN scrolls one row");
  // Bound: first+band <= content_height stops at row 32 (32+9-1 = 40).
  window.first_visible_row = 32;
  press_key(windows, fkcpp::term::KC::CURSOR_DOWN);
  check(window.first_visible_row == 32, "band scroll stops at content end");

  // Top bound: row 1 never scrolls up.
  window.first_visible_row = 1;
  press_key(windows, fkcpp::term::KC::CURSOR_UP);
  check(window.first_visible_row == 1, "band scroll floors at row 1");

  // Page jump: one band height, capped so the last band stays full.
  window.first_visible_row = 1;
  press_key(windows, fkcpp::term::KC::PAGE_DOWN);
  check(window.first_visible_row == 10, "PAGE_DOWN jumps one band (9 rows)");
  window.first_visible_row = 32;
  press_key(windows, fkcpp::term::KC::PAGE_DOWN);
  check(window.first_visible_row == 32,
        "PAGE_DOWN caps at the last full-band position");
  window.first_visible_row = 3;
  press_key(windows, fkcpp::term::KC::PAGE_UP);
  check(window.first_visible_row == 1, "PAGE_UP floors at row 1");

  // HOME/END go to the horizontal edges (no cursor: band scrolls).
  window.first_visible_column = 20;
  press_key(windows, fkcpp::term::KC::HOME);
  check(window.first_visible_column == 1, "HOME resets the column offset");
  window.content_width = 60;  // 60 - 20 + 1 = 41: last full-band column
  press_key(windows, fkcpp::term::KC::END);
  check(window.first_visible_column == 41, "END scrolls to the line end");

  // CTRL_HOME/CTRL_END: rows to the extremes.
  window.first_visible_row = 20;
  press_key(windows, fkcpp::term::KC::CTRL_HOME);
  check(window.first_visible_row == 1, "CTRL_HOME resets the row offset");
  press_key(windows, fkcpp::term::KC::CTRL_END);
  check(window.first_visible_row == 32,
        "CTRL_END scrolls to the last full band (40-9+1)");
}

// ---------------------------------------------------------------------------
void test_cursor_movement_branch() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);
  fkcpp::wm::WindowManager windows(terminal);

  fkcpp::wm::Window &window = windows.create_window("Cursor");
  window.content_width = 40;
  window.content_height = 40;
  window.cursor_column = 5;
  window.cursor_row = 5;

  // With a cursor, navigation moves the CURSOR — the band stays put.
  press_key(windows, fkcpp::term::KC::CURSOR_DOWN);
  check(window.cursor_row == 6 && window.first_visible_row == 1,
        "CURSOR_DOWN moves the cursor, not the band");
  press_key(windows, fkcpp::term::KC::CURSOR_RIGHT);
  check(window.cursor_column == 6, "CURSOR_RIGHT moves the cursor");
  press_key(windows, fkcpp::term::KC::CURSOR_LEFT);
  check(window.cursor_column == 5, "CURSOR_LEFT moves back");

  // Bounds: top/left floor at 1, bottom bound is the content height.
  window.cursor_row = 1;
  press_key(windows, fkcpp::term::KC::CURSOR_UP);
  check(window.cursor_row == 1, "cursor floors at row 1");
  window.cursor_row = 40;
  press_key(windows, fkcpp::term::KC::CURSOR_DOWN);
  check(window.cursor_row == 40, "cursor stops at the content height");
  window.cursor_column = 1;
  press_key(windows, fkcpp::term::KC::CURSOR_LEFT);
  check(window.cursor_column == 1, "cursor floors at column 1");

  // Funky's typing-room quirk: the cursor may run +10 past the wider of
  // content and band width (window_manager.fky move_right).
  window.cursor_column = 49;  // max(40, 20) + 10 = 50 is the bound
  press_key(windows, fkcpp::term::KC::CURSOR_RIGHT);
  check(window.cursor_column == 50, "cursor reaches the +10 typing room");
  press_key(windows, fkcpp::term::KC::CURSOR_RIGHT);
  check(window.cursor_column == 50, "typing-room bound holds");

  // Page jumps and edges on the cursor branch.
  window.cursor_row = 20;
  press_key(windows, fkcpp::term::KC::PAGE_DOWN);
  check(window.cursor_row == 29, "PAGE_DOWN jumps a band (capped at 40)");
  window.cursor_row = 5;
  press_key(windows, fkcpp::term::KC::PAGE_UP);
  check(window.cursor_row == 1, "PAGE_UP floors the cursor at row 1");
  press_key(windows, fkcpp::term::KC::HOME);
  check(window.cursor_column == 1 && window.first_visible_column == 1,
        "HOME takes the cursor and the band to column 1");
  press_key(windows, fkcpp::term::KC::END);
  check(
      window.cursor_column == 40,
      "END takes the cursor to the content-width stand-in (no line data yet)");
  press_key(windows, fkcpp::term::KC::CTRL_HOME);
  check(window.cursor_row == 1 && window.first_visible_row == 1,
        "CTRL_HOME resets row for cursor and band");
  press_key(windows, fkcpp::term::KC::CTRL_END);
  check(window.cursor_row == 40, "CTRL_END takes the cursor to the bottom");
}

// ---------------------------------------------------------------------------
void test_scroll_follow_check_contents() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);  // band height 9 → margin = 9 >> 2 = 2
  fkcpp::wm::WindowManager windows(terminal);

  fkcpp::wm::Window &window = windows.create_window("Follow");
  window.content_height = 100;
  window.content_width = 100;
  window.cursor_row = 5;
  window.cursor_column = 5;
  windows.update();  // baseline (clean pass: no scroll-follow runs)

  // The dirty flag gates the follow (Funky's prepare_update): direct field
  // writes do NOT re-arm it — only WM mutations do. A cursor parked far
  // outside the margins stays parked on clean passes.
  window.cursor_row = 50;
  windows.update();
  check(window.first_visible_row == 1,
        "clean passes never run scroll-follow (direct writes stay inert)");

  // Arming via a WM mutation runs the follow on the next update. Cursor 50
  // with the band at row 1: bottom_y = 1+9-1-2 = 7, 50 > 7 → last_visible =
  // min(50+2, 100) = 52 → first = max(52-9+1, 1) = 44. The cursor lands
  // exactly `margin` above the band bottom — stable on the next pass.
  press_key(windows, fkcpp::term::KC::CURSOR_LEFT);  // any move arms the flag
  windows.update();
  check(window.first_visible_row == 44,
        "a deep cursor scrolls until the margin opens below it");
  windows.update();
  check(window.first_visible_row == 44 && window.cursor_row == 50,
        "the follow is stable and never moves the cursor itself");

  // One more armed pass scrolls again: cursor 46, band at 44 → bottom_y =
  // 44+9-1-2 = 50; 46 < top_y = 44+2 = 46? No — inside. Move the cursor up
  // past the TOP margin instead: cursor_row 20, band 44 → top_y = 46,
  // 20 < 46 → first = max(20-2, 1) = 18.
  window.cursor_row = 20;
  press_key(windows, fkcpp::term::KC::CURSOR_LEFT);
  windows.update();
  check(window.first_visible_row == 18,
        "a cursor above the top margin scrolls the band up after it");

  // Floor: a cursor far above row 1 floors the band at 1.
  window.cursor_row = 1;
  window.first_visible_row = 30;
  press_key(windows, fkcpp::term::KC::CURSOR_LEFT);
  windows.update();
  check(window.first_visible_row == 1,
        "the upward follow floors at content row 1");

  // Horizontal mirror: margin = 20 >> 2 = 5 columns. Cursor 30 with the
  // band at column 1 → right_x = 1+20-1-5 = 15; 30 > 15 → last_visible =
  // min(35, max(content_width, width)=100) = 35 → first = max(35-20+1,1)
  // = 16.
  window.cursor_row = 5;
  window.first_visible_row = 1;
  window.cursor_column = 30;
  window.first_visible_column = 1;
  press_key(windows, fkcpp::term::KC::CURSOR_UP);
  windows.update();
  check(window.first_visible_column == 16,
        "cursor past the right margin scrolls columns after it");
  windows.update();
  check(window.first_visible_column == 16,
        "the horizontal follow is stable once inside");

  // Left mirror: cursor 2, band at 16 → left_x = 16+5 = 21; 2 < 21 →
  // first = max(2-5, 1) = 1.
  window.cursor_column = 2;
  press_key(windows, fkcpp::term::KC::CURSOR_RIGHT);
  windows.update();
  check(window.first_visible_column == 1,
        "a cursor left of the band scrolls back to column 1");
}

// ---------------------------------------------------------------------------
void test_click_to_focus() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);
  fkcpp::wm::WindowManager windows(terminal);

  fkcpp::wm::Window &first = windows.create_window("First");
  fkcpp::wm::Window &second = windows.create_window("Second");

  // Distinct rectangles so the hit-test is observable (C1a' gives both
  // full-screen geometry; C3's pane tree will assign it properly).
  first.x = 0;
  first.y = 0;
  first.width = 10;
  first.height = 5;
  second.x = 10;
  second.y = 0;
  second.width = 10;
  second.height = 5;

  // Wire coordinates are 1-based; the hit-test converts to canvas space.
  fkcpp::term::MouseEvent click;
  click.x = 12;  // column 11 → inside `second` (x=10..19)
  click.y = 3;   // row 2 → inside both windows' rows
  windows.focus_window(first);
  check(windows.handle_event(click), "a press inside a window is consumed");
  check(windows.focused_window() == &second, "the clicked window takes focus");

  // A release carries no focus change (press semantics — Funky parity).
  click.x = 5;
  click.released = true;
  windows.focus_window(second);
  check(!windows.handle_event(click), "a release passes through");
  check(windows.focused_window() == &second, "a release does not change focus");

  // A press outside every window passes through.
  click.released = false;
  click.x = 15;  // column 14 → beyond both rectangles (0..19 x, rows 0..4)
  click.y = 8;   // row 7 → below both
  check(!windows.handle_event(click), "a click outside all windows passes");
  check(windows.focused_window() == &second, "focus is unchanged");

  // Mouse reporting off (the C1a' default) means no mouse events ever
  // arrive — routing simply never fires; nothing to assert beyond the
  // type dispatch above. Non-WM event types pass through untouched.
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
  test_navigation_routing();
  test_band_scrolling_without_cursor();
  test_cursor_movement_branch();
  test_scroll_follow_check_contents();
  test_click_to_focus();

  if (failures == 0) {
    std::cout << "\nall wm window-core tests passed\n";
    return 0;
  }
  std::cout << "\n" << failures << " test(s) FAILED\n";
  return 1;
}
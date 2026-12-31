//
//  Tests for fkcpp::wm — window core.
//  WindowManager owns Windows with stamped identity, cycles focus, and
//  paints focus-tinted title bars into the Terminal's Canvas; update()
//  returns the pure diff string. No io, no PTY needed — cell-level
//  assertions on the shared Canvas plus diff-contract checks.
//

#include <fkcpp/wm/window.hpp>
#include <fkcpp/wm/window_manager.hpp>

#include <fkcpp/keys.hpp>  // KeyEvent / MouseEvent / KC (routing tests)
#include <fkcpp/terminal.hpp>
#include <fkcpp/wm/band_layout.hpp>  // band-layout distribution ground truth
#include <fkcpp/wm/pane.hpp>         // flat pane model (2026-12-31 ruling)
#include <fkcpp/wm/pane_layout.hpp>  // column allocation pins
#include <fkcpp/wm/pane_tree.hpp>    // pane-tree structure tests
#include <fkcpp/wm/slider.hpp>       // shared slider primitives (knob math)

#include <algorithm>  // std::min / std::max (distribution invariant sweep)
#include <cstdint>
#include <iostream>
#include <stdexcept>  // std::invalid_argument (ownership-guard checks)
#include <string>
#include <variant>  // std::get (radio group readback in the dialog tests)
#include <vector>

namespace {

// Shorthand for the test bodies: the menu tests construct so many keys and
// cells that fully-qualified fkcpp::term::... would blow the 80-column
// limit on every line. Existing tests keep their qualified style.
namespace term = fkcpp::term;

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
  fkcpp::wm::WindowManager wm(terminal);

  // No windows: the manager passes the Terminal's diff through unchanged.
  check(!wm.update().empty(), "first pass emits the full-canvas redraw");
  check(wm.update().empty(),
        "an unchanged canvas emits nothing after the baseline");

  terminal.draw_text(0, 0, "wmtext");
  const std::string redraw = wm.update();
  check(!redraw.empty() && contains(redraw, "wmtext"),
        "canvas content flows through wm.update()");
  check(wm.update().empty(),
        "the pass after content emits nothing (diff model)");
}

// ---------------------------------------------------------------------------
void test_window_identity_and_ownership() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 5);
  fkcpp::wm::WindowManager wm(terminal);

  check(wm.focused_window() == nullptr,
        "a manager without windows has no focused window");

  fkcpp::wm::Window &first = wm.create_window("First");
  fkcpp::wm::Window &second = wm.create_window("Second");

  check(wm.focused_window() == &second, "creating a window focuses it");
  check(first.window_identity() != second.window_identity(),
        "every window carries a unique stamped identity");

  // Identity survives across unrelated operations (nothing is copied).
  const std::uint64_t first_identity = first.window_identity();
  wm.focus_next_window();
  wm.focus_previous_window();
  check(first.window_identity() == first_identity,
        "identity is stable across focus cycling");

  // Closing the focused window moves focus to its successor.
  wm.close_window(second);
  check(wm.focused_window() == &first,
        "closing the focused window focuses the successor");

  // Closing the last window leaves no focus; focus calls stay inert.
  wm.close_window(first);
  check(wm.focused_window() == nullptr, "closing the last window clears focus");
  wm.focus_next_window();
  wm.focus_previous_window();
  check(wm.focused_window() == nullptr,
        "focus cycling with no windows is inert");

  // A foreign window (owned by ANOTHER manager) is rejected, not silently
  // accepted — the ownership guard does pointer identity against the list.
  fkcpp::wm::WindowManager other_manager(terminal);
  fkcpp::wm::Window &foreign_window = other_manager.create_window("Foreign");
  bool threw_on_close = false;
  try {
    wm.close_window(foreign_window);
  } catch (const std::invalid_argument &) {
    threw_on_close = true;
  }
  check(threw_on_close, "closing a foreign window throws");
  bool threw_on_focus = false;
  try {
    wm.focus_window(foreign_window);
  } catch (const std::invalid_argument &) {
    threw_on_focus = true;
  }
  check(threw_on_focus, "focusing a foreign window throws");
}

// ---------------------------------------------------------------------------
void test_focus_cycling() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 5);
  fkcpp::wm::WindowManager wm(terminal);

  fkcpp::wm::Window &first = wm.create_window("First");
  fkcpp::wm::Window &second = wm.create_window("Second");
  fkcpp::wm::Window &third = wm.create_window("Third");

  wm.focus_next_window();
  check(wm.focused_window() == &first,
        "focus_next from the last window wraps to the first");
  wm.focus_previous_window();
  check(wm.focused_window() == &third,
        "focus_previous from the first window wraps to the last");
  wm.focus_previous_window();
  check(wm.focused_window() == &second, "focus_previous steps back one window");

  wm.focus_window(third);
  check(wm.focused_window() == &third, "focus_window sets focus directly");
}

// ---------------------------------------------------------------------------
void test_band_geometry() {
  fkcpp::term::Terminal terminal;
  terminal.resize(24, 8);
  fkcpp::wm::WindowManager wm(terminal);

  // A single window fills the root leaf — the degenerate tree IS Funky's
  // flat stack, so the geometry matches exactly.
  fkcpp::wm::Window &window = wm.create_window("Geo");
  check(window.x == 0 && window.y == 0 && window.width == 24 &&
            window.height == 8,
        "one window covers the whole canvas (the degenerate tree)");
  check(window.content_height == 0 && window.content_width == 0,
        "layout assigns geometry only — extents are the owner's data"
        " (unset stays unset)");

  // Two windows stack as bands: titles take two of ten rows, the rest
  // distributes evenly — no more full-screen overlap.
  fkcpp::term::Terminal stacked_terminal;
  stacked_terminal.resize(20, 10);
  fkcpp::wm::WindowManager stacked(stacked_terminal);
  fkcpp::wm::Window &first = stacked.create_window("First");
  fkcpp::wm::Window &second = stacked.create_window("Second");
  check(
      first.y == 0 && first.height == 5 && second.y == 5 && second.height == 5,
      "two windows stack as even bands over the canvas");
  check(first.content_height == 0 && second.content_height == 0,
        "band shares live in height; extents stay the owner's data");

  // A third window re-shares the SAME rows: geometry updates eagerly on
  // the structural change (no update() call in between). Seven content
  // rows over three bands spread as 2,3,2 (bresenham — the remainder
  // lands mid-stack), so heights are 3,4,3 with title rows included.
  stacked.create_window("Third");
  check(
      first.y == 0 && first.height == 3 && second.y == 3 && second.height == 4,
      "a new window re-shares the stack eagerly (remainders mid-stack)");
  check(first.content_height == 0 && second.content_height == 0,
        "re-sharing re-stacks heights without touching extents");

  // The extent contract (the viewer regression that exposed it): layout
  // assigns geometry only — an owner-set document extent SURVIVES the
  // structural relayout a new window triggers. Before the fix, every
  // relayout overwrote it with the band size and document scrolling died.
  first.content_height = 99;
  stacked.create_window("Fourth");
  check(first.content_height == 99,
        "an app-set extent survives the relayout (layout never assigns)");
}

// ---------------------------------------------------------------------------
void test_title_bar_painting() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 5);
  fkcpp::wm::WindowManager wm(terminal);

  wm.create_window("Hello");
  wm.update();  // baseline: sentinel-forced full redraw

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
  check(wm.update().empty(), "repainting identical state emits nothing");
}

// ---------------------------------------------------------------------------
void test_focus_tint_switching() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 5);
  fkcpp::wm::WindowManager wm(terminal);

  // Two stacked bands: three content rows over two titles leave
  // shares 1+2, so "First" owns rows 0-1 and "Second" (created last,
  // focused) rows 2-4 — the geometry is disjoint, nothing paints over.
  fkcpp::wm::Window &first = wm.create_window("First");
  wm.create_window("Second");
  wm.update();

  check(terminal.get_cell(0, 0).character == U'F' &&
            terminal.get_cell(0, 0).bg_color == 0x70A0A0u,
        "the unfocused band keeps its own title row (unfocused tint)");
  check(terminal.get_cell(0, 2).character == U'S' &&
            terminal.get_cell(0, 2).bg_color == 0x00C0C0u,
        "the focused band's title bar carries the focused tint");

  // Focus moves to the first window: both tints flip in their own rows —
  // with disjoint geometry each title stays visible beside the other's.
  wm.focus_window(first);
  wm.update();
  check(terminal.get_cell(0, 0).bg_color == 0x00C0C0u &&
            terminal.get_cell(0, 2).bg_color == 0x70A0A0u,
        "focus repaints both title bars in place (no paint-over)");
}

// ---------------------------------------------------------------------------
void test_minimized_shows_title_bar_only() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 5);
  fkcpp::wm::WindowManager wm(terminal);

  fkcpp::wm::Window &window = wm.create_window("Mini");
  // The window owns its content: the canvas IS the band (the Step 2
  // contract — the app draws into the canvas, the WM clears and blits).
  window.set_content_size(18, 3);
  window.canvas.draw_text(0, 0, "content");
  wm.update();  // baseline: title bar + the blitted canvas

  check(terminal.get_cell(0, 0).character == U'M',
        "the title bar is painted from a fresh window");
  check(terminal.get_cell(0, 1).character == U'c',
        "the canvas content blits into the band");

  // Minimize while FOCUSED: Funky's branch-1 exclusion spares the band
  // from the collapse, and $show_contents' gate (is_minimized && !=
  // focused) keeps painting it — the window keeps its content visible.
  window.size_state = fkcpp::wm::window_size_state::MINIMIZED;
  wm.update();

  check(terminal.get_cell(0, 0).character == U'M',
        "a minimized window keeps its title bar");
  check(terminal.get_cell(0, 0).bg_color == 0x00C0C0u,
        "the minimized title bar keeps the focus tint");
  check(terminal.get_cell(0, 1).character == U'c',
        "a minimized FOCUSED window keeps painting (Funky's exclusion)");
  check(wm.update().empty(),
        "a second minimized pass emits nothing (diff model)");

  // The non-focused side of the gate: restore normal, give focus to a
  // sibling, then shrink through the WM op — the band collapses to its
  // title line and paint skips it entirely. The collapsed band's cells
  // are left as they are (clearing them would erase content the moment
  // a window shrinks); the freed rows flow to the sibling, whose own
  // clear+blit paints over them.
  window.size_state = fkcpp::wm::window_size_state::NORMAL;
  fkcpp::wm::Window &other = wm.create_window("Other");  // takes focus
  wm.shrink(window);
  check(window.height == 1 && other.y == 1,
        "the collapse: title line only, the sibling absorbs the rows");
  wm.update();
  check(terminal.get_cell(0, 0).character == U'M',
        "the collapsed window keeps its title line");
  check(terminal.get_cell(0, 1).character == U'O',
        "the freed rows carry the sibling's title (painted over)");

  // The collapse itself is the layout accounting, verified directly in
  // test_layout_leaf_bands (title-line collapse + sibling absorption).
}

// ---------------------------------------------------------------------------
void test_shrink_enlarge() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);
  fkcpp::wm::WindowManager wm(terminal);

  fkcpp::wm::Window &first = wm.create_window("First");
  fkcpp::wm::Window &second = wm.create_window("Second");  // focused
  check(first.height == 5 && second.y == 5 && second.height == 5,
        "the baseline stack: two even bands");

  // shrink minimizes an UNFOCUSED window: the band collapses to its
  // title line and the freed rows flow to its sibling — eagerly, without
  // an update() call.
  wm.shrink(first);
  check(first.size_state == fkcpp::wm::window_size_state::MINIMIZED &&
            first.height == 1 && first.content_height == 0,
        "shrink collapses the unfocused band to its title line");
  check(second.height == 9 && second.y == 1 && second.content_height == 0,
        "the freed rows flow to the sibling below the collapsed title"
        " (extents stay the owner's data)");

  // Shrink again is a no-op (Funky's already-minimized branch).
  wm.shrink(first);
  check(first.height == 1 && second.height == 9,
        "shrinking a minimized window is inert");

  // enlarge on a MINIMIZED window restores normal sharing (Funky's
  // un-minimize branch): the stack re-splits evenly.
  wm.enlarge(first);
  check(first.size_state == fkcpp::wm::window_size_state::NORMAL &&
            first.height == 5 && second.height == 5 && second.y == 5,
        "enlarging a minimized window restores the even split");

  // Funky's branch-1 exclusion at WM level: shrinking the FOCUSED window
  // sets the state but spares its band from the collapse — the geometry
  // does not change (window_manager.fky's focused/parent exclusion, kept
  // verbatim by layout_leaf_bands).
  wm.shrink(second);
  check(second.size_state == fkcpp::wm::window_size_state::MINIMIZED &&
            second.height == 5 && first.height == 5,
        "a minimized FOCUSED window is spared the collapse (Funky quirk)");
  wm.enlarge(second);  // back to normal for the maximize phase

  // enlarge on a normal window MAXIMIZES it: all content rows of the pane
  // go to it, every other band collapses to its title line (Funky's
  // compute_maximized_layout accounting — 1 + available - window_count).
  wm.enlarge(first);
  check(first.size_state == fkcpp::wm::window_size_state::MAXIMIZED &&
            first.height == 9 && first.content_height == 0,
        "the maximized band takes every content row of the pane");
  check(second.height == 1 && second.y == 9,
        "the other band collapses below it (stack order kept)");

  // One maximized window per pane: enlarging the SECOND de-maximizes the
  // first (Funky's single-maximized semantics, scoped to the leaf). The
  // maximizer keeps its stack position — first's title row sits above it.
  wm.enlarge(second);
  check(first.size_state == fkcpp::wm::window_size_state::NORMAL &&
            first.height == 1,
        "enlarging another window de-maximizes this pane's maximized one");
  check(second.height == 9 && second.y == 1 && second.content_height == 0,
        "the new maximizer takes the remainder below its predecessors' "
        "titles (extents stay the owner's data)");

  // Foreign windows throw (ownership-guard precedent).
  fkcpp::wm::WindowManager other_manager(terminal);
  fkcpp::wm::Window &foreign = other_manager.create_window("Foreign");
  bool threw_on_shrink = false;
  try {
    wm.shrink(foreign);
  } catch (const std::invalid_argument &) {
    threw_on_shrink = true;
  }
  check(threw_on_shrink, "shrinking a foreign window throws");
  bool threw_on_enlarge = false;
  try {
    wm.enlarge(foreign);
  } catch (const std::invalid_argument &) {
    threw_on_enlarge = true;
  }
  check(threw_on_enlarge, "enlarging a foreign window throws");
}

// ---------------------------------------------------------------------------
void test_closed_window_stops_being_painted() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 5);
  fkcpp::wm::WindowManager wm(terminal);

  wm.create_window("Doomed");
  wm.update();
  check(terminal.get_cell(0, 0).character == U'D',
        "the window's title bar is on the canvas");

  // Close it and create a replacement: the closed window is scrubbed from
  // the root leaf's band stack and the new one re-lays-out over the
  // freed rows — with a single band left, it fills the whole canvas again.
  wm.close_window(*wm.focused_window());
  fkcpp::wm::Window &replacement = wm.create_window("New");
  check(replacement.height == terminal.height && replacement.y == 0,
        "the replacement band fills the leaf after the close re-stack");
  wm.update();
  check(terminal.get_cell(0, 0).character == U'N',
        "after close+create the new window owns the title row");
}

// ---------------------------------------------------------------------------
// Scrolling, scroll-follow and event routing
// ---------------------------------------------------------------------------

// Feed one navigation key through the WM's routing; returns consumed-or-not.
bool press_key(fkcpp::wm::WindowManager &wm, int key_code) {
  fkcpp::term::KeyEvent key_event(static_cast<fkcpp::term::Key>(key_code));
  return wm.handle_event(key_event);
}

// ---------------------------------------------------------------------------
void test_navigation_routing() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);
  fkcpp::wm::WindowManager wm(terminal);

  // No windows: navigation is inert and passes through.
  fkcpp::term::KeyEvent cursor_down(fkcpp::term::KC::CURSOR_DOWN);
  check(!wm.handle_event(cursor_down),
        "with no windows navigation passes through");

  fkcpp::wm::Window &window = wm.create_window("Nav");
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
    all_consumed = all_consumed && press_key(wm, key_code);
  }
  check(all_consumed, "all ten navigation keys are consumed");

  // Everything else passes through to the app.
  fkcpp::term::KeyEvent letter(U'q');
  check(!wm.handle_event(letter), "ordinary keys pass through");
  fkcpp::term::KeyEvent escape(fkcpp::term::KC::ESCAPE);
  check(!wm.handle_event(escape), "ESCAPE passes through (app quits)");

  // Wheel parity: the term layer promotes wheel to CURSOR_UP/DOWN, so at
  // the WM those ARE the routing keys — one stream (B.2's design).
  window.first_visible_row = 5;
  press_key(wm, fkcpp::term::KC::CURSOR_DOWN);
  check(window.first_visible_row == 6,
        "a promoted wheel key scrolls the band like a cursor key");
}

// ---------------------------------------------------------------------------
void test_band_scrolling_without_cursor() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);  // band = 9 rows (title takes one)
  fkcpp::wm::WindowManager wm(terminal);

  fkcpp::wm::Window &window = wm.create_window("Scroll");
  check(window.first_visible_row == 1 && window.first_visible_column == 1,
        "scroll offsets start at Funky's 1-based top-left");
  check(!window.cursor_row.has_value(),
        "a fresh window has no cursor (Funky undefined)");

  window.content_height = 40;
  window.content_width = 60;

  // Band scrolls down while a full band fits inside the content.
  press_key(wm, fkcpp::term::KC::CURSOR_DOWN);
  check(window.first_visible_row == 2, "CURSOR_DOWN scrolls one row");
  // Bound: first+band <= content_height stops at row 32 (32+9-1 = 40).
  window.first_visible_row = 32;
  press_key(wm, fkcpp::term::KC::CURSOR_DOWN);
  check(window.first_visible_row == 32, "band scroll stops at content end");

  // Top bound: row 1 never scrolls up.
  window.first_visible_row = 1;
  press_key(wm, fkcpp::term::KC::CURSOR_UP);
  check(window.first_visible_row == 1, "band scroll floors at row 1");

  // Page jump: one band height, capped so the last band stays full.
  window.first_visible_row = 1;
  press_key(wm, fkcpp::term::KC::PAGE_DOWN);
  check(window.first_visible_row == 10, "PAGE_DOWN jumps one band (9 rows)");
  window.first_visible_row = 32;
  press_key(wm, fkcpp::term::KC::PAGE_DOWN);
  check(window.first_visible_row == 32,
        "PAGE_DOWN caps at the last full-band position");
  window.first_visible_row = 3;
  press_key(wm, fkcpp::term::KC::PAGE_UP);
  check(window.first_visible_row == 1, "PAGE_UP floors at row 1");

  // HOME/END go to the horizontal edges (no cursor: band scrolls).
  window.first_visible_column = 20;
  press_key(wm, fkcpp::term::KC::HOME);
  check(window.first_visible_column == 1, "HOME resets the column offset");
  window.content_width = 60;  // 60 - 20 + 1 = 41: last full-band column
  press_key(wm, fkcpp::term::KC::END);
  check(window.first_visible_column == 41, "END scrolls to the line end");

  // CTRL_HOME/CTRL_END: rows to the extremes.
  window.first_visible_row = 20;
  press_key(wm, fkcpp::term::KC::CTRL_HOME);
  check(window.first_visible_row == 1, "CTRL_HOME resets the row offset");
  press_key(wm, fkcpp::term::KC::CTRL_END);
  check(window.first_visible_row == 32,
        "CTRL_END scrolls to the last full band (40-9+1)");
}

// ---------------------------------------------------------------------------
void test_cursor_movement_branch() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);
  fkcpp::wm::WindowManager wm(terminal);

  fkcpp::wm::Window &window = wm.create_window("Cursor");
  window.content_width = 40;
  window.content_height = 40;
  window.cursor_column = 5;
  window.cursor_row = 5;

  // With a cursor, navigation moves the CURSOR — the band stays put.
  press_key(wm, fkcpp::term::KC::CURSOR_DOWN);
  check(window.cursor_row == 6 && window.first_visible_row == 1,
        "CURSOR_DOWN moves the cursor, not the band");
  press_key(wm, fkcpp::term::KC::CURSOR_RIGHT);
  check(window.cursor_column == 6, "CURSOR_RIGHT moves the cursor");
  press_key(wm, fkcpp::term::KC::CURSOR_LEFT);
  check(window.cursor_column == 5, "CURSOR_LEFT moves back");

  // Bounds: top/left floor at 1, bottom bound is the content height.
  window.cursor_row = 1;
  press_key(wm, fkcpp::term::KC::CURSOR_UP);
  check(window.cursor_row == 1, "cursor floors at row 1");
  window.cursor_row = 40;
  press_key(wm, fkcpp::term::KC::CURSOR_DOWN);
  check(window.cursor_row == 40, "cursor stops at the content height");
  window.cursor_column = 1;
  press_key(wm, fkcpp::term::KC::CURSOR_LEFT);
  check(window.cursor_column == 1, "cursor floors at column 1");

  // Funky's typing-room quirk: the cursor may run +10 past the wider of
  // content and band width (window_manager.fky move_right).
  window.cursor_column = 49;  // max(40, 20) + 10 = 50 is the bound
  press_key(wm, fkcpp::term::KC::CURSOR_RIGHT);
  check(window.cursor_column == 50, "cursor reaches the +10 typing room");
  press_key(wm, fkcpp::term::KC::CURSOR_RIGHT);
  check(window.cursor_column == 50, "typing-room bound holds");

  // Page jumps and edges on the cursor branch.
  window.cursor_row = 20;
  press_key(wm, fkcpp::term::KC::PAGE_DOWN);
  check(window.cursor_row == 29, "PAGE_DOWN jumps a band (capped at 40)");
  window.cursor_row = 5;
  press_key(wm, fkcpp::term::KC::PAGE_UP);
  check(window.cursor_row == 1, "PAGE_UP floors the cursor at row 1");
  press_key(wm, fkcpp::term::KC::HOME);
  check(window.cursor_column == 1 && window.first_visible_column == 1,
        "HOME takes the cursor and the band to column 1");
  press_key(wm, fkcpp::term::KC::END);
  check(
      window.cursor_column == 40,
      "END takes the cursor to the content-width stand-in (no line data yet)");
  press_key(wm, fkcpp::term::KC::CTRL_HOME);
  check(window.cursor_row == 1 && window.first_visible_row == 1,
        "CTRL_HOME resets row for cursor and band");
  press_key(wm, fkcpp::term::KC::CTRL_END);
  check(window.cursor_row == 40, "CTRL_END takes the cursor to the bottom");
}

// ---------------------------------------------------------------------------
void test_scroll_follow_check_contents() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);  // band height 9 → margin = 9 >> 2 = 2
  fkcpp::wm::WindowManager wm(terminal);

  fkcpp::wm::Window &window = wm.create_window("Follow");
  window.content_height = 100;
  window.content_width = 100;
  window.cursor_row = 5;
  window.cursor_column = 5;
  wm.update();  // baseline (clean pass: no scroll-follow runs)
  // The 100x100 extent overflows the 20x10 window in BOTH directions, so
  // the scrollbar computation arms both bars: the viewport check_contents
  // and the move bounds read is 18 columns x 8 rows (Funky's
  // content_width_of/content_height_of — the reserved viewport). The
  // vertical margin stays 8 >> 2 = 2; the horizontal one becomes 18 >> 2 = 4.

  // The dirty flag gates the follow (Funky's prepare_update): direct field
  // writes do NOT re-arm it — only WM mutations do. A cursor parked far
  // outside the margins stays parked on clean passes.
  window.cursor_row = 50;
  wm.update();
  check(window.first_visible_row == 1,
        "clean passes never run scroll-follow (direct writes stay inert)");

  // Arming via a WM mutation runs the follow on the next update. Cursor 50
  // with the band at row 1: bottom_y = 1+8-1-2 = 6, 50 > 6 → last_visible =
  // min(50+2, 100) = 52 → first = max(52-8+1, 1) = 45. The cursor lands
  // exactly `margin` above the band bottom — stable on the next pass.
  press_key(wm, fkcpp::term::KC::CURSOR_LEFT);  // any move arms the flag
  wm.update();
  check(window.first_visible_row == 45,
        "a deep cursor scrolls until the margin opens below it");
  wm.update();
  check(window.first_visible_row == 45 && window.cursor_row == 50,
        "the follow is stable and never moves the cursor itself");

  // One more armed pass scrolls again: cursor 46, band at 45 → bottom_y =
  // 45+8-1-2 = 50; 46 < top_y = 45+2 = 47? No — inside. Move the cursor up
  // past the TOP margin instead: cursor_row 20, band 45 → top_y = 47,
  // 20 < 47 → first = max(20-2, 1) = 18.
  window.cursor_row = 20;
  press_key(wm, fkcpp::term::KC::CURSOR_LEFT);
  wm.update();
  check(window.first_visible_row == 18,
        "a cursor above the top margin scrolls the band up after it");

  // Floor: a cursor far above row 1 floors the band at 1.
  window.cursor_row = 1;
  window.first_visible_row = 30;
  press_key(wm, fkcpp::term::KC::CURSOR_LEFT);
  wm.update();
  check(window.first_visible_row == 1,
        "the upward follow floors at content row 1");

  // Horizontal mirror: margin = 18 >> 2 = 4 columns (the vertical bar's
  // reservation narrowed the viewport). Cursor 30 with the band at column
  // 1 → right_x = 1+18-1-4 = 14; 30 > 14 → last_visible = min(34,
  // max(content_width, width)=100) = 34 → first = max(34-18+1,1) = 17.
  window.cursor_row = 5;
  window.first_visible_row = 1;
  window.cursor_column = 30;
  window.first_visible_column = 1;
  press_key(wm, fkcpp::term::KC::CURSOR_UP);
  wm.update();
  check(window.first_visible_column == 17,
        "cursor past the right margin scrolls columns after it");
  wm.update();
  check(window.first_visible_column == 17,
        "the horizontal follow is stable once inside");

  // Left mirror: cursor 2, band at 17 → left_x = 17+4 = 21; 2 < 21 →
  // first = max(2-4, 1) = 1.
  window.cursor_column = 2;
  press_key(wm, fkcpp::term::KC::CURSOR_RIGHT);
  wm.update();
  check(window.first_visible_column == 1,
        "a cursor left of the band scrolls back to column 1");
}

// ---------------------------------------------------------------------------
void test_click_to_focus() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);
  fkcpp::wm::WindowManager wm(terminal);

  fkcpp::wm::Window &first = wm.create_window("First");
  fkcpp::wm::Window &second = wm.create_window("Second");

  // Real pane geometry: the two bands stack — "First" owns rows
  // 0-4 (title + four content rows), "Second" rows 5-9. The hit-test
  // below reads exactly these rectangles; no hand-assigned geometry.
  check(
      first.y == 0 && first.height == 5 && second.y == 5 && second.height == 5,
      "the bands stack for the hit-test (real pane geometry)");

  // Wire coordinates are 1-based; the hit-test converts to canvas space.
  fkcpp::term::MouseEvent click;
  click.x = 5;  // column 4 → inside both bands' columns
  click.y = 8;  // row 7 → inside `second` (rows 5-9), below `first`
  wm.focus_window(first);
  check(wm.handle_event(click), "a press inside a window is consumed");
  check(wm.focused_window() == &second, "the clicked window takes focus");

  click.y = 3;  // row 2 → inside `first` (rows 0-4)
  wm.focus_window(second);
  check(wm.handle_event(click), "a press in the upper band is consumed");
  check(wm.focused_window() == &first, "the upper band takes focus");

  // A release carries no focus change (press semantics — Funky parity).
  click.released = true;
  wm.focus_window(second);
  check(!wm.handle_event(click), "a release passes through");
  check(wm.focused_window() == &second, "a release does not change focus");

  // A press outside every window passes through.
  click.released = false;
  terminal.resize(30, 12);  // bounds grow: relayout on the next update
  wm.update();
  check(first.height == 6 && second.y == 6,
        "a terminal resize re-lays-out the stack (update_size parity)");
  click.x = 25;  // column 24 → inside the wider bands' columns...
  click.y = 20;  // row 19 → below both bands (rows 0-11) — outside
  check(!wm.handle_event(click), "a click outside all windows passes");
  check(wm.focused_window() == &second, "focus is unchanged");

  // Mouse reporting off (the default) means no mouse events ever arrive —
  // routing simply never fires; nothing to assert beyond the type dispatch
  // above. Non-WM event types pass through untouched.
}

// ---------------------------------------------------------------------------
// The pane tree: structure and rectangle maths
// ---------------------------------------------------------------------------

void test_pane_tree_split_geometry() {
  using fkcpp::wm::split_direction;

  fkcpp::wm::PaneTree tree;

  // A fresh tree is a single leaf root with no bounds yet.
  fkcpp::wm::PaneNode &root = tree.node_at(tree.root_handle());
  check(root.is_leaf(), "a fresh tree is a single leaf");
  check(root.rectangle.width == 0 && root.rectangle.height == 0,
        "the fresh root has no rectangle until bounds arrive");

  tree.relayout_rectangles({0, 0, 80, 24});
  check(root.rectangle.width == 80 && root.rectangle.height == 24,
        "relayout gives the root its canvas bounds");

  // Bands move to the FIRST child when their leaf splits (the WM re-flows
  // them across both halves on its next layout pass). Seeded here, before
  // any split, so the check needs no extra handles. Sentinel value: the
  // tree never dereferences bands — only the WM touches them, and emptiness
  // is all the structure tests assert.
  std::vector<fkcpp::wm::Window *> sentinel_band{nullptr};
  root.window_bands = sentinel_band;

  // Vertical split: side-by-side halves; the returned handle is the SECOND
  // child; the original handle keeps addressing the (now internal) node.
  fkcpp::wm::PaneHandle second =
      tree.split_pane(tree.root_handle(), split_direction::VERTICAL);
  check(
      !root.is_leaf() && second != tree.root_handle(),
      "split turns the leaf into an internal node and returns the second half");
  check(root.first_child->window_bands.size() == 1,
        "the bands moved to the first child on split");

  // The halves tile the parent exactly around the carved border gutter:
  // the first half takes the floor of (extent-1)/2, the divider one cell,
  // the second the remainder.
  fkcpp::wm::PaneNode &first_half = *root.first_child;
  fkcpp::wm::PaneNode &second_half = tree.node_at(second);
  check(first_half.rectangle.width == 39 && first_half.rectangle.x == 0 &&
            second_half.rectangle.width == 40 && second_half.rectangle.x == 40,
        "a vertical split tiles 80 columns around the border gutter");
  check(root.has_divider && root.divider_rect.x == 39 &&
            root.divider_rect.width == 1 && root.divider_rect.height == 24,
        "the split carves a 1-cell divider gutter between the halves");

  // Splitting an internal pane throws — the tree grows by dividing leaves.
  bool threw = false;
  try {
    tree.split_pane(tree.root_handle(), split_direction::HORIZONTAL);
  } catch (const std::invalid_argument &) {
    threw = true;
  }
  check(threw, "splitting an internal pane throws");

  // Horizontal split of the second half: stacked quarters. The split node
  // itself keeps spanning its full region (internal nodes carry the whole
  // rectangle; only the leaves below are divided).
  fkcpp::wm::PaneHandle stacked =
      tree.split_pane(second, split_direction::HORIZONTAL);
  check(tree.node_at(stacked).rectangle.y == 12 &&
            tree.node_at(stacked).rectangle.height == 12 &&
            second_half.rectangle.height == 24,
        "a horizontal split stacks exact halves under the unchanged span");

  // Leaf collection reads first-before-second at every level.
  std::vector<fkcpp::wm::PaneNode *> leaves;
  tree.collect_leaves(leaves);
  check(leaves.size() == 3 && leaves[0] == root.first_child.get() &&
            leaves[1] == second_half.first_child.get() &&
            leaves[2] == &tree.node_at(stacked),
        "collect_leaves walks the tree in reading order");
}

void test_pane_tree_resize() {
  using fkcpp::wm::pane_edge;
  using fkcpp::wm::split_direction;

  fkcpp::wm::PaneTree tree;
  tree.relayout_rectangles({0, 0, 80, 24});
  fkcpp::wm::PaneHandle second =
      tree.split_pane(tree.root_handle(), split_direction::VERTICAL);
  fkcpp::wm::PaneHandle first = tree.first_child_handle(tree.root_handle());

  // Dragging the FIRST child's facing edge (right) grows it. The share
  // applies to the pane space (extent-1 = 79 columns): +10 cells is a
  // +126 per-mille step, landing the halves at 49 + gutter + 30.
  tree.resize_pane(first, pane_edge::RIGHT, 10);
  check(tree.node_at(second).rectangle.width == 30 &&
            tree.node_at(first).rectangle.width == 49,
        "a facing-edge drag moves the divider: +10 columns to the first half");

  // Dragging the SECOND child's facing edge (left) grows IT: -253 per-mille
  // from 626 lands at 29 + gutter + 50.
  tree.resize_pane(second, pane_edge::LEFT, 20);
  check(tree.node_at(second).rectangle.width == 50 &&
            tree.node_at(first).rectangle.width == 29,
        "the second half grows from its left edge");

  // Outer edges and cross-axis drags on LEAVES are no-ops (no divider
  // there); internal panes have no share to move either.
  const int width_before = tree.node_at(second).rectangle.width;
  tree.resize_pane(first, pane_edge::LEFT, 10);    // outer edge of first
  tree.resize_pane(second, pane_edge::RIGHT, 10);  // outer edge of second
  tree.resize_pane(first, pane_edge::TOP, 10);     // cross-axis drag
  tree.resize_pane(tree.root_handle(), pane_edge::RIGHT, 10);  // internal
  check(tree.node_at(second).rectangle.width == width_before,
        "outer-edge, cross-axis and internal drags do nothing");

  // The root leaf fills the terminal — resizing it is a no-op.
  fkcpp::wm::PaneTree solo;
  solo.relayout_rectangles({0, 0, 40, 10});
  solo.resize_pane(solo.root_handle(), pane_edge::RIGHT, 10);
  check(solo.node_at(solo.root_handle()).rectangle.width == 40,
        "a root leaf never resizes");

  // Clamping: both halves keep at least one cell.
  fkcpp::wm::PaneTree tiny;
  tiny.relayout_rectangles({0, 0, 4, 10});
  tiny.split_pane(tiny.root_handle(), split_direction::VERTICAL);
  tiny.resize_pane(tiny.first_child_handle(tiny.root_handle()),
                   pane_edge::RIGHT, 100);
  std::vector<fkcpp::wm::PaneNode *> leaves;
  tiny.collect_leaves(leaves);
  check(leaves.size() == 2 && leaves[0]->rectangle.width >= 1 &&
            leaves[1]->rectangle.width >= 1,
        "resize clamps keep both halves at least one cell wide");

  // A null handle never resolves.
  bool threw = false;
  try {
    tiny.node_at(fkcpp::wm::PaneHandle());
  } catch (const std::invalid_argument &) {
    threw = true;
  }
  check(threw, "a null handle never resolves");
}

void test_pane_tree_close() {
  using fkcpp::wm::split_direction;

  // Closing an EMPTY leaf: it dies and its sibling splices up over the
  // whole region (no hole, no one-child split). The sibling is found via
  // first_child_handle — split only hands out the second half's handle.
  fkcpp::wm::PaneTree tree;
  tree.relayout_rectangles({0, 0, 80, 24});
  fkcpp::wm::PaneHandle second =
      tree.split_pane(tree.root_handle(), split_direction::VERTICAL);
  fkcpp::wm::PaneHandle first = tree.first_child_handle(tree.root_handle());
  check(first != second && !first.is_null(),
        "the container exposes both halves' handles");

  // Close the second leaf: the first survives as the single leaf covering
  // everything, and its handle is returned.
  fkcpp::wm::PaneHandle survivor = tree.close_pane(second);
  std::vector<fkcpp::wm::PaneNode *> leaves;
  tree.collect_leaves(leaves);
  check(leaves.size() == 1 && leaves[0]->rectangle.width == 80,
        "closing a leaf leaves the sibling covering the whole region");
  check(survivor.pane_identity() == leaves[0]->pane_identity(),
        "the closing returns the surviving sibling's handle");

  // The closed pane's own handle goes stale — resolution throws.
  bool stale_threw = false;
  try {
    tree.node_at(second);
  } catch (const std::invalid_argument &) {
    stale_threw = true;
  }
  check(stale_threw, "a closed pane's handle no longer resolves");

  // Closing an internal root promotes its first child over everything;
  // the second half dies with the node. The promotion re-derives every
  // rectangle from the covered region, so the new root covers all at once.
  fkcpp::wm::PaneTree split_tree;
  split_tree.relayout_rectangles({0, 0, 80, 24});
  split_tree.split_pane(split_tree.root_handle(), split_direction::VERTICAL);
  fkcpp::wm::PaneHandle promoted =
      split_tree.close_pane(split_tree.root_handle());
  check(!promoted.is_null() && promoted == split_tree.root_handle() &&
            split_tree.node_at(promoted).rectangle.width == 80,
        "closing an internal root promotes its first child to cover all");

  // Closing the last leaf empties the tree gracefully.
  fkcpp::wm::PaneTree solo;
  solo.relayout_rectangles({0, 0, 10, 5});
  fkcpp::wm::PaneHandle null_handle = solo.close_pane(solo.root_handle());
  check(null_handle.is_null(), "closing a leaf root empties the tree");
  std::vector<fkcpp::wm::PaneNode *> no_leaves;
  solo.collect_leaves(no_leaves);
  check(no_leaves.empty(), "an emptied tree collects no leaves");
  solo.relayout_rectangles({0, 0, 10, 5});  // must not crash on the empty tree
  check(true, "relayout on an emptied tree is inert");

  // The LEAF guard: a leaf with windows cannot be closed — the WM must
  // reabsorb its bands first. Any non-empty list trips it; the tree never
  // dereferences bands, so emptiness is all this asserts.
  fkcpp::wm::PaneTree occupied;
  occupied.relayout_rectangles({0, 0, 20, 10});
  occupied.split_pane(occupied.root_handle(), split_direction::VERTICAL);
  fkcpp::wm::PaneHandle occupied_first =
      occupied.first_child_handle(occupied.root_handle());
  std::vector<fkcpp::wm::Window *> fake_band{nullptr};
  occupied.node_at(occupied_first).window_bands = fake_band;
  bool threw = false;
  try {
    occupied.close_pane(occupied_first);
  } catch (const std::invalid_argument &) {
    threw = true;
  }
  check(threw, "closing a leaf with windows throws");
}

// ---------------------------------------------------------------------------
// Band layout: the Bresenham height distribution, pinned against
// Funky's OWN test outputs (fkyrun test_suite/bresenham_delta.fky, run
// 2026-12-21) — the distribution is a transcription, so the reference's
// numbers are the spec.
// ---------------------------------------------------------------------------
void test_distribute_heights_ground_truth() {
  // (3, 10) -> 3, 4, 3
  std::vector<int> three_ten = fkcpp::wm::distribute_heights(3, 10);
  check(three_ten.size() == 3 && three_ten[0] == 3 && three_ten[1] == 4 &&
            three_ten[2] == 3,
        "bresenham_delta(3,10) matches Funky: 3,4,3");

  // (4, 10) -> 2, 3, 2, 3 — remainders alternate, never pile up.
  std::vector<int> four_ten = fkcpp::wm::distribute_heights(4, 10);
  check(four_ten.size() == 4 && four_ten[0] == 2 && four_ten[1] == 3 &&
            four_ten[2] == 2 && four_ten[3] == 3,
        "bresenham_delta(4,10) matches Funky: 2,3,2,3");

  // (3, 11) -> 4, 3, 4 — remainder on the edges when delta > base.
  std::vector<int> three_eleven = fkcpp::wm::distribute_heights(3, 11);
  check(three_eleven.size() == 3 && three_eleven[0] == 4 &&
            three_eleven[1] == 3 && three_eleven[2] == 4,
        "bresenham_delta(3,11) matches Funky: 4,3,4");

  // (4, 11) -> 3, 2, 3, 3 — the case a hand-trace got WRONG; the
  // ground-truth run is why this suite exists.
  std::vector<int> four_eleven = fkcpp::wm::distribute_heights(4, 11);
  check(four_eleven.size() == 4 && four_eleven[0] == 3 && four_eleven[1] == 2 &&
            four_eleven[2] == 3 && four_eleven[3] == 3,
        "bresenham_delta(4,11) matches Funky: 3,2,3,3");

  // Invariants beyond the pinned cases: shares always sum to amount and
  // never differ by more than one across the stack.
  bool sums_and_spreads_hold = true;
  for (int count = 1; count <= 12; ++count) {
    for (int amount = 0; amount <= 60; ++amount) {
      const std::vector<int> shares =
          fkcpp::wm::distribute_heights(count, amount);
      int total = 0;
      int minimum = shares[0];
      int maximum = shares[0];
      for (int share : shares) {
        total += share;
        minimum = std::min(minimum, share);
        maximum = std::max(maximum, share);
      }
      if (shares.size() != static_cast<std::size_t>(count) || total != amount ||
          maximum - minimum > 1) {
        sums_and_spreads_hold = false;
      }
    }
  }
  check(sums_and_spreads_hold,
        "every distribution sums to amount with a spread <= 1 cell");

  // Degenerate guards.
  check(fkcpp::wm::distribute_heights(0, 10).empty(),
        "zero windows distribute nothing");
  const std::vector<int> zero_amount = fkcpp::wm::distribute_heights(3, 0);
  check(zero_amount.size() == 3 && zero_amount[0] == 0 && zero_amount[1] == 0 &&
            zero_amount[2] == 0,
        "a zero amount yields all-zero shares");
}

// ---------------------------------------------------------------------------
// Band layout inside a leaf pane: Funky's $layout_variable_sized_
// windows accounting (titles first, even distribution over the rest —
// minimize collapsing non-focused bands to their title line).
// ---------------------------------------------------------------------------

// Build n windows through a throwaway manager (Window's constructor is
// WM-private) and hand back their pointers as bands.
std::vector<fkcpp::wm::Window *> make_bands(fkcpp::wm::WindowManager &wm,
                                            int count) {
  std::vector<fkcpp::wm::Window *> bands;
  for (int i = 0; i < count; ++i) {
    bands.push_back(&wm.create_window("Band" + std::to_string(i)));
  }
  return bands;
}

void test_layout_leaf_bands() {
  using fkcpp::wm::PaneRect;

  // Each phase mints its bands through a FRESH throwaway manager: since
  // With the pane tree, create_window joins the root leaf and relayouts
  // eagerly, so a shared manager would stomp earlier phases' geometry with
  // every later window creation (the direct layout_leaf_bands calls below own
  // their bands exclusively — nothing else may rewrite them).

  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);
  fkcpp::wm::WindowManager wm(terminal);

  // Two bands split ten rows: titles take two, the rest distributes 4+4.
  auto bands = make_bands(wm, 2);
  fkcpp::wm::layout_leaf_bands(PaneRect{0, 0, 20, 10}, bands,
                               wm.focused_window());
  check(bands[0]->y == 0 && bands[0]->height == 5 && bands[0]->x == 0 &&
            bands[0]->width == 20,
        "first band: title row + even share at the leaf origin");
  check(bands[1]->y == 5 && bands[1]->height == 5,
        "second band stacks directly below, same height");
  check(bands[0]->content_height == 0 && bands[1]->content_height == 0 &&
            bands[0]->content_width == 0,
        "layout assigns geometry only — the owner's extents stay untouched");

  // Remainders spread instead of piling: three bands over eleven rows.
  // Titles take three; eight remaining share as 3,2,3 (the ground-truth
  // bresenham pattern for count=3, amount=8).
  fkcpp::term::Terminal eleven_terminal;
  eleven_terminal.resize(20, 11);
  fkcpp::wm::WindowManager eleven_windows(eleven_terminal);
  auto three = make_bands(eleven_windows, 3);
  fkcpp::wm::layout_leaf_bands(PaneRect{0, 0, 20, 11}, three, nullptr);
  const int total_rows = three[0]->height + three[1]->height + three[2]->height;
  check(total_rows == 11 && three[0]->height == 4 && three[1]->height == 3 &&
            three[2]->height == 4,
        "eleven rows over three bands tile exactly with spread remainders");
  check(three[0]->y == 0 && three[1]->y == 4 && three[2]->y == 7,
        "the y-walk stacks bands contiguously from the leaf origin");

  // A minimized NON-focused band keeps only its title line; the freed
  // rows go to its sibling.
  three[0]->size_state = fkcpp::wm::window_size_state::MINIMIZED;
  fkcpp::wm::layout_leaf_bands(PaneRect{0, 0, 20, 11}, three, nullptr);
  check(three[0]->height == 1 && three[0]->content_height == 0,
        "a minimized band collapses to its title line");
  check(three[1]->y == 1 && three[1]->height + three[2]->height == 10,
        "the freed rows flow to the siblings below");

  // Funky's exclusion quirk: a minimized FOCUSED window keeps its content.
  fkcpp::wm::layout_leaf_bands(PaneRect{0, 0, 20, 11}, three, three[0]);
  check(three[0]->height > 1,
        "the minimized focused window is spared the collapse (Funky branch 1)");

  // Non-origin leaf: geometry comes from the rectangle, not the canvas.
  fkcpp::term::Terminal solo_terminal;
  solo_terminal.resize(20, 10);
  fkcpp::wm::WindowManager solo_windows(solo_terminal);
  auto solo = make_bands(solo_windows, 1);
  fkcpp::wm::layout_leaf_bands(PaneRect{5, 3, 30, 8}, solo, solo[0]);
  check(solo[0]->x == 5 && solo[0]->y == 3 && solo[0]->width == 30 &&
            solo[0]->height == 8,
        "a leaf away from the origin places its band inside the rectangle");

  // The whole stack tiles its pane exactly — the invariant that matters
  // for painting: no gaps, no overlaps, no overflow (with sane inputs).
  int walked = 0;
  for (fkcpp::wm::Window *band : three) {
    check(band->y == walked, "stack contiguity holds across mixed states");
    walked += band->height;
  }
  check(walked == 11, "the mixed-state stack still tiles the pane exactly");
}

// ---------------------------------------------------------------------------
// The maximized branch of layout_leaf_bands — Funky's compute_maximized_
// layout accounting (window_manager.fky:1028-1063): the maximized band
// takes every content row, all others collapse to their title line.
// ---------------------------------------------------------------------------
void test_maximized_band_layout() {
  using fkcpp::wm::PaneRect;
  using fkcpp::wm::window_size_state;

  // Three bands over ten rows with the MIDDLE one maximized: its share is
  // the remainder after all three title rows (10 - 3 = 7 content), the
  // others collapse. The stack keeps its order — the maximizer sits at
  // its stack position, not at the top.
  {
    fkcpp::term::Terminal terminal;
    terminal.resize(20, 10);
    fkcpp::wm::WindowManager wm(terminal);
    auto bands = make_bands(wm, 3);
    bands[1]->size_state = window_size_state::MAXIMIZED;
    fkcpp::wm::layout_leaf_bands(PaneRect{0, 0, 20, 10}, bands, nullptr);
    check(bands[0]->height == 1 && bands[2]->height == 1,
          "the non-maximized bands collapse to their title lines");
    check(bands[1]->y == 1 && bands[1]->height == 8 &&
              bands[1]->content_height == 0,
          "the maximized band takes every content row at its stack position"
          " (extents stay the owner's data)");
    int walked = 0;
    bool contiguous = true;
    for (fkcpp::wm::Window *band : bands) {
      contiguous = contiguous && band->y == walked;
      walked += band->height;
    }
    check(contiguous && walked == 10,
          "the maximized stack tiles its pane exactly");
  }

  // First-maximizer-wins: two maximized bands can only arrive by direct
  // field write (the WM enforces one per pane); the FIRST in stack order
  // takes the content, later ones collapse like any other band.
  {
    fkcpp::term::Terminal terminal;
    terminal.resize(20, 10);
    fkcpp::wm::WindowManager wm(terminal);
    auto bands = make_bands(wm, 3);
    bands[0]->size_state = window_size_state::MAXIMIZED;
    bands[2]->size_state = window_size_state::MAXIMIZED;
    fkcpp::wm::layout_leaf_bands(PaneRect{0, 0, 20, 10}, bands, nullptr);
    check(
        bands[0]->height == 8 && bands[1]->height == 1 && bands[2]->height == 1,
        "the first maximized band wins; later ones collapse");
  }

  // Maximize overrides the minimized-focused exemption: with a maximizer
  // present every non-maximized band collapses — even a focused minimized
  // one (Funky's compute_maximized_layout never consults is_minimized).
  {
    fkcpp::term::Terminal terminal;
    terminal.resize(20, 10);
    fkcpp::wm::WindowManager wm(terminal);
    auto bands = make_bands(wm, 2);
    bands[0]->size_state = window_size_state::MINIMIZED;
    bands[1]->size_state = window_size_state::MAXIMIZED;
    fkcpp::wm::layout_leaf_bands(PaneRect{0, 0, 20, 10}, bands, bands[0]);
    check(bands[0]->height == 1 && bands[1]->y == 1 && bands[1]->height == 9,
          "the maximized branch overrides the minimize exclusion");
  }

  // Degenerate: titles alone exceed the leaf — the maximizer floors at its
  // title line (identity floor); no band goes below one row. The stack
  // overflows the pane exactly as Funky's does.
  {
    fkcpp::term::Terminal terminal;
    terminal.resize(20, 2);
    fkcpp::wm::WindowManager wm(terminal);
    auto bands = make_bands(wm, 3);
    bands[0]->size_state = window_size_state::MAXIMIZED;
    fkcpp::wm::layout_leaf_bands(PaneRect{0, 0, 20, 2}, bands, nullptr);
    bool all_at_least_title =
        bands[0]->height >= 1 && bands[1]->height >= 1 && bands[2]->height >= 1;
    check(all_at_least_title,
          "the title-line floor holds when titles exceed the pane");
  }
}

// ---------------------------------------------------------------------------
// The WM-routed pane operations: split/place, resize both halves,
// close WITHOUT losing windows (reabsorption), permanent root, stale guards.
// ---------------------------------------------------------------------------
void test_pane_operations() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);
  fkcpp::wm::WindowManager wm(terminal);

  // Phase 1 — split the root and place a window in each half. The existing
  // window stays in the FIRST half (the split halves the pane, not the
  // stack); the returned handle addresses the fresh second half. With the
  // border gutter carved, 20 columns tile as 9 + divider + 10.
  fkcpp::wm::Window &left_window = wm.create_window("Left");
  const fkcpp::wm::PaneHandle root = wm.root_handle();
  const fkcpp::wm::PaneHandle second =
      wm.split_pane(root, fkcpp::wm::split_direction::VERTICAL);
  check(
      left_window.x == 0 && left_window.width == 9 && left_window.height == 10,
      "the first half takes the left columns, full height");

  // The container handle now addresses a split — creating into it throws.
  bool threw_on_container = false;
  try {
    wm.create_window_in_pane(root, "Nope");
  } catch (const std::invalid_argument &) {
    threw_on_container = true;
  }
  check(threw_on_container, "creating into a split container throws");

  fkcpp::wm::Window &right_window = wm.create_window_in_pane(second, "Right");
  check(right_window.x == 10 && right_window.width == 10 &&
            right_window.height == 10,
        "the new window fills the second half");

  // Phase 2 — resize BOTH halves: the second via its own handle, the first
  // via first_child_handle (the container handle addresses neither half).
  // Growing the second pane from its LEFT edge moves the divider left:
  // share 500 → 343 per-mille of the 19-column pane space = 6 + gutter + 13.
  wm.resize_pane(second, fkcpp::wm::pane_edge::LEFT, 3);
  check(right_window.x == 7 && right_window.width == 13,
        "growing the second pane from its left edge moves the divider");

  // Growing the first from its facing (right) edge: share 343 → 448 =
  // 8 + gutter + 11 columns.
  const fkcpp::wm::PaneHandle first = wm.first_child_handle(root);
  wm.resize_pane(first, fkcpp::wm::pane_edge::RIGHT, 2);
  check(
      left_window.width == 8 && right_window.x == 9 && right_window.width == 11,
      "the first half grows from its facing edge; the second follows");

  // Phase 3 — close a leaf WITH windows: they are reabsorbed into the
  // successor's leftmost leaf, never destroyed. The tree now collapses to
  // one leaf over the whole region: two bands over ten rows = 5 + 5.
  wm.close_pane(second);
  check(right_window.x == 0 && right_window.width == 20 &&
            right_window.height == 5 && right_window.y == 5,
        "the reabsorbed window joins the survivor's stack (full width)");
  check(left_window.width == 20 && left_window.height == 5,
        "the survivor's own window re-shares the rows with it");

  // The closed handle is stale — operations on it throw.
  bool threw_on_stale = false;
  try {
    wm.split_pane(second, fkcpp::wm::split_direction::HORIZONTAL);
  } catch (const std::invalid_argument &) {
    threw_on_stale = true;
  }
  check(threw_on_stale, "operating on a closed pane's handle throws");

  // Phase 4 — the root pane is permanent at WM level.
  bool threw_on_root = false;
  try {
    wm.close_pane(wm.root_handle());
  } catch (const std::invalid_argument &) {
    threw_on_root = true;
  }
  check(threw_on_root, "closing the root pane throws");

  // Phase 5 — closing an INTERNAL node: the promoted first half keeps its
  // windows in place; the dying second half's windows are reabsorbed into
  // the successor's leftmost leaf. Shape: split the root, place a window
  // in the right half, then split the LEFT half again — that inner
  // container is a NON-root internal node, and its second child gets a
  // window of its own to be reabsorbed by the close.
  const fkcpp::wm::PaneHandle right_half =
      wm.split_pane(wm.root_handle(), fkcpp::wm::split_direction::VERTICAL);
  fkcpp::wm::Window &inner = wm.create_window_in_pane(right_half, "Inner");
  check(inner.x == 10 && inner.width == 10 && inner.height == 10,
        "the window placed after the split fills its half");

  const fkcpp::wm::PaneHandle left_half =
      wm.first_child_handle(wm.root_handle());
  const fkcpp::wm::PaneHandle doomed_half =
      wm.split_pane(left_half, fkcpp::wm::split_direction::VERTICAL);
  fkcpp::wm::Window &doomed =
      wm.create_window_in_pane(doomed_half, "Doomed-half");
  check(doomed.x == 5 && doomed.width == 4 && doomed.height == 10,
        "the inner split's second child takes the middle columns");
  check(left_window.width == 4 && left_window.height == 5,
        "the promoted region halves; its bands re-stack inside their half");

  wm.close_pane(left_half);  // non-root internal container
  check(
      doomed.x == 0 && doomed.width == 9 && doomed.height == 3 && doomed.y == 7,
      "the dying half's window was reabsorbed into the successor's stack");
  check(inner.x == 10 && inner.width == 10 && inner.height == 10,
        "the untouched sibling pane keeps its region and window");

  // The tree: root split [F11{Left, Right, Doomed-half} | F2{Inner}] —
  // three bands over ten rows share as 2,3,2 content (bresenham), heights
  // 3,4,3 with the title rows.
  check(left_window.height == 3 && right_window.height == 4 &&
            right_window.y == 3,
        "the reabsorbed stack keeps the bresenham spread in the promoted "
        "leaf");

  // Phase 6 — after a split, plain create_window (the root-leaf placement)
  // throws by design: the root addresses a container, and only leaves hold
  // windows. Placement is explicit once the screen is split.
  bool threw_on_split_root_create = false;
  try {
    wm.create_window("Nowhere");
  } catch (const std::invalid_argument &) {
    threw_on_split_root_create = true;
  }
  check(threw_on_split_root_create,
        "creating without a pane on a split tree throws (leaf placement is "
        "explicit)");

  // The closed container's handle is stale; the promoted leaf is reachable
  // through the root — and explicit placement works after the close.
  fkcpp::wm::Window &fresh = wm.create_window_in_pane(
      wm.first_child_handle(wm.root_handle()), "Fresh");
  check(fresh.width == 9 && fresh.y == 7,
        "an explicit placement into the promoted leaf works after the close");
}

// ---------------------------------------------------------------------------
// The chrome bands: message line (bottom) + status (top row).
// Geometry insets, painting, stacking, id semantics, deterministic expiry.
// ---------------------------------------------------------------------------
void test_message_line_and_status() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);
  fkcpp::wm::WindowManager wm(terminal);

  fkcpp::wm::Window &window = wm.create_window("W");
  check(window.height == 10 && window.y == 0,
        "the baseline: no chrome, the window fills the canvas");

  // The default message occupies the bottom band alone (calc_message_
  // height's fallback): one line carves the window to nine rows.
  wm.set_default_message("ready");
  check(window.height == 9 && window.y == 0,
        "a default message carves one row off the window region");
  wm.update();
  check(terminal.get_cell(0, 9).character == U'r',
        "the default message paints at the band's first row");

  // Multi-line text: heights are line counts.
  wm.set_default_message("alpha\nbeta");
  check(window.height == 8, "a two-line default carves two rows");
  wm.update();
  check(terminal.get_cell(0, 8).character == U'a' &&
            terminal.get_cell(0, 9).character == U'b',
        "the lines stack from the band's top");

  // Shown messages REPLACE the default's band entirely — their heights
  // SUM (two one-liners = two rows; the default is not drawn alongside).
  wm.show_message(1, 60, "one");
  wm.show_message(2, 60, "two");
  check(window.height == 8, "shown messages carry the band while any exist");
  wm.update();
  check(terminal.get_cell(0, 8).character == U'o' &&
            terminal.get_cell(0, 9).character == U't',
        "messages stack top-to-bottom inside the band");

  // A multi-line message adds its line count to the sum.
  wm.show_message(3, 60, "x\ny\nz");
  check(window.height == 5, "the band is the SUM of message heights");
  wm.update();
  check(terminal.get_cell(0, 5).character == U'o' &&
            terminal.get_cell(0, 7).character == U'x' &&
            terminal.get_cell(0, 9).character == U'z',
        "the three-line message occupies the band's bottom rows");

  // Re-showing a known id REPLACES its entry — Funky's filter-first +
  // push means the message re-enters at the END of the stack (its old
  // row re-tightens with the next message; nothing stale survives, the
  // rows are cleared before they are drawn).
  wm.show_message(1, 60, "o");
  wm.update();
  check(terminal.get_cell(0, 9).character == U'o' &&
            terminal.get_cell(0, 5).character == U't',
        "the replaced message re-enters at the stack's end (Funky order)");
  check(terminal.get_cell(1, 5).character == U'w' &&
            terminal.get_cell(2, 5).character == U'o',
        "the vacated row re-tightens with the next message");

  // Removal frees the rows; an unknown id is a silent no-op. The stack
  // re-tightens from the band's top. The freed rows re-enter the window's
  // band, and the window's per-pass clear repaints them with its own
  // background — the WM clears what it paints (Funky's $show_contents
  // clears the view every pass); nothing stale survives a band change.
  wm.remove_message(2);
  wm.remove_message(99);
  check(window.height == 6, "removing a message gives its rows back");
  wm.update();
  check(terminal.get_cell(0, 6).character == U'x' &&
            terminal.get_cell(0, 9).character == U'o',
        "the stack re-tightens from the band's top after the removal");
  check(terminal.get_cell(0, 5).character == U' ',
        "freed rows are repainted by the window's band clear (no residue)");

  // An empty text is a removal, not a blank message.
  wm.show_message(1, 60, "");
  check(window.height == 7, "showing an empty text removes the entry");

  // Expiry is deterministic at timeout zero: the entry's instant is not
  // strictly after the update's clock reading, so update() drops it and
  // re-derives — no sleeping involved.
  wm.remove_message(3);
  wm.set_default_message("");
  check(window.height == 10, "clearing the default restores the full region");
  wm.show_message(7, 0, "gone-at-once");
  wm.update();
  check(window.height == 10,
        "a timeout-zero message expires on the next update (band restored)");
  // The restored band's window clear repaints the rows the expired
  // message had occupied — same contract as the removal above: no stale
  // cells survive a band change.
  check(terminal.get_cell(0, 9).character == U' ',
        "rows freed by expiry are repainted by the window's band clear");

  // The status band: top row, right-aligned, BLACK on VERY_LIGHT_GREY —
  // and its row carves the window region down by one (first_y parity).
  wm.set_status("READY");
  check(window.y == 1 && window.height == 9,
        "the status row offsets the window stack (Funky's first_y)");
  wm.update();
  const fkcpp::term::Cell &status_cell = terminal.get_cell(15, 0);
  check(status_cell.character == U'R',
        "the status right-aligns (20 - 5 = column 15)");
  check(status_cell.bg_color == 0xE0E0E0u && status_cell.fg_color == 0u,
        "the status band is BLACK on VERY_LIGHT_GREY (Funky parity)");

  // Clearing the status restores the window to the full height.
  wm.set_status("");
  check(window.y == 0 && window.height == 10,
        "clearing the status removes the top inset");
  wm.update();
  check(terminal.get_cell(0, 0).character == U'W',
        "the title bar returns to row 0 after the clear");
}

// ---------------------------------------------------------------------------
// The menu bar: shortcut assignment (create_menu transcription),
// top-band painting, popup geometry, keyboard activation, removal.
// ---------------------------------------------------------------------------
void test_menu_bar() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);
  fkcpp::wm::WindowManager wm(terminal);

  int alpha_fired = 0;
  int open_fired = 0;
  int ape_fired = 0;
  int xray_fired = 0;
  int zebra_fired = 0;
  // The item set pins create_menu's four behaviors: plain word starts
  // ("Alpha"→'a', "Open..."→'o', "Xray"→'x'); the FALLBACK when the word
  // start is taken ("an ape"→'n' at position 1 — its 'a' belongs to item
  // zero and no other word start follows); and a later word start that
  // OUTRANKS an earlier fallback ("xylo zebra"→'z' at position 5 — the
  // scan keeps going past 'y').
  std::vector<fkcpp::wm::MenuItem> file_items = {
      {"Alpha", [&alpha_fired] { ++alpha_fired; }},
      {"Open...", [&open_fired] { ++open_fired; }},
      {"an ape", [&ape_fired] { ++ape_fired; }},
      {"Xray", [&xray_fired] { ++xray_fired; }},
      {"xylo zebra", [&zebra_fired] { ++zebra_fired; }},
  };
  fkcpp::wm::Window &window = wm.create_window("W");

  // add_menu makes the bar exist: the top band appears (first_y inset) and
  // the window drops one row.
  const int file_index = wm.add_menu("File", file_items);
  check(file_index == 0, "add_menu returns the menu's index");
  check(window.y == 1 && window.height == 9,
        "the menu bar carves the top row off the window region");

  wm.update();
  // The bar: first letter RED BOLD, rest BLACK BOLD on VERY_LIGHT_GREY.
  const fkcpp::term::Cell &first_letter = terminal.get_cell(0, 0);
  check(first_letter.character == U'F' && first_letter.fg_color == term::RED &&
            first_letter.bg_color == 0xE0E0E0u,
        "the title's first letter draws RED on the band colour");
  check((first_letter.text_attributes & 1) != 0,
        "menu labels are BOLD (Funky's draw_menus)");
  const fkcpp::term::Cell &rest_of_title = terminal.get_cell(1, 0);
  check(rest_of_title.character == U'i' && rest_of_title.fg_color == 0u &&
            (rest_of_title.text_attributes & 1) != 0,
        "the title's remaining letters draw BLACK BOLD");
  check(window.y == 1 && terminal.get_cell(0, 1).character == U'W',
        "the window's title bar sits below the band");

  // ALT + the title's first letter opens the popup — and consumes the key
  // (window navigation never sees it).
  fkcpp::term::KeyEvent alt_f(term::KC::ALT_F);
  check(wm.handle_event(alt_f), "ALT+F opens the menu (consumed)");
  wm.update();
  // Popup geometry (Funky's create_menu box in 0-based cells): border at
  // column 0, rows 1..7 for five items (height = items + 2; content sits
  // directly under the top border), longest label ("xylo zebra" = 10) + 4
  // columns wide.
  check(terminal.get_cell(0, 1).character == U'┏',
        "the popup's top-left corner anchors at the bar column");
  check(terminal.get_cell(0, 7).character == U'┗',
        "the popup box spans items + 2 rows (heavy bottom-left corner)");
  check(terminal.get_cell(5, 1).character == U'━' &&
            terminal.get_cell(13, 7).character == U'┛' &&
            terminal.get_cell(13, 1).character == U'┓',
        "the top edge and the heavy right corners place the longest-label+4"
        " width — every corner carries the heavy weight to match the edges");

  // The assigned shortcut letters paint RED at their recorded positions —
  // the label's ORIGINAL character (Funky redraws label(pos)):
  //   "Alpha" → 'a'@0, "Open..." → 'o'@0, "an ape" → 'n'@1 (the fallback:
  //   its 'a' word start belongs to item zero), "Xray" → 'x'@0,
  //   "xylo zebra" → 'z'@5 (the later word start outranks the 'y'
  //   fallback — create_menu's scan kept going past it).
  check(terminal.get_cell(2, 2).character == U'A' &&
            terminal.get_cell(2, 2).fg_color == term::RED,
        "the word-start letter draws RED at its label position");
  check(terminal.get_cell(3, 4).character == U'n' &&
            terminal.get_cell(3, 4).fg_color == term::RED,
        "the taken-word-start item keeps its fallback letter in RED");
  check(terminal.get_cell(7, 6).character == U'z' &&
            terminal.get_cell(7, 6).fg_color == term::RED,
        "the later word start beats the earlier fallback (scan continued)");

  // Activation matrix — each pinned letter fires its OWN item's callback
  // (the captured counters below are the only proof) and closes the popup.
  wm.handle_event(alt_f);
  check(wm.handle_event(term::KeyEvent(U'a')),
        "the plain word-start letter is consumed");
  wm.handle_event(alt_f);
  check(wm.handle_event(term::KeyEvent(U'o')),
        "the second item's word start is consumed");
  wm.handle_event(alt_f);
  check(wm.handle_event(term::KeyEvent(U'n')),
        "the FALLBACK letter ('an ape') is consumed");
  wm.handle_event(alt_f);
  check(wm.handle_event(term::KeyEvent(U'x')),
        "the third menu's word start is consumed");
  wm.handle_event(alt_f);
  check(wm.handle_event(term::KeyEvent(U'z')),
        "the outranking word start ('xylo zebra') is consumed");
  wm.update();
  check(terminal.get_cell(0, 1).character == U'W',
        "the last activation closed the popup (window shows through)");
  check(alpha_fired == 1 && open_fired == 1 && ape_fired == 1 &&
            xray_fired == 1 && zebra_fired == 1,
        "each shortcut fired exactly its own item's callback — once each");

  // The swallowed key: 'q' belongs to nobody — consumed as menu business,
  // no callback fires, the popup stays open.
  wm.handle_event(alt_f);
  check(wm.handle_event(term::KeyEvent(U'q')),
        "an unassigned letter with the popup open is consumed (modal-lite)");
  check(alpha_fired == 1 && open_fired == 1 && ape_fired == 1 &&
            xray_fired == 1 && zebra_fired == 1,
        "the swallowed key fired nothing");
  wm.update();
  check(terminal.get_cell(0, 1).character == U'┏',
        "the popup stayed open under the swallowed key");

  // ESC closes without firing anything.
  check(wm.handle_event(term::KeyEvent(term::KC::ESCAPE)),
        "ESC with the popup open is consumed");
  wm.update();
  check(terminal.get_cell(0, 1).character == U'W', "ESC closed the popup");

  // A second menu joins the bar one blank column after the first title;
  // its popup anchors at ITS column, and ALT-switching moves between them.
  int edit_fired = 0;
  std::vector<fkcpp::wm::MenuItem> edit_items = {
      {"Cut", [&edit_fired] { ++edit_fired; }},
  };
  wm.add_menu("Edit", edit_items);
  wm.update();
  check(terminal.get_cell(5, 0).character == U'E',
        "the second label starts after title width + one blank column");

  wm.handle_event(fkcpp::term::KeyEvent(term::KC::ALT_E));
  wm.update();
  check(terminal.get_cell(5, 1).character == U'┏',
        "the popup anchors under its own label column");
  check(wm.handle_event(fkcpp::term::KeyEvent(U'c')),
        "the single item's shortcut fires it");
  check(edit_fired == 1, "the Edit menu's callback fired");

  // Switching while open: the Alt-loop runs AHEAD of the open-popup branch
  // (Funky's handle_event order) — Alt+E from File's popup moves to Edit's
  // with no intervening close.
  wm.handle_event(alt_f);
  wm.handle_event(fkcpp::term::KeyEvent(term::KC::ALT_E));
  wm.update();
  check(terminal.get_cell(5, 1).character == U'┏',
        "ALT+E while File's popup is open switches to Edit's");
  check(terminal.get_cell(0, 1).character == U'W',
        "the switched-away popup is gone (the window shows through)");

  // Navigation does not leak under an open popup: switch to File and press
  // a cursor key — consumed by the menu branch, the window never scrolls.
  wm.handle_event(alt_f);
  window.first_visible_row = 3;
  check(wm.handle_event(fkcpp::term::KeyEvent(term::KC::CURSOR_DOWN)),
        "cursor keys are consumed while a popup is open");
  check(window.first_visible_row == 3,
        "the focused window did not scroll under the popup");
  wm.handle_event(fkcpp::term::KeyEvent(term::KC::ESCAPE));

  // With no menus and no status the band disappears: the window returns to
  // the full height.
  wm.remove_menu(1);  // Edit — indices shift, File keeps index 0
  wm.remove_menu(0);  // File
  check(window.y == 0 && window.height == 10,
        "removing every menu removes the top inset");
  wm.update();
  check(terminal.get_cell(0, 0).character == U'W',
        "the title bar returns to row 0 with no chrome");

  // Out-of-range removal is inert (no throw — the bar has no guards).
  wm.remove_menu(5);
  wm.remove_menu(-1);

  // Keys pass through untouched when the bar is empty.
  check(!wm.handle_event(fkcpp::term::KeyEvent(term::KC::ALT_F)),
        "with no menus ALT+F passes through");
}

// ---------------------------------------------------------------------------
// Colour schemes (TEDI's model): the three predefined sets with exact
// values, selection, wrap-around cycling, user-defined additions, the
// out-of-range guard.
// ---------------------------------------------------------------------------
void test_colour_schemes() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);
  fkcpp::wm::WindowManager wm(terminal);

  // The manager starts with TEDI's three sets in order, light selected
  // (TEDI's colour_set_index_of 1 = the first entry).
  check(wm.colour_schemes.size() == 3, "three predefined schemes");
  check(wm.current_colour_scheme().name == "light",
        "light is the default selection (TEDI's index)");
  check(wm.current_colour_scheme().text_colour == 0x000000u &&
            wm.current_colour_scheme().background_colour == 0xFFFFFFu,
        "light: BLACK on WHITE — TEDI's values verbatim");

  wm.set_colour_scheme(1);
  check(wm.current_colour_scheme().name == "dark" &&
            wm.current_colour_scheme().text_colour == 0xF0F0F0u &&
            wm.current_colour_scheme().background_colour == 0x201010u,
        "dark: near-white on warm near-black — TEDI's values verbatim");

  wm.set_colour_scheme(2);
  check(wm.current_colour_scheme().name == "blue" &&
            wm.current_colour_scheme().text_colour == 0xFFFFFFu &&
            wm.current_colour_scheme().background_colour == 0x0000FFu,
        "blue: WHITE on BLUE — the Borland reminiscence, TEDI's values");

  // Cycling advances one and wraps past the last (TEDI's $change_colour_set
  // walk: idx > length -> back to the first).
  wm.cycle_colour_scheme();
  check(
      wm.colour_scheme_index == 0 && wm.current_colour_scheme().name == "light",
      "cycling past blue wraps to light");
  wm.cycle_colour_scheme();
  wm.cycle_colour_scheme();
  check(wm.colour_scheme_index == 2, "cycling advances one set at a time");

  // User-defined schemes append; existing indices stay valid.
  wm.add_colour_scheme(
      fkcpp::wm::colour_scheme{"solarized", 0x839496, 0x002B36});
  check(wm.colour_schemes.size() == 4 && wm.colour_schemes[2].name == "blue",
        "the user's set appends; predefined indices are stable");
  wm.set_colour_scheme(3);
  check(wm.current_colour_scheme().name == "solarized" &&
            wm.current_colour_scheme().text_colour == 0x839496u &&
            wm.current_colour_scheme().background_colour == 0x002B36u,
        "the user's set is selectable like any other");
  wm.cycle_colour_scheme();
  check(wm.colour_scheme_index == 0,
        "cycling accounts for the appended set (solarized wraps to light)");

  // Out-of-range selection throws — a silent no-op would let the app's UI
  // state drift from what is painted.
  bool threw_on_high = false;
  try {
    wm.set_colour_scheme(4);
  } catch (const std::invalid_argument &) {
    threw_on_high = true;
  }
  check(threw_on_high, "out-of-range selection throws");
  bool threw_on_negative = false;
  try {
    wm.set_colour_scheme(-1);
  } catch (const std::invalid_argument &) {
    threw_on_negative = true;
  }
  check(threw_on_negative && wm.colour_scheme_index == 0,
        "negative selection throws and changes nothing");
}

// ---------------------------------------------------------------------------
// The modal dialog: Funky's single-slot dialog_of, centred
// content+6 × content+4 box painted from the current colour scheme, modal
// input grab, ESC close.
// ---------------------------------------------------------------------------
void test_modal_dialog() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);
  fkcpp::wm::WindowManager wm(terminal);

  fkcpp::wm::Window &window = wm.create_window("W");
  window.content_height = 40;  // navigation has somewhere to scroll

  // close_dialog with none open is inert (Funky's guard shape).
  wm.close_dialog();
  check(!wm.dialog_open(), "closing when no dialog is open is inert");

  // Geometry: title "Hi" + lines {"one","two"} → box = longest+6 × count+4
  // = 9 × 6, centred x=(20-9)/2=5, y=(10-6)/2=2 (odd remainder leans left —
  // Funky's integer division).
  wm.open_dialog(fkcpp::wm::Dialog{"Hi", {"one", "two"}});
  check(wm.dialog_open(), "open_dialog opens the single slot");
  wm.update();
  check(terminal.get_cell(5, 2).character == U'┏' &&
            terminal.get_cell(13, 7).character == U'┛',
        "the box centres with Funky's layout_dialog arithmetic");
  // All four corners, heavy weights (the light-└ defect caught on a real screen
  // was a bottom-left mismatch — corner-only-pairs checks missed it):
  check(terminal.get_cell(13, 2).character == U'┓' &&
            terminal.get_cell(5, 7).character == U'┗',
        "the top-right and bottom-left corners carry the heavy weight too");
  // The vertical-edge regression pin (a real-screen review caught the defect:
  // draw_text paints a repeated-┃ string SIDEWAYS, so the old code left a
  // ┃┃┃┃┃ run on the first inner row and bare sides below): mid-height
  // cells on BOTH sides carry the border, and the interior stays clean.
  check(terminal.get_cell(5, 4).character == U'┃' &&
            terminal.get_cell(13, 4).character == U'┃' &&
            terminal.get_cell(5, 6).character == U'┃' &&
            terminal.get_cell(13, 6).character == U'┃',
        "the vertical borders run down BOTH sides at every inner row");
  check(terminal.get_cell(7, 3).character == U' ' &&
            terminal.get_cell(9, 6).character == U' ',
        "no stray border cells inside the box");
  check(terminal.get_cell(8, 2).character == U'H',
        "the title centres ON the top border row");
  check(terminal.get_cell(8, 4).character == U'o' &&
            terminal.get_cell(8, 5).character == U't',
        "lines draw from the content origin (+3 columns, +2 rows)");

  // Scheme-driven painting: light (the default) is BLACK on WHITE; switching
  // to dark repaints the SAME box with the scheme's pair.
  const fkcpp::term::Cell &light_line = terminal.get_cell(8, 4);
  check(light_line.fg_color == 0x000000u && light_line.bg_color == 0xFFFFFFu,
        "the default light scheme paints the dialog");
  wm.set_colour_scheme(1);  // dark
  wm.update();
  const fkcpp::term::Cell &dark_line = terminal.get_cell(8, 4);
  check(dark_line.character == U'o' && dark_line.fg_color == 0xF0F0F0u &&
            dark_line.bg_color == 0x201010u,
        "the dialog repaints from the CURRENT scheme (dark)");

  // The modal grab: navigation keys and clicks are swallowed while the
  // dialog is open — the window beneath stays inert.
  window.first_visible_row = 3;
  check(wm.handle_event(fkcpp::term::KeyEvent(term::KC::CURSOR_DOWN)),
        "navigation is consumed under an open dialog");
  check(window.first_visible_row == 3, "the window did not scroll");
  fkcpp::term::MouseEvent click;
  click.x = 1;
  click.y = 2;  // row 1 → inside the window's band, outside... everywhere
  wm.focus_window(window);
  check(wm.handle_event(click), "clicks are consumed under the dialog");
  check(wm.focused_window() == &window, "focus did not move");

  // ESC closes (settled ruling); after it, navigation works again.
  check(wm.handle_event(fkcpp::term::KeyEvent(term::KC::ESCAPE)),
        "ESC with the dialog open is consumed");
  check(!wm.dialog_open(), "ESC closed the dialog");
  press_key(wm, fkcpp::term::KC::CURSOR_DOWN);
  check(window.first_visible_row == 4,
        "navigation resumes once the dialog is gone");

  // The queue rule: an open while one displays QUEUES instead of
  // replacing — the displayed dialog stays the first, closing displays the
  // waiter. Both boxes ({"a"} / {"b"}): longest 1 → 7 wide, 5 tall, x=6,
  // y=2; title "First" (5 chars) centres at column 7, "Second" (6) at 6;
  // lines at the content origin (9,4).
  wm.open_dialog(fkcpp::wm::Dialog{"First", {"a"}});
  wm.open_dialog(fkcpp::wm::Dialog{"Second", {"b"}});
  check(wm.dialog_open() && wm.queued_dialogs.size() == 1,
        "the second open waits in the queue (no replacement)");
  wm.update();
  check(terminal.get_cell(7, 2).character == U'F' &&
            terminal.get_cell(9, 4).character == U'a',
        "the displayed dialog is still the first one");

  // ESC cancels the displayed one — and the waiter displays IMMEDIATELY.
  wm.handle_event(term::KeyEvent(term::KC::ESCAPE));
  check(wm.dialog_open() && wm.queued_dialogs.empty(),
        "closing the first displays the queued one at once");
  wm.update();
  check(terminal.get_cell(6, 2).character == U'S' &&
            terminal.get_cell(9, 4).character == U'b',
        "the queue-advanced dialog is the waiter");

  // FIFO order with two waiters: closes display them in turn, and the
  // job-completion shape holds — each report survives until its turn.
  wm.open_dialog(fkcpp::wm::Dialog{"Third", {"c"}});
  wm.open_dialog(fkcpp::wm::Dialog{"Fourth", {"d"}});
  check(wm.queued_dialogs.size() == 2, "both waiters queue in order");
  wm.close_dialog();
  check(wm.dialog_open(), "the first waiter displays after the second closes");
  wm.update();
  check(terminal.get_cell(7, 2).character == U'T' &&
            terminal.get_cell(9, 4).character == U'c',
        "queue order is preserved (Third before Fourth)");
  wm.close_dialog();
  wm.update();
  check(terminal.get_cell(6, 2).character == U'F',
        "the last waiter displays next");
  wm.close_dialog();
  check(!wm.dialog_open(), "closing with an empty queue is inert");

  // An empty title draws nothing — the border row stays intact through it.
  wm.open_dialog(fkcpp::wm::Dialog{"", {"x"}});
  wm.update();
  // Box: longest 1 → 7 wide, 5 tall; x=(20-7)/2=6, y=(10-5)/2=2; the title
  // row is row 2 and its middle column would carry a title — border instead.
  check(terminal.get_cell(9, 2).character == U'━',
        "an empty title leaves the top border intact");

  wm.close_dialog();
  check(!wm.dialog_open(), "close_dialog closes the slot");

  // "ESC always cancels any dialog" — even with a menu popup open
  // underneath: the grab is handle_event's FIRST branch, so the first ESC
  // kills the dialog (the popup stays locked below) and the second one
  // then closes the popup.
  wm.add_menu("File", {{"Alpha", [] {}}});
  wm.handle_event(term::KeyEvent(term::KC::ALT_F));  // popup opens
  wm.open_dialog(fkcpp::wm::Dialog{"Both", {"x"}});  // on top of it
  wm.update();
  check(terminal.get_cell(0, 1).character == U'┏',
        "the menu popup is painted while the dialog holds the slot");
  wm.handle_event(term::KeyEvent(term::KC::ESCAPE));
  check(!wm.dialog_open(),
        "ESC cancels the dialog even with a popup open underneath");
  wm.update();
  check(terminal.get_cell(0, 1).character == U'┏',
        "the popup survives the dialog's ESC (still locked below)");
  wm.handle_event(term::KeyEvent(term::KC::ESCAPE));
  wm.update();
  check(terminal.get_cell(0, 1).character != U'┏',
        "the second ESC closes the popup");
}

// ---------------------------------------------------------------------------
// The first interactive widgets: radio-choice groups (Funky's
// radio_button model). Options are individually focusable; TAB /
// SHIFT_TABULATOR cycle the focus wrapping at both ends; SPACE selects the
// focused option with an immediate write (Funky's field write); the
// focused row inverts the scheme pair; ●/○ markers (flagged emoji
// substitution). Focus initializes to the first option when a dialog
// displays, queued dialogs only on their turn.
// ---------------------------------------------------------------------------
void test_dialog_radio_widgets() {
  fkcpp::term::Terminal terminal;
  terminal.resize(30, 14);
  fkcpp::wm::WindowManager wm(terminal);

  // Content: a text line + a labelled radio group. Rows: intro (1) + label
  // (1) + two options = 4 → box = longest+6 × 4+4; the longest painted row
  // is an option with its marker prefix ("fast" → 2+4=6) → 12 wide, centred
  // x=(30-12)/2=9, y=(14-8)/2=3; content origin (12, 5).
  fkcpp::wm::Dialog choice{
      "Pick",
      {"intro", fkcpp::wm::radio_choice_group{"mode:", {"fast", "slow"}, -1}}};
  wm.open_dialog(choice);
  check(wm.dialog_open(), "a dialog with radio content opens");
  check(wm.displayed_dialog()->focused_option == 0,
        "focus initializes to the first option (Funky's create_dialog)");

  wm.update();
  check(terminal.get_cell(9, 3).character == U'┏' &&
            terminal.get_cell(20, 10).character == U'┛',
        "the mixed-content box measures rows + the marker prefix");
  check(terminal.get_cell(12, 5).character == U'i',
        "text lines still paint from the content origin");
  check(terminal.get_cell(12, 6).character == U'm' &&
            terminal.get_cell(13, 7).character == U'f',
        "the label row and the option text sit at their rows");

  // Nothing chosen yet: every option carries the hollow marker.
  check(terminal.get_cell(12, 7).character == U'○' &&
            terminal.get_cell(12, 8).character == U'○',
        "with no choice made every option is hollow");

  // Focus emphasis: the focused option's row inverts the scheme pair
  // (light = BLACK on WHITE → the focused row paints WHITE on BLACK).
  const fkcpp::term::Cell &focused_row = terminal.get_cell(12, 7);
  check(focused_row.fg_color == 0xFFFFFFu && focused_row.bg_color == 0x000000u,
        "the focused option's row inverts the scheme pair");
  const fkcpp::term::Cell &other_row = terminal.get_cell(12, 8);
  check(other_row.fg_color == 0x000000u && other_row.bg_color == 0xFFFFFFu,
        "unfocused rows keep the scheme's plain pair");

  // TAB moves the focus (and the row inversion) to the next option.
  check(wm.handle_event(term::KeyEvent(term::KC::TABULATOR)),
        "TAB is consumed by the dialog grab");
  check(wm.displayed_dialog()->focused_option == 1,
        "TAB moves the focus to the next option");
  wm.update();
  check(terminal.get_cell(12, 8).fg_color == 0xFFFFFFu &&
            terminal.get_cell(12, 7).fg_color == 0x000000u,
        "the row inversion follows the focus");

  // The cycle wraps at both ends.
  wm.handle_event(term::KeyEvent(term::KC::TABULATOR));
  check(wm.displayed_dialog()->focused_option == 0,
        "TAB wraps from the last option back to the first");
  wm.handle_event(term::KeyEvent(term::KC::SHIFT_TABULATOR));
  check(wm.displayed_dialog()->focused_option == 1,
        "SHIFT-TAB wraps backwards from the first to the last");

  // SPACE selects the focused option — an immediate write (Funky's field
  // write): the group's selected_option flips and the marker fills.
  wm.handle_event(term::KeyEvent(' '));
  const auto &chosen_group = std::get<fkcpp::wm::radio_choice_group>(
      wm.displayed_dialog()->content[1]);
  check(chosen_group.selected_option == 1,
        "SPACE writes the choice immediately (Funky's field write)");
  wm.update();
  check(terminal.get_cell(12, 8).character == U'●' &&
            terminal.get_cell(12, 7).character == U'○',
        "the chosen option shows the filled marker, the other stays hollow");

  // A second group: options cycle FLAT across groups in content order,
  // SPACE writes into the group the focus sits in, and an app-set initial
  // selection paints filled from the first display.
  wm.close_dialog();
  fkcpp::wm::Dialog two_groups{
      "Two",
      {fkcpp::wm::radio_choice_group{"speed:", {"fast", "slow"}, -1},
       fkcpp::wm::radio_choice_group{"color:", {"red", "green", "blue"}, 2}}};
  wm.open_dialog(two_groups);
  check(wm.displayed_dialog()->focused_option == 0,
        "the app-set selection does not move the initial focus");
  wm.update();
  // Box: longest option row = "green" 2+5=7 → 13 wide; rows = 2 labels + 5
  // options = 7 → 11 tall; x=(30-13)/2=8, y=(14-11)/2=1; origin (11, 3).
  // Rows: speed:(3) fast(4) slow(5) color:(6) red(7) green(8) blue(9).
  check(terminal.get_cell(11, 9).character == U'●',
        "the app's preset selection paints filled from the start");
  // Three TABs from option 0 land on flat index 3 — the second group's
  // middle option ("green", row 8): options cycle across group borders.
  for (int tab_count = 0; tab_count < 3; ++tab_count) {
    wm.handle_event(term::KeyEvent(term::KC::TABULATOR));
  }
  check(wm.displayed_dialog()->focused_option == 3,
        "the focus cycles flat across groups in content order");
  wm.update();
  check(terminal.get_cell(11, 8).fg_color == 0xFFFFFFu,
        "the focused row of the second group inverts too");
  wm.handle_event(term::KeyEvent(' '));
  const auto &second_group = std::get<fkcpp::wm::radio_choice_group>(
      wm.displayed_dialog()->content[1]);
  check(second_group.selected_option == 1,
        "SPACE writes into the group the focused option belongs to");

  // Focus initializes when a QUEUED dialog's turn comes — the waiter
  // starts unfocused and focused only once displayed. (two_groups is
  // still displayed here, so the open below queues.)
  fkcpp::wm::Dialog waiter{
      "Wait", {fkcpp::wm::radio_choice_group{"q:", {"a", "b"}, -1}}};
  wm.open_dialog(waiter);  // queues behind the displayed two_groups
  check(wm.queued_dialogs.size() == 1, "the second dialog waits");
  wm.close_dialog();  // displays the waiter
  check(wm.displayed_dialog()->focused_option == 0,
        "the queue-advanced dialog's focus initializes on display");

  // A dialog without options: the focus stays -1 and TAB/SPACE are inert
  // (no crash, no write) — everything stays swallowed by the grab.
  wm.close_dialog();
  wm.open_dialog(fkcpp::wm::Dialog{"Plain", {"just text"}});
  check(wm.displayed_dialog()->focused_option == -1,
        "a dialog without options carries no focus");
  wm.handle_event(term::KeyEvent(term::KC::TABULATOR));
  wm.handle_event(term::KeyEvent(' '));
  check(wm.displayed_dialog()->focused_option == -1 && wm.dialog_open(),
        "TAB and SPACE are inert on an option-less dialog");
  wm.close_dialog();

  // Departure restoration: a closed dialog's cells clear back to
  // the canvas defaults — no residue over the bands beneath. The "Plain"
  // box (longest "just text" = 9 → 15 wide, 5 tall) sits at x=7, y=4; its
  // content row 6 carried 'j' while open.
  wm.open_dialog(fkcpp::wm::Dialog{"Plain", {"just text"}});
  wm.update();
  check(terminal.get_cell(10, 6).character == U'j',
        "the dialog's text paints while it displays");
  wm.close_dialog();
  wm.update();
  check(terminal.get_cell(10, 6).character != U'j',
        "closing the dialog clears its footprint — no residue");
}

// ---------------------------------------------------------------------------
// Dialog mouse routing (Funky's handle_mouse_click dialog branch):
// a press on an option row focuses AND selects it (the click IS the SPACE
// handler); text rows, labels, box chrome, outside-box clicks and releases
// do nothing — every mouse event stays consumed by the modal grab.
// ---------------------------------------------------------------------------
void test_dialog_mouse_clicks() {
  fkcpp::term::Terminal terminal;
  terminal.resize(30, 14);
  fkcpp::wm::WindowManager wm(terminal);

  // Geometry as in the radio test: box x=9 y=3 w=12 h=8, origin (12,5),
  // rows intro(5) mode:(6) fast(7) slow(8). Wire coordinates are 1-based.
  fkcpp::wm::Dialog choice{
      "Pick",
      {"intro", fkcpp::wm::radio_choice_group{"mode:", {"fast", "slow"}, -1}}};
  wm.open_dialog(choice);

  // A press on the "slow" row (0-based col 13, row 8 → wire 14,9).
  fkcpp::term::MouseEvent press_on_slow;
  press_on_slow.x = 14;
  press_on_slow.y = 9;
  check(wm.handle_event(press_on_slow), "the click is consumed");
  check(wm.displayed_dialog()->focused_option == 1,
        "the click moves the focus to the clicked option");
  const auto &clicked_group = std::get<fkcpp::wm::radio_choice_group>(
      wm.displayed_dialog()->content[1]);
  check(clicked_group.selected_option == 1,
        "the click selects the clicked option (immediate write)");
  wm.update();
  check(terminal.get_cell(12, 8).character == U'●' &&
            terminal.get_cell(12, 7).character == U'○',
        "the clicked option paints filled, the other stays hollow");

  // The click's focus is real: TAB continues from the clicked option.
  wm.handle_event(term::KeyEvent(term::KC::TABULATOR));
  check(wm.displayed_dialog()->focused_option == 0,
        "TAB after a click continues from the clicked option (wrap)");

  // Non-widget rows and chrome do nothing — focus and selection stay.
  const int focus_before = wm.displayed_dialog()->focused_option;
  fkcpp::term::MouseEvent press_on_text;
  press_on_text.x = 13;  // 0-based col 12, row 5 → the "intro" line
  press_on_text.y = 6;
  wm.handle_event(press_on_text);
  fkcpp::term::MouseEvent press_on_label;
  press_on_label.x = 13;  // 0-based col 12, row 6 → the "mode:" label
  press_on_label.y = 7;
  wm.handle_event(press_on_label);
  fkcpp::term::MouseEvent press_on_border;
  press_on_border.x = 10;  // 0-based col 9, row 3 → the top border
  press_on_border.y = 4;
  wm.handle_event(press_on_border);
  check(wm.displayed_dialog()->focused_option == focus_before &&
            std::get<fkcpp::wm::radio_choice_group>(
                wm.displayed_dialog()->content[1])
                    .selected_option == 1,
        "text rows, labels and the border are not widgets — nothing changes");

  // Outside the box: swallowed no-op.
  fkcpp::term::MouseEvent press_outside;
  press_outside.x = 1;  // 0-based (0,0) — far from the centred box
  press_outside.y = 1;
  check(wm.handle_event(press_outside),
        "an outside-box click is still consumed (modal lock)");
  check(wm.displayed_dialog()->focused_option == focus_before,
        "the outside click changed nothing");

  // A release on an option row does not act — only presses select.
  fkcpp::term::MouseEvent release_on_fast;
  release_on_fast.x = 13;  // 0-based col 12, row 7 → the "fast" row
  release_on_fast.y = 8;
  release_on_fast.released = true;
  wm.handle_event(release_on_fast);
  check(
      std::get<fkcpp::wm::radio_choice_group>(wm.displayed_dialog()->content[1])
              .selected_option == 1,
      "a release on an option row does not select");

  // The click walk tracks group offsets: a press on the second group's
  // option writes into THAT group, leaving the first untouched.
  wm.close_dialog();
  fkcpp::wm::Dialog two_groups{
      "Two",
      {fkcpp::wm::radio_choice_group{"speed:", {"fast", "slow"}, -1},
       fkcpp::wm::radio_choice_group{"color:", {"red", "green", "blue"}, -1}}};
  wm.open_dialog(two_groups);
  // Rows: speed:(3) fast(4) slow(5) color:(6) red(7) green(8) blue(9);
  // box x=8 y=1 → wire = 0-based + 1. Press "green" (0-based col 12,
  // row 8 → wire 13,9).
  fkcpp::term::MouseEvent press_green;
  press_green.x = 13;
  press_green.y = 9;
  wm.handle_event(press_green);
  const auto &speed_group = std::get<fkcpp::wm::radio_choice_group>(
      wm.displayed_dialog()->content[0]);
  const auto &color_group = std::get<fkcpp::wm::radio_choice_group>(
      wm.displayed_dialog()->content[1]);
  check(speed_group.selected_option == -1 && color_group.selected_option == 1,
        "the click writes into the group whose option row was hit");
  check(wm.displayed_dialog()->focused_option == 3,
        "the focus lands on the clicked option's flat index");

  wm.close_dialog();
}

// ---------------------------------------------------------------------------
// Menu mouse routing (Funky's handle_mouse_click menu branch):
// bar-row title clicks open/toggle/switch popups (gaps consume), item-row
// clicks close + fire, inside-but-off-item consumes with the popup open,
// outside-popup clicks close AND fall through to the window hit-test,
// releases are never menu business.
// ---------------------------------------------------------------------------
void test_menu_mouse_clicks() {
  fkcpp::term::Terminal terminal;
  terminal.resize(30, 14);
  fkcpp::wm::WindowManager wm(terminal);

  int alpha_fired = 0;
  int beta_fired = 0;
  int gamma_fired = 0;
  std::vector<fkcpp::wm::MenuItem> file_items = {
      {"Alpha", [&alpha_fired] { ++alpha_fired; }},
      {"Beta", [&beta_fired] { ++beta_fired; }},
  };
  std::vector<fkcpp::wm::MenuItem> edit_items = {
      {"Gamma", [&gamma_fired] { ++gamma_fired; }},
  };
  wm.add_menu("File", file_items);
  wm.add_menu("Edit", edit_items);
  fkcpp::wm::Window &first = wm.create_window("First");
  fkcpp::wm::Window &second = wm.create_window("Second");

  // Real geometry (band-stack layout, no hand-assigned values): "File" sits at
  // bar column 0, "Edit" after its width + the separating blank (5). The
  // File popup spans columns 0-8 (widest label "Alpha" + 4), rows 1-4,
  // with Alpha on row 2 and Beta on row 3; the Edit popup starts at
  // column 5 with Gamma on row 2. Wire coordinates are 1-based.
  fkcpp::term::MouseEvent click;

  // A title-span press opens the popup.
  click.x = 2;  // column 1 → inside "File" (columns 0-3)
  click.y = 1;  // row 0 → the bar row
  check(wm.handle_event(click), "a bar-title click is consumed");
  wm.update();
  check(terminal.get_cell(2, 2).character == U'A',
        "the title click opens the popup (Alpha painted)");

  // A gap press on the bar row consumes without opening anything — and
  // with a popup open it leaves that popup alone (Funky's parity).
  click.x = 5;  // column 4 → the blank between the titles
  check(wm.handle_event(click), "a bar-gap click is consumed");
  wm.update();
  check(terminal.get_cell(2, 2).character == U'A',
        "the gap click leaves the open popup alone");

  // Another menu's title SWITCHES the popup.
  click.x = 7;  // column 6 → inside "Edit" (columns 5-8)
  wm.handle_event(click);
  wm.update();
  check(terminal.get_cell(7, 2).character == U'G' &&
            terminal.get_cell(2, 2).character != U'A',
        "the title click switches to the other menu's popup");

  // The open menu's own title TOGGLES it closed.
  click.x = 7;
  wm.handle_event(click);
  wm.update();
  check(terminal.get_cell(7, 2).character != U'G',
        "clicking the open menu's title closes its popup");

  // Reopen File, then an item-row press fires that item and closes
  // (close BEFORE callback — the keyboard path's rule; the fire count
  // proves the callback ran).
  click.x = 2;
  click.y = 1;  // row 0 → the "File" title span again
  wm.handle_event(click);
  wm.update();
  check(terminal.get_cell(2, 2).character == U'A', "File reopened");
  click.y = 4;  // row 3 → Beta's item row
  wm.handle_event(click);
  check(beta_fired == 1 && alpha_fired == 0,
        "the item click fires exactly that item");
  wm.update();
  check(terminal.get_cell(2, 3).character != U'B',
        "the item click closed the popup");

  // Inside the popup but off an item row (the bottom border): consumed,
  // the popup stays open.
  click.x = 2;
  click.y = 1;  // reopen File via its title
  wm.handle_event(click);
  wm.update();
  check(terminal.get_cell(2, 2).character == U'A', "File reopened again");
  click.y = 5;  // row 4 → the popup's bottom border row (box rows 1-4)
  check(wm.handle_event(click), "an off-item press inside is consumed");
  wm.update();
  check(terminal.get_cell(2, 2).character == U'A',
        "the off-item press leaves the popup open");

  // OUTSIDE-popup: one click closes the popup AND falls through to the
  // window hit-test — `second` takes focus from below.
  wm.focus_window(first);
  click.x = 20;            // column 19 → outside the popup (columns 0-8)
  click.y = second.y + 1;  // a row inside `second`'s band
  check(wm.handle_event(click), "the outside click reaches a window");
  check(wm.focused_window() == &second,
        "the outside-popup click falls through to the window hit-test");
  wm.update();
  check(terminal.get_cell(2, 2).character != U'A',
        "the outside click closed the popup");

  // Releases are never menu business: a release on a title span neither
  // opens nor closes anything.
  fkcpp::term::MouseEvent release;
  release.x = 2;
  release.y = 1;
  release.released = true;
  wm.handle_event(release);
  wm.update();
  check(terminal.get_cell(2, 2).character != U'A',
        "a release on the bar does not open a popup");
  check(gamma_fired == 0, "no item fired that was never clicked");

  // A press with no menu bar is never menu business — covered by the
  // click-to-focus suite; here only the bar-exists shapes matter.
}

// ---------------------------------------------------------------------------
// Title-bar buttons (Funky's SHRINK/ENLARGE/CLOSE): painted right-
// aligned on the title row only with mouse reporting enabled (do_show_mouse_ui
// parity), the set derived from the size state, clicks run the actions
// without changing focus, a title-row miss focuses, CLOSE closes directly.
// ---------------------------------------------------------------------------
void test_title_bar_buttons() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 10);
  fkcpp::wm::WindowManager wm(terminal);

  // The paint gate: without mouse reporting no buttons draw (Funky's
  // do_show_mouse_ui = reporting != DISABLED).
  fkcpp::wm::Window &window = wm.create_window("W");
  wm.update();
  check(terminal.get_cell(12, 0).character != U'\uff0b' &&
            terminal.get_cell(18, 0).character != U'\uff38',
        "with reporting disabled no buttons paint");

  // Reporting on (settled 2026-12-31, revised): the icon run is
  // RIGHT-ALIGNED at the band's right edge with a width dynamic in the
  // button count — n buttons span 3n-1 cells, the final glyph's cell ON
  // the last column. Fullwidth glyphs at a 3-column slot stride:
  // \uff0b at 12, \uff0d at 15, \uff38 at 18.
  terminal.mouse_reporting = fkcpp::term::mouse_reporting_mode::CLICKS;
  wm.update();
  check(terminal.get_cell(0, 0).character == U'W',
        "the title still draws from the window's x");
  check(terminal.get_cell(12, 0).character == U'\uff0b' &&
            terminal.get_cell(15, 0).character == U'\uff0d' &&
            terminal.get_cell(18, 0).character == U'\uff38',
        "the fullwidth icon run is right-aligned at the band edge");

  // The set follows the size state (Funky's $update_windows): minimized →
  // enlarge+close, maximized → shrink+close, and back to all three. The
  // button area's width is dynamic: a two-button set narrows and stays
  // right-aligned — run starts at 15, ＋/－ at 15-16, Ｘ at 18-19.
  wm.shrink(window);
  wm.update();
  check(terminal.get_cell(12, 0).character != U'\uff0b' &&
            terminal.get_cell(15, 0).character == U'\uff0b' &&
            terminal.get_cell(18, 0).character == U'\uff38',
        "a minimized window shows enlarge+close");
  wm.enlarge(window);  // restores normal...
  wm.enlarge(window);  // ...then maximizes from normal
  wm.update();
  check(terminal.get_cell(15, 0).character == U'\uff0d' &&
            terminal.get_cell(18, 0).character == U'\uff38',
        "a maximized window shows shrink+close");
  wm.shrink(window);   // minimized again...
  wm.enlarge(window);  // ...restore to normal
  wm.update();
  check(terminal.get_cell(12, 0).character == U'\uff0b' &&
            terminal.get_cell(15, 0).character == U'\uff0d' &&
            terminal.get_cell(18, 0).character == U'\uff38',
        "the full set returns once the window is normal again");

  // Clicks on two stacked bands (close W first so First/Second split the
  // canvas 5/5: rows 0-4 and 5-9; First's glyphs sit at 12/15/18 row 0).
  wm.close_window(window);
  fkcpp::wm::Window &first = wm.create_window("First");
  fkcpp::wm::Window &second = wm.create_window("Second");
  check(first.y == 0 && first.height == 5 && second.y == 5,
        "the two bands stack for the button tests");
  wm.focus_window(second);

  fkcpp::term::MouseEvent press;
  press.x = 16;  // column 15 — First's '\uff0d' slot (row 0 → wire y 1)
  press.y = 1;
  check(wm.handle_event(press), "a button press is consumed");
  check(first.size_state == fkcpp::wm::window_size_state::MINIMIZED,
        "the shrink button minimizes the window");
  check(wm.focused_window() == &second,
        "a button press does not change focus (Funky parity)");

  // The minimized window's set moved: '+' now sits at column 15.
  wm.handle_event(press);
  check(first.size_state == fkcpp::wm::window_size_state::NORMAL,
        "the enlarge button on a minimized window restores it");

  // A separator-column press hits no glyph \u2192 focuses the window (parity).
  press.x = 15;  // column 14 — the separator between '\uff0b' and '\uff0d'
  wm.handle_event(press);
  check(wm.focused_window() == &first, "a title-row miss focuses the window");

  // A content press still focuses (the behaviour with reporting on, before the
  // button routing).
  press.x = 6;  // column 5
  press.y = 8;  // row 7 \u2192 Second's band
  wm.handle_event(press);
  check(wm.focused_window() == &second, "a content press focuses as before");

  // CLOSE closes directly (flagged deviation from Funky's KEY_PRESS
  // delegation): closing the FOCUSED window moves focus to its successor —
  // the proof that the window is really gone.
  wm.focus_window(first);
  press.x = 19;  // column 18 — First's '\uff38'
  press.y = 1;
  check(wm.handle_event(press), "the close press is consumed");
  check(wm.focused_window() == &second,
        "CLOSE closed the focused window (focus fell to its successor)");

  // A release anywhere passes through untouched — never a button action.
  fkcpp::term::MouseEvent release;
  release.x = 6;
  release.y = 8;  // row 7 \u2192 Second's band (the only window left)
  release.released = true;
  check(!wm.handle_event(release), "a release passes through");
  check(wm.focused_window() == &second, "the release changed nothing");
}

// ---------------------------------------------------------------------------
// Window closure: the dying band clears (no title residue
// when nothing covers it) and the app's on_close notification fires after
// the erase, once pointers dangle by design.
// ---------------------------------------------------------------------------
void test_window_close_notification() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 5);
  fkcpp::wm::WindowManager wm(terminal);

  int close_notifications = 0;
  fkcpp::wm::Window &window = wm.create_window("Doomed");
  window.on_close = [&close_notifications] { ++close_notifications; };
  wm.update();
  check(terminal.get_cell(0, 0).character == U'D',
        "the title bar paints while the window lives");

  wm.close_window(window);
  check(close_notifications == 1, "closing fires on_close exactly once");
  wm.update();
  const fkcpp::term::Cell &cleared = terminal.get_cell(0, 0);
  check(cleared.character == U' ' && cleared.fg_color == 0x000000u &&
            cleared.bg_color == 0xFFFFFFu,
        "the dying band clears to clean slate — no title residue");

  // A successor still paints over the freed rows (the pre-existing
  // close+replace contract), and a window without a notification closes
  // silently — neither regresses.
  fkcpp::wm::Window &second = wm.create_window("Second");
  second.on_close = nullptr;
  wm.update();
  check(terminal.get_cell(0, 0).character == U'S',
        "a replacement window owns the title row after the close");
  wm.close_window(second);
  check(close_notifications == 1, "a window without on_close closes silently");
}

// ---------------------------------------------------------------------------
// Push buttons in dialog content (Funky's push_button): the centred
// " label " row, focusable widgets inside the TAB cycle, activation by
// SPACE/ENTER/shortcut closing the dialog and firing the callback (close
// BEFORE the callback — the menu path's rule).
// ---------------------------------------------------------------------------
void test_dialog_push_buttons() {
  fkcpp::term::Terminal terminal;
  terminal.resize(40, 16);
  fkcpp::wm::WindowManager wm(terminal);

  int ok_fired = 0;
  int cancel_fired = 0;
  const fkcpp::wm::Dialog confirm{
      "Confirm",
      {"Really quit?",
       std::vector<fkcpp::wm::dialog_push_button>{
           {"Ok", 'o', [&ok_fired] { ++ok_fired; }},
           {"Cancel", 'c', [&cancel_fired] { ++cancel_fired; }}}}};
  wm.open_dialog(confirm);

  // Geometry: rows = text(1) + button row(1) → height 6; the button row's
  // extent (" Ok "=4, gap 2, " Cancel "=8 → 14) beats "Really quit?" (12) →
  // width 20. On 40x16: x=(40-20)/2=10, y=(16-6)/2=5; content origin (13,7);
  // the row centres at 10+(20-14)/2=13 → " Ok " cols 13-16, " Cancel " 19-26.
  wm.update();
  check(terminal.get_cell(10, 5).character == U'┏' &&
            terminal.get_cell(29, 10).character == U'┛',
        "the box measures the text row plus the button-row extent");
  check(terminal.get_cell(13, 7).character == U'R',
        "text lines still draw from the content origin");
  check(terminal.get_cell(14, 8).character == U'O' &&
            terminal.get_cell(20, 8).character == U'C',
        "the button row paints centred with the space-text-space padding");

  // Focus initializes to the first widget — here the Ok button (no radio
  // options in the content).
  check(wm.displayed_dialog()->focused_option == 0,
        "focus initializes to the first button");

  // ENTER activates the focused button: closes and fires exactly Ok.
  check(wm.handle_event(term::KeyEvent(term::KC::RETURN)),
        "ENTER is consumed by the dialog grab");
  check(!wm.dialog_open() && ok_fired == 1 && cancel_fired == 0,
        "ENTER on the focused Ok closes and fires exactly that callback");

  // The shortcut route: 'c' fires Cancel from ANY focus state (Funky's
  // get_rectangle_by_key runs ahead of the focused-widget dispatch).
  wm.open_dialog(confirm);
  wm.handle_event(term::KeyEvent(term::KC::TABULATOR));  // focus → Cancel
  check(wm.displayed_dialog()->focused_option == 1,
        "TAB moves between the buttons");
  check(wm.handle_event(term::KeyEvent(U'x')),
        "a non-matching letter stays dialog business (consumed)");
  check(wm.dialog_open(), "the non-matching letter changed nothing");
  wm.handle_event(term::KeyEvent(U'o'));  // Ok's letter, focus on Cancel
  check(!wm.dialog_open() && ok_fired == 2,
        "the shortcut fires its button regardless of focus");

  // SPACE on the focused button closes; an EMPTY callback just closes (the
  // About shape). Geometry here: row width = " One "(5)+2+" Two "(5) = 12 →
  // box 18 wide at x=11, y=(16-5)/2=5; the row centres at 14 → " Two " at
  // cols 20-24; the focused button's cells invert.
  int one_fired = 0;
  fkcpp::wm::Dialog pair{"Pair",
                         {std::vector<fkcpp::wm::dialog_push_button>{
                             {"One", '\0', [&one_fired] { ++one_fired; }},
                             {"Two", '\0', nullptr}}}};
  wm.open_dialog(pair);
  wm.handle_event(term::KeyEvent(term::KC::TABULATOR));  // focus → Two
  wm.update();
  const fkcpp::term::Cell &focused_cell = terminal.get_cell(21, 7);
  check(
      focused_cell.fg_color == 0xFFFFFFu && focused_cell.bg_color == 0x000000u,
      "the focused button inverts the scheme pair over its cells");
  check(wm.handle_event(term::KeyEvent(' ')),
        "SPACE on the focused button is consumed");
  check(!wm.dialog_open() && one_fired == 0,
        "SPACE fires the focused button (Two — empty callback, just closes)"
        " and leaves the other untouched");
}

// ---------------------------------------------------------------------------
void test_scrollbar_necessity() {
  // The bars appear only when the content demands them in the FINAL
  // viewport (settled 2026-12-25) — Funky's $maybe_add_scrollbars order:
  // judge horizontal at full width, reserve its row, judge vertical against
  // the reserved height, reserve its columns, re-judge horizontal against
  // what the vertical bar left (window_manager.fky:1071-1104). Every case
  // closes its window afterwards: bands SHARE the leaf's rows, so a case
  // only sees the full 40x12 geometry while it is alone in the stack.
  fkcpp::term::Terminal terminal;
  terminal.resize(40, 12);
  fkcpp::wm::WindowManager wm(terminal);

  // Content fitting the band (39 of 40 columns, 11 of 11 rows): no bars.
  fkcpp::wm::Window &fits = wm.create_window("fits");
  fits.content_width = 39;
  fits.content_height = 11;
  wm.update();
  check(!fits.needs_a_horizontal_scrollbar && !fits.needs_a_vertical_scrollbar,
        "content fitting the band shows no bars");
  wm.close_window(fits);

  // Vertical overflow only: the vertical bar alone. Its 2 reserved columns
  // leave a 38-column viewport and the content fits THAT (38) — the
  // reservation summons nothing (settled 2026-12-25's pin).
  fkcpp::wm::Window &tall = wm.create_window("tall");
  tall.content_width = 38;
  tall.content_height = 30;
  wm.update();
  check(!tall.needs_a_horizontal_scrollbar && tall.needs_a_vertical_scrollbar,
        "vertical overflow shows the vertical bar only — the reservation "
        "summons nothing");
  wm.close_window(tall);

  // Horizontal overflow only: the horizontal bar alone. Its reserved row
  // shrinks the band to 10, so the content height must fit THAT (10 rows)
  // to keep the vertical bar inert — the two reservations are judged in
  // Funky's order, each against what the previous one left.
  fkcpp::wm::Window &wide = wm.create_window("wide");
  wide.content_width = 60;
  wide.content_height = 10;
  wm.update();
  check(wide.needs_a_horizontal_scrollbar && !wide.needs_a_vertical_scrollbar,
        "horizontal overflow shows the horizontal bar only");
  wm.close_window(wide);

  // Both directions overflow: both bars.
  fkcpp::wm::Window &big = wm.create_window("big");
  big.content_width = 60;
  big.content_height = 30;
  wm.update();
  check(big.needs_a_horizontal_scrollbar && big.needs_a_vertical_scrollbar,
        "overflow in both directions shows both bars");
  wm.close_window(big);

  // The re-judge (Funky line 1094): content exactly as wide as the window
  // fits at full width, but with the vertical bar's 2 columns gone it
  // overflows the FINAL viewport — that overflow is real (the last columns
  // are unreachable without scrolling), so the horizontal bar is
  // content-demanded and shows. Content in (W-2, W] with a vertical bar
  // lands here; at or below W-2 it does not (the "tall" case above).
  fkcpp::wm::Window &edge = wm.create_window("edge");
  edge.content_width = 40;
  edge.content_height = 30;
  wm.update();
  check(edge.needs_a_horizontal_scrollbar && edge.needs_a_vertical_scrollbar,
        "overflow appearing only after the vertical reservation is real in "
        "the final viewport — both bars show");
  wm.close_window(edge);

  // Opt-out (Funky's create_window options): declining the VERTICAL bar
  // suppresses it — 30-row content overflows, but the window said no.
  fkcpp::wm::Window &opted = wm.create_window("opted");
  opted.content_width = 38;
  opted.content_height = 30;
  opted.has_a_vertical_scrollbar = false;
  wm.update();
  check(!opted.needs_a_vertical_scrollbar,
        "has_a_vertical_scrollbar = false opts the bar out");
  wm.close_window(opted);

  // The horizontal opt-out has a Funky QUIRK, transcribed as-is and
  // flagged: the line-1094 re-judge does NOT consult the option, so wide
  // content summons the bar even with has_a_horizontal_scrollbar = false
  // (the initial judge at line 1084 honours it; the re-judge overrides).
  fkcpp::wm::Window &opted_wide = wm.create_window("opted_wide");
  opted_wide.content_width = 60;
  opted_wide.content_height = 5;
  opted_wide.has_a_horizontal_scrollbar = false;
  wm.update();
  check(opted_wide.needs_a_horizontal_scrollbar,
        "Funky quirk kept: the re-judge ignores the horizontal opt-out");
  wm.close_window(opted_wide);

  // The cursor standing beyond the content extends the demanded extent
  // (Funky lines 1079-1082): fitting content + a cursor past the right
  // edge demands the horizontal bar.
  fkcpp::wm::Window &cursor_wide = wm.create_window("cursor_wide");
  cursor_wide.content_width = 30;
  cursor_wide.content_height = 5;
  cursor_wide.cursor_column = 45;
  wm.update();
  check(cursor_wide.needs_a_horizontal_scrollbar,
        "a cursor beyond the content extends the extent — the bar follows");
  wm.close_window(cursor_wide);

  // Offset clamps (Funky lines 1099-1102): an offset past the content end
  // is pulled back to the last full band position — computed against the
  // RESERVED viewport here (both bars show for this extent: 50 > 40 arms
  // the horizontal, then 25 > 10 the vertical), so the stops are 50-38+1
  // and 25-10+1. A smaller offset survives untouched (move_end's no-floor
  // quirk keeps working through the min()).
  fkcpp::wm::Window &clamped = wm.create_window("clamped");
  clamped.content_width = 50;
  clamped.content_height = 25;
  clamped.first_visible_column = 48;
  clamped.first_visible_row = 20;
  wm.update();
  check(clamped.first_visible_column == 13 && clamped.first_visible_row == 16,
        "offsets past the content end clamp to the last full band position");
  wm.close_window(clamped);

  // The reserved viewport drives the move bounds — observed through the
  // PUBLIC surface (END's stop), not a mirror of an internal reader: with
  // no vertical bar END stops at 50-40+1; once the extent overflows
  // vertically and the bar arms, the same END stops at 50-38+1 (Funky
  // reads content_width_of, the reserved viewport).
  fkcpp::wm::Window &bounded = wm.create_window("bounded");
  bounded.content_width = 50;
  bounded.content_height = 5;  // height fits: no vertical bar yet
  wm.update();
  press_key(wm, fkcpp::term::KC::END);
  check(
      bounded.first_visible_column == 11 && !bounded.needs_a_vertical_scrollbar,
      "without the vertical bar END stops at content end minus full width");
  bounded.content_height = 30;  // now it overflows vertically
  wm.update();                  // the pass re-derives: the bar arms
  check(bounded.needs_a_vertical_scrollbar, "the extent change arms the bar");
  press_key(wm, fkcpp::term::KC::HOME);
  press_key(wm, fkcpp::term::KC::END);
  check(bounded.first_visible_column == 13,
        "with the bar END stops two columns earlier (the reserved viewport)");
  wm.close_window(bounded);
}

// ---------------------------------------------------------------------------
void test_scrollbar_painting() {
  // Cell-level pins of the C7b chrome: the bar strips paint in the
  // reserved edges (Funky's $draw_scrollbars geometry), the knob lands
  // where the transcribed sub-cell formula puts it, and the both-bars
  // corner clears WHITE. Expectations are hand-computed from Funky's
  // arithmetic (window_manager.fky:1133-1232) — the same numbers the
  // implementation transcribes.
  fkcpp::term::Terminal terminal;
  terminal.resize(40, 12);
  fkcpp::wm::WindowManager wm(terminal);

  constexpr uint32_t KNOB = 0xB0B0B0;   // Funky's BUTTON_COLOUR
  constexpr uint32_t TRACK = 0xE0E0E0;  // Funky's VERY_LIGHT_GREY

  // Vertical bar only: 50-row content in an 11-row band, 30 columns fit.
  // Viewport stays 40 wide; the bar takes columns 38-39, rows 1-11.
  // Knob: slider_size = max(8, 8*11*11/50) = 19 sub-units at pos 1 →
  // top=0, bottom=19 → body rows 1-2 in KNOB; the partial row 3 carries
  // blocks(19%8=3) — Funky's 1-based list makes index 3 the BOTTOM-anchored
  // 5/8 glyph (▅: the track showing below the knob edge), TRACK colour on
  // KNOB; rows 4+ track.
  fkcpp::wm::Window &vertical = wm.create_window("vertical");
  vertical.content_width = 30;
  vertical.content_height = 50;
  wm.update();
  check(vertical.needs_a_vertical_scrollbar &&
            !vertical.needs_a_horizontal_scrollbar,
        "the scenario arms the vertical bar only");
  check(terminal.get_cell(38, 1).bg_color == KNOB &&
            terminal.get_cell(39, 2).bg_color == KNOB,
        "the knob body paints in BUTTON_COLOUR at the scroll top");
  check(terminal.get_cell(38, 3).character == U'\u2585' &&
            terminal.get_cell(38, 3).fg_color == TRACK &&
            terminal.get_cell(38, 3).bg_color == KNOB,
        "the knob's bottom edge is the partial glyph, track-on-knob");
  check(terminal.get_cell(38, 4).bg_color == TRACK &&
            terminal.get_cell(39, 11).bg_color == TRACK,
        "the rest of the bar is the VERY_LIGHT_GREY track");
  check(terminal.get_cell(37, 5).bg_color != KNOB &&
            terminal.get_cell(37, 5).bg_color != TRACK,
        "the bar stays inside its reserved columns (viewport untouched)");
  wm.close_window(vertical);

  // Horizontal bar only: 60-column content, 10-row band. Knob:
  // slider_size = max(8, 8*40*40/60) = 213 sub-units at pos 1 →
  // left=0, right=213 → body columns 0-25 in KNOB, partial column 26
  // carries the left-anchored 5/8 glyph (▋) in KNOB on TRACK.
  fkcpp::wm::Window &horizontal = wm.create_window("horizontal");
  horizontal.content_width = 60;
  horizontal.content_height = 10;
  wm.update();
  check(horizontal.needs_a_horizontal_scrollbar &&
            !horizontal.needs_a_vertical_scrollbar,
        "the scenario arms the horizontal bar only");
  check(terminal.get_cell(0, 11).bg_color == KNOB &&
            terminal.get_cell(25, 11).bg_color == KNOB,
        "the knob body paints along the reserved bottom row");
  check(terminal.get_cell(26, 11).character == U'\u258B' &&
            terminal.get_cell(26, 11).fg_color == KNOB &&
            terminal.get_cell(26, 11).bg_color == TRACK,
        "the knob's right edge is the 5/8 partial glyph, knob-on-track");
  check(terminal.get_cell(30, 11).bg_color == TRACK,
        "the rest of the row is track");
  wm.close_window(horizontal);

  // Both bars: the corner where they meet clears WHITE (Funky's
  // set_clear_colour WHITE + clear, lines 754-757) — and the knob moves
  // with the scroll offset. The horizontal bar reserves a row, so the
  // vertical viewport is 10: slider_size = max(8, 8*10*10/50) = 16;
  // pos 20 → t = round(19*64/40) = 30 → top=30, bottom=46 → top partial
  // row at 1+30/8 = 4, body row 5, bottom partial row at 1+46/8 = 6,
  // track from row 7.
  fkcpp::wm::Window &both = wm.create_window("both");
  both.content_width = 60;
  both.content_height = 50;
  both.first_visible_row = 20;
  wm.update();
  check(both.needs_a_horizontal_scrollbar && both.needs_a_vertical_scrollbar,
        "the scenario arms both bars");
  check(terminal.get_cell(38, 4).character == U'\u2582' &&
            terminal.get_cell(38, 4).fg_color == KNOB,
        "the knob's top edge is the partial glyph at the scrolled position");
  check(terminal.get_cell(38, 5).bg_color == KNOB &&
            terminal.get_cell(38, 5).character == U' ',
        "the knob body sits one row lower (scroll offset moved it)");
  check(terminal.get_cell(38, 1).bg_color == TRACK,
        "above the knob the bar is track");
  check(terminal.get_cell(38, 11).bg_color == 0xFFFFFF,
        "the both-bars corner clears WHITE");
  wm.close_window(both);

  // A minimized window has no viewport — no bars even with overflowing
  // content (Funky's draw walk skips the collapsed band's contents).
  fkcpp::wm::Window &mini = wm.create_window("mini");
  mini.content_width = 60;
  mini.content_height = 50;
  wm.shrink(mini);
  wm.update();
  check(terminal.get_cell(38, 1).bg_color != KNOB &&
            terminal.get_cell(38, 1).bg_color != TRACK,
        "a minimized window paints no scrollbar");
  wm.close_window(mini);
}

// ---------------------------------------------------------------------------
void test_scrollbar_click_to_scroll() {
  // Click-to-scroll on the bars (Funky's handle_windows cond arms,
  // window_manager.fky:2352-2434): a press on a bar's strip jumps the
  // scroll proportionally — plain windows set first_visible, cursor
  // windows move the CURSOR. Wire coordinates are 1-based; the handler
  // converts once (the title-button test's pattern). Expectations are
  // hand-computed from Funky's verbatim formulas:
  //   offset = round(rel * (extent - track) / (track - 1)) + 1
  //   cursor = round(rel * extent / (track - 1)) + 1
  fkcpp::term::Terminal terminal;
  terminal.resize(40, 12);
  fkcpp::wm::WindowManager wm(terminal);

  // Vertical bar only: 50-row content, 30 columns fit → track = the
  // strip's 11 rows (window.height - 1, no horizontal bar).
  fkcpp::wm::Window &vertical = wm.create_window("vertical");
  vertical.content_width = 30;
  vertical.content_height = 50;
  wm.update();  // arms the bar
  check(vertical.needs_a_vertical_scrollbar &&
            !vertical.needs_a_horizontal_scrollbar,
        "the scenario arms the vertical bar only");

  // Top of the track (canvas row 1 → wire y 2, strip column 38 → wire x
  // 39): rel 0 → fvr = round(0*39/10)+1 = 1.
  fkcpp::term::MouseEvent top_click;
  top_click.x = 39;
  top_click.y = 2;
  check(wm.handle_event(top_click), "a bar-strip press is consumed");
  check(vertical.first_visible_row == 1, "the track top scrolls to row 1");

  // Mid track (canvas row 6 → rel 5): round(5*39/10)+1 = round(19.5)+1
  // = 21 (C round — away from zero, the runtime's semantics).
  fkcpp::term::MouseEvent mid_click;
  mid_click.x = 39;
  mid_click.y = 7;
  wm.handle_event(mid_click);
  check(vertical.first_visible_row == 21,
        "the track middle jumps proportionally (round-half-up)");

  // Bottom of the track (canvas row 11 → rel 10): round(10*39/10)+1 = 40
  // = the last full band position (50-11+1).
  fkcpp::term::MouseEvent bottom_click;
  bottom_click.x = 39;  // canvas column 38 — the strip's first column
  bottom_click.y = 12;
  wm.handle_event(bottom_click);
  check(vertical.first_visible_row == 40,
        "the track bottom reaches the last full band position");

  // A press off the strip (content area) focuses without scrolling.
  vertical.first_visible_row = 5;
  fkcpp::term::MouseEvent content_click;
  content_click.x = 6;
  content_click.y = 6;
  check(wm.handle_event(content_click), "a content press is consumed");
  check(vertical.first_visible_row == 5, "off-strip presses do not scroll");
  wm.close_window(vertical);

  // Horizontal bar only: 60-column content, 10-row band → track = the
  // window width (40; no vertical bar). The strip EXCLUDES the last two
  // columns unconditionally (Funky's quirk): column 37 (rel 37) reaches
  // round(37*20/39)+1 = 20, while the painted-but-dead corner columns
  // 38-39 leave the offset untouched.
  fkcpp::wm::Window &horizontal = wm.create_window("horizontal");
  horizontal.content_width = 60;
  horizontal.content_height = 10;
  wm.update();
  check(horizontal.needs_a_horizontal_scrollbar &&
            !horizontal.needs_a_vertical_scrollbar,
        "the scenario arms the horizontal bar only");

  fkcpp::term::MouseEvent h_click;
  h_click.x = 38;  // canvas column 37 → rel 37
  h_click.y = 12;  // canvas row 11 = the bar's row
  wm.handle_event(h_click);
  check(horizontal.first_visible_column == 20,
        "the horizontal track jumps proportionally");

  fkcpp::term::MouseEvent corner_click;
  corner_click.x = 39;  // canvas column 38 — Funky's dead corner
  corner_click.y = 12;
  wm.handle_event(corner_click);
  check(horizontal.first_visible_column == 20,
        "Funky quirk kept: the excluded corner columns do not scroll");
  wm.close_window(horizontal);

  // Cursor-bearing window: the click moves the CURSOR, not the offset —
  // canvas row 6 (rel 5) → cursor_row = round(5*50/10)+1 = 26.
  fkcpp::wm::Window &cursored = wm.create_window("cursored");
  cursored.content_width = 30;
  cursored.content_height = 50;
  cursored.cursor_row = 1;
  cursored.cursor_column = 1;
  wm.update();
  fkcpp::term::MouseEvent cursor_click;
  cursor_click.x = 39;
  cursor_click.y = 7;
  wm.handle_event(cursor_click);
  check(cursored.cursor_row == 26 && cursored.first_visible_row == 1,
        "a cursor window moves the cursor, the band stays");
  wm.close_window(cursored);
}

// ---------------------------------------------------------------------------
void test_slider_knob_span() {
  // The knob-span computation (Funky's top/bottom, window_manager.fky:
  // 1144-1156) — public shared widget code since the slider extraction
  // (settled 2026-12-25: sliders are part of widgets). Pins the formula
  // and BOTH edge clamps; the drawing pins live in test_scrollbar_
  // painting above.
  int top = -1;
  int bottom = -1;

  // Top of the track: pos=1 → t=round(0)=0, no clamp (pos IS 1).
  // slider_size = max(8, 8*11*11/50) = 19.
  check(fkcpp::wm::slider_knob_span(50, 11, 1, 11, top, bottom) && top == 0 &&
            bottom == 19,
        "pos 1 parks the knob at the track top");

  // Middle: t = round((20-1)*(88-19)/(50-11)) = round(33.6) = 34.
  check(fkcpp::wm::slider_knob_span(50, 11, 20, 11, top, bottom) && top == 34 &&
            bottom == 53,
        "a mid offset maps proportionally (round-to-nearest)");

  // Last offset (pos = 1+n = 40): t = m = 69 exactly; the end clamp must
  // NOT fire there (pos-1 == n — the knob legitimately rests at the end).
  check(fkcpp::wm::slider_knob_span(50, 11, 40, 11, top, bottom) && top == 69 &&
            bottom == 88,
        "the last offset parks at the track end without clamping");

  // Clamp 1 (t==0 but pos != 1 → lift to 1): a long scrollable range with
  // a small knob — total=200, current=190, track=10: slider=76, n=10,
  // m=4; pos=2 → round(1*4/10) = round(0.4) = 0 → clamped to 1.
  check(fkcpp::wm::slider_knob_span(200, 190, 2, 10, top, bottom) && top == 1 &&
            bottom == 77,
        "an offset short of the first subunit still lifts the knob off "
        "the edge (Funky's first clamp)");

  // Clamp 2 (t==m but pos-1 != n → pull back to m-1): fires when the
  // rounding lands exactly on the travel end short of the last offset —
  // reachable when the scrollable range is at least twice the knob
  // travel. total=200, current=190, track=10: slider=76, n=10, m=4;
  // pos=10 → t = round(9*4/10) = round(3.6) = 4 = m, and pos-1 (9) != n
  // (10) → pulled back to 3. (Offsets past the end do NOT clamp — Funky
  // tests exact equality; in real operation the necessity computation's
  // own clamps keep pos within 1+n.)
  check(fkcpp::wm::slider_knob_span(200, 190, 10, 10, top, bottom) &&
            top == 3 && bottom == 79,
        "an offset rounding onto the travel end pulls the knob back "
        "(Funky's second clamp)");

  // Funky's explicit everything-visible branch (window_manager.fky:
  // 1146-1149): total == current spans the whole track from the top —
  // slider_size = max(8, 8*11*10/10) = 88 = 8*track.
  check(fkcpp::wm::slider_knob_span(10, 10, 1, 11, top, bottom) && top == 0 &&
            bottom == 88,
        "total == current spans the whole track (Funky's branch)");

  // Degenerate inputs: no defined knob — false, outputs untouched (reset
  // the locals first: the successful calls above wrote them).
  top = -1;
  bottom = -1;
  check(!fkcpp::wm::slider_knob_span(0, 0, 1, 11, top, bottom),
        "zero extent is degenerate");
  check(!fkcpp::wm::slider_knob_span(5, 10, 1, 11, top, bottom),
        "extent short of the viewport is degenerate (Funky's arithmetic "
        "goes negative there)");
  check(top == -1 && bottom == -1, "degenerate calls leave the outputs alone");
}

// ---------------------------------------------------------------------------
// Per-window canvases (window-canvas concept Step 1): the window owns a
// content-sized cell grid; update() blits its visible slice into the screen
// Canvas — clipping by construction, scrolling as a pure view offset.
// ---------------------------------------------------------------------------

void test_canvas_blit_at_band_origin() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 6);  // band = 5 content rows below the title
  fkcpp::wm::WindowManager wm(terminal);

  fkcpp::wm::Window &window = wm.create_window("Canvas");
  // Content FITS the band (18x5): no scrollbar reservation, the full
  // viewport blits. (Content larger than the band would reserve scrollbar
  // columns/rows and shrink the viewport — correct C7 behaviour, but it
  // complicates the blit geometry; this pin tests the pure blit.)
  window.set_content_size(18, 5);
  // Paint distinct markers into the canvas at known content coordinates
  // (0-based cell space; the scroll state is 1-based Funky parity).
  window.canvas.draw_text(0, 0, "TOPLEFT");
  window.canvas.draw_text(10, 4, "MID");

  wm.update();  // baseline paint: title bar + the blitted slice

  // The visible slice starts at content (0,0) -> screen (x, y+1).
  check(terminal.get_cell(0, 1).character == U'T' &&
            terminal.get_cell(6, 1).character == U'T',
        "canvas content blits into the band at the window origin");
  check(terminal.get_cell(10, 5).character == U'M',
        "deeper canvas rows blit to their band rows (offset 0)");

  // The content past the viewport is NOT on screen: the band is five rows
  // and the blit stops at the viewport height.
  check(wm.update().empty(), "the second pass emits nothing (diff model)");
}

// ---------------------------------------------------------------------------
void test_canvas_scroll_is_pure_blit_offset() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 6);  // band = 5 content rows
  fkcpp::wm::WindowManager wm(terminal);

  fkcpp::wm::Window &window = wm.create_window("Scroll");
  // Content wider AND taller than the band: BOTH scrollbars reserve (2
  // columns + 1 row), so the viewport is 18 wide x 4 tall. The blit reads
  // the reserved viewport — scrolling still moves the source with no app
  // repaint.
  window.set_content_size(40, 30);
  for (int row = 0; row < 30; ++row) {
    window.canvas.draw_text(0, row, std::to_string(row));
  }

  // Scroll down five rows: the blit source moves, the app repaints NOTHING.
  // This is Michael's model — "scrolling a window is just copying another
  // part of the window's canvas to the terminal".
  window.first_visible_row = 6;  // 1-based: content row 6 (0-based 5)
  wm.update();

  check(terminal.get_cell(0, 1).character == U'5' &&
            terminal.get_cell(0, 2).character == U'6',
        "scroll changes the blit source without any app repaint");
  check(
      terminal.get_cell(0, 4).character == U'8',
      "the band shows content rows 5..8 after a 5-row scroll (4-row viewport)");

  // Scroll back to the top: row 0 is visible again.
  window.first_visible_row = 1;
  wm.update();
  check(terminal.get_cell(0, 1).character == U'0',
        "scrolling back restores the top rows (pure offset, no redraw)");
}

// ---------------------------------------------------------------------------
void test_canvas_draw_outside_is_clipped() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 6);
  fkcpp::wm::WindowManager wm(terminal);

  fkcpp::wm::Window &window = wm.create_window("Clip");
  // Content FITS the band (8x4): no scrollbar reservation, clean geometry.
  window.set_content_size(8, 4);
  // Draw well outside the canvas: the Canvas bounds-checks every cell, so
  // nothing lands and nothing crashes. The overflow the shared-Canvas v1
  // permitted (the list-row bleed) is now impossible by construction.
  window.canvas.draw_text(50, 50, "OUT");
  window.canvas.draw_text(-5, -5, "NEG");
  window.canvas.draw_text(6, 2, "TAIL");  // partially outside (width 8)

  wm.update();  // must not crash; the band shows only in-bounds content

  // "TAIL" at canvas column 6 with an 8-wide canvas: columns 6 and 7 land
  // ('T','A'); columns 8,9 are past the canvas edge and clipped away.
  check(terminal.get_cell(6, 3).character == U'T' &&
            terminal.get_cell(7, 3).character == U'A',
        "an in-bounds draw near the canvas edge lands correctly");
  // The out-of-bounds draws left no trace anywhere on screen (the band's
  // remaining cells stay at the clean-slate default).
  check(terminal.get_cell(0, 1).character == U' ',
        "out-of-canvas draws are clipped and leave no trace");
}

// ---------------------------------------------------------------------------
void test_canvas_set_content_size_resizes() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 6);
  fkcpp::wm::WindowManager wm(terminal);

  fkcpp::wm::Window &window = wm.create_window("Resize");
  window.set_content_size(30, 20);
  check(window.content_width == 30 && window.content_height == 20 &&
            window.canvas.width == 30 && window.canvas.height == 20,
        "set_content_size keeps the extent and the canvas in lockstep");

  // A shrink loses the cells past the new size (the canvas IS the extent).
  window.canvas.draw_text(25, 15, "GONE");
  window.set_content_size(10, 5);
  check(window.canvas.width == 10 && window.canvas.height == 5,
        "a shrink resizes the canvas down");
  check(window.content_width == 10 && window.content_height == 5,
        "the extent tracks the shrunk canvas");

  // Negative dimensions clamp to zero (empty content = inert navigation).
  window.set_content_size(-5, -5);
  check(window.content_width == 0 && window.content_height == 0 &&
            window.canvas.width == 0 && window.canvas.height == 0,
        "negative dimensions clamp to an empty canvas");
}

// ---------------------------------------------------------------------------
void test_canvas_minimized_window_blits_nothing() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 6);
  fkcpp::wm::WindowManager wm(terminal);

  fkcpp::wm::Window &window = wm.create_window("Mini");
  // Content FITS the band (18x5): no scrollbar reservation.
  window.set_content_size(18, 5);
  window.canvas.draw_text(0, 0, "HIDDEN");
  wm.update();
  check(terminal.get_cell(0, 1).character == U'H',
        "a normal window blits its canvas");

  // A minimized FOCUSED window is spared the collapse (Funky's branch-1
  // exclusion) and $show_contents' gate keeps painting it — the content
  // stays visible.
  window.size_state = fkcpp::wm::window_size_state::MINIMIZED;
  wm.update();
  check(terminal.get_cell(0, 1).character == U'H',
        "a minimized FOCUSED window keeps blitting (Funky's exclusion)");

  // The skip applies to a minimized NON-focused window: give focus to a
  // sibling and shrink through the WM op — the band collapses to its
  // title line and paint skips it (the collapsed cells are left as they
  // are; the sibling's own clear+blit paints over the freed rows).
  window.size_state = fkcpp::wm::window_size_state::NORMAL;
  wm.create_window("Other");  // takes focus
  wm.shrink(window);
  wm.update();
  check(terminal.get_cell(0, 1).character == U'O',
        "a collapsed window paints nothing (the sibling's title takes over)");
}

// ---------------------------------------------------------------------------
// Flat pane model (Michael's ruling, 2026-12-31): the column allocation —
// the proven tree arithmetic flattened. Panes stack horizontally with a
// one-cell gutter between them (the border belongs to no pane); shares
// are per-mille of the pane space; the LAST pane absorbs the rounding
// remainder so integer cells always sum exactly to the region.
void test_pane_layout_allocation() {
  std::vector<fkcpp::wm::PaneRect> out;

  // Two equal panes over 100 columns: available = 99 (one gutter),
  // first = floor(99*500/1000) = 49, last takes the remainder (50).
  fkcpp::wm::PaneLayout::allocate({0, 0, 100, 24}, {500, 500}, out);
  check(out.size() == 2 && out[0].x == 0 && out[0].width == 49 &&
            out[1].x == 50 && out[1].width == 50 && out[1].height == 24,
        "two equal panes tile 100 columns as 49 + gutter + 50");

  // Three panes: two gutters; floors first, remainder last — exact.
  fkcpp::wm::PaneLayout::allocate({0, 0, 100, 24}, {334, 333, 333}, out);
  check(out.size() == 3 && out[0].width == 32 && out[1].x == 33 &&
            out[1].width == 32 && out[2].x == 66 && out[2].width == 34,
        "three panes tile 100 columns as 32+1+32+1+34");

  // Zero share sum → equal division (the tree's clamp_share fallback).
  fkcpp::wm::PaneLayout::allocate({0, 0, 100, 24}, {0, 0}, out);
  check(out.size() == 2 && out[0].width == 49 && out[1].width == 50,
        "an undefined share vector divides equally, remainder last");

  // A single pane fills the region whole — no gutter exists.
  fkcpp::wm::PaneLayout::allocate({0, 0, 80, 24}, {500}, out);
  check(out.size() == 1 && out[0].x == 0 && out[0].width == 80,
        "one pane fills the region whole (no gutter)");

  // Degenerate narrow region: two panes plus a gutter need >= 3 columns;
  // width 2 tiles edge-to-edge instead (borders yield to usability).
  fkcpp::wm::PaneLayout::allocate({0, 0, 2, 5}, {500, 500}, out);
  check(out.size() == 2 && out[0].width == 1 && out[1].x == 1 &&
            out[1].width == 1,
        "a too-narrow region tiles panes edge-to-edge (no gutters)");

  // Empty inputs produce nothing.
  fkcpp::wm::PaneLayout::allocate({0, 0, 100, 24}, {}, out);
  check(out.empty(), "no panes produce no rectangles");
  fkcpp::wm::PaneLayout::allocate({0, 0, 0, 24}, {500}, out);
  check(out.empty(), "a zero-width region produces no rectangles");
}

// The cell-width request conversion: ceiling per-mille of the pane space,
// landing on whole columns for every realistic terminal.
void test_pane_layout_width_request() {
  const fkcpp::wm::PaneRect region{0, 0, 100, 24};
  std::vector<fkcpp::wm::PaneRect> out;

  // The dview case: 25 columns of a 99-column pane space — the ceiling
  // share (253) lands EXACTLY on 25 (truncation would eat the cell).
  const int share =
      fkcpp::wm::PaneLayout::width_request_to_share(25, region, 2);
  fkcpp::wm::PaneLayout::allocate(region, {share, 1000 - share}, out);
  check(share == 253 && out[0].width == 25 && out[1].width == 74,
        "a 25-column request lands exactly (share 253 of the 99 space)");

  // Round-trip property across the feasible range: every request
  // materialises as whole columns (verified exhaustively for pane
  // spaces below the ~1000-column per-mille bound).
  bool all_exact = true;
  for (int cells = 1; cells <= 98; ++cells) {
    const int s =
        fkcpp::wm::PaneLayout::width_request_to_share(cells, region, 2);
    fkcpp::wm::PaneLayout::allocate(region, {s, 1000 - s}, out);
    if (out.size() != 2 || out[0].width != cells) {
      all_exact = false;
      break;
    }
  }
  check(all_exact, "every feasible width request lands on whole columns");

  // A single pane takes everything; the clamp keeps the others alive.
  check(fkcpp::wm::PaneLayout::width_request_to_share(40, region, 1) == 1000,
        "the only pane's share is everything");
  const int over = fkcpp::wm::PaneLayout::width_request_to_share(99, region, 2);
  fkcpp::wm::PaneLayout::allocate(region, {over, 1000 - over}, out);
  check(out[0].width == 98 && out[1].width == 1,
        "an infeasible request clamps to the one-column floor");
}

}  // namespace

int main() {
  std::cout << "fkcpp::wm window-core tests\n";
  test_skeleton_update_contract();
  test_window_identity_and_ownership();
  test_focus_cycling();
  test_band_geometry();
  test_title_bar_painting();
  test_focus_tint_switching();
  test_minimized_shows_title_bar_only();
  test_shrink_enlarge();
  test_closed_window_stops_being_painted();
  test_navigation_routing();
  test_band_scrolling_without_cursor();
  test_cursor_movement_branch();
  test_scroll_follow_check_contents();
  test_click_to_focus();
  test_pane_tree_split_geometry();
  test_pane_tree_resize();
  test_pane_tree_close();
  test_pane_layout_allocation();
  test_pane_layout_width_request();
  test_distribute_heights_ground_truth();
  test_layout_leaf_bands();
  test_maximized_band_layout();
  test_pane_operations();
  test_message_line_and_status();
  test_menu_bar();
  test_colour_schemes();
  test_modal_dialog();
  test_dialog_radio_widgets();
  test_dialog_mouse_clicks();
  test_menu_mouse_clicks();
  test_title_bar_buttons();
  test_window_close_notification();
  test_dialog_push_buttons();
  test_scrollbar_necessity();
  test_scrollbar_painting();
  test_scrollbar_click_to_scroll();
  test_slider_knob_span();
  test_canvas_blit_at_band_origin();
  test_canvas_scroll_is_pure_blit_offset();
  test_canvas_draw_outside_is_clipped();
  test_canvas_set_content_size_resizes();
  test_canvas_minimized_window_blits_nothing();

  if (failures == 0) {
    std::cout << "\nall wm window-core tests passed\n";
    return 0;
  }
  std::cout << "\n" << failures << " test(s) FAILED\n";
  return 1;
}
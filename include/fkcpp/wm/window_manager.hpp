#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <fkcpp/io_object.hpp>     // io::event for handle_event dispatch
#include <fkcpp/wm/pane_tree.hpp>  // PaneTree + PaneRect (the split layout)
#include <fkcpp/wm/window.hpp>     // Window + window_size_state
#include <fkcpp/terminal.hpp>  // the Canvas paint surface (wm paints into it)

namespace fkcpp::wm {

// WindowManager — the application's single entry point into the widget
// toolkit (concept doc fkcpp-wm §C.4). A regular object like io::IoObject:
// it owns windows and panes as real objects with stable identity, mutated
// directly with dirty flags — never threaded through return values (§C.3,
// the anti-straitjacket principle).
//
// Governance (§12 rulings, carried over in concept §C.2): this class holds
// NO io reference. It paints windows into the Terminal's Canvas; update()
// returns the pure escape-diff string that the APPLICATION writes through
// its own io queue. Device transitions remain the Terminal's business
// (initialize/finalize) — the WindowManager has none.
class WindowManager {
 public:
  // The terminal whose Canvas this manager paints into. Reference semantics
  // like EditWindow's Terminal* — the manager must not outlive it.
  explicit WindowManager(term::Terminal& terminal) : terminal(terminal) {}

  // Non-copyable, non-movable (windows and panes are identity-based, §C.4).
  WindowManager(const WindowManager&) = delete;
  WindowManager& operator=(const WindowManager&) = delete;
  WindowManager(WindowManager&&) = delete;
  WindowManager& operator=(WindowManager&&) = delete;

  ~WindowManager() = default;

  // Create a window owned by this manager; the new window joins the root
  // leaf's band stack (C3c: the pane tree lays every window out — Funky's
  // flat stack is the degenerate single-leaf tree, concept §C.5) and takes
  // focus. The reference stays valid for the manager's lifetime or until
  // close_window() (Window* identity is stamped at construction and nothing
  // about a window is ever copied, §C.4).
  Window& create_window(const std::string& title);

  // Close a window and free it. Closing the focused window moves focus to
  // its successor (wrapping to the first), or to no window when the last
  // one closes. The reference passed in must be a live window of this
  // manager; identity comparison guards against foreign pointers.
  void close_window(Window& window);

  // Size-state operations (R3; Funky's shrink/enlarge, window_manager.fky:
  // 1775-1816, adapted to the tree — see the concept doc §4 C3d block).
  // shrink minimizes: the band collapses to its title line and the freed
  // rows flow to its pane siblings. Enlarging a minimized window restores
  // it to normal; enlarging any other window maximizes it — the window
  // fills its PANE (all content rows, Funky's compute_maximized_layout
  // accounting), every other band in that pane collapses to its title
  // line. Maximizing is per-pane: a window maximized in another pane is
  // untouched, and enlarging one window de-maximizes the others of its own
  // pane (Funky's single-maximized semantics, scoped to the leaf). Both
  // operations relayout eagerly — the arming path that direct size_state
  // writes lack. Foreign windows throw (ownership-guard precedent).
  void shrink(Window& window);
  void enlarge(Window& window);

  // Focus cycling (§C.4: exactly one focused window). With no windows, all
  // focus calls are inert and focused_window() returns nullptr.
  void focus_next_window();
  void focus_previous_window();
  void focus_window(Window& window);
  Window* focused_window();

  // Event routing (concept §C.6, Funky's handle_window_event parity):
  // navigation keys move the FOCUSED window — cursor keys scroll or move
  // its cursor, page keys jump by a band, HOME/END and CTRL_HOME/CTRL_END
  // go to the edges; a mouse click focuses the window under it (R5, button
  // hit-tests arrive with C6). Returns true when the event was consumed;
  // false means pass-through — the app handles it itself (the C.X3 ruling:
  // consumption is visible at the call site, not in a query accessor).
  // Wheel events need no special case here: the term layer already
  // promotes them to CURSOR_UP/CURSOR_DOWN keys (B.2), so scrolling with
  // the wheel IS key routing — Funky's single-stream model.
  bool handle_event(const io::event& event);

  // Pure render pass (§12 ruling 2): first detect a terminal resize and
  // relayout when the bounds changed (C3c); then — when a mutation left
  // the manager not up to date — run the scroll-follow check
  // (check_contents, Funky parity) over every window; then paint each
  // window's title bar into the Canvas in tree order (leaf by leaf, bands
  // top-to-bottom — disjoint geometry since C3c, so windows no longer
  // paint over each other) and return the Terminal's escape diff. An empty
  // string means nothing changed — the app skips the write.
  std::string update();

 private:
  // Ownership guard (close_window/focus_window precedent): the window must
  // be a live window of this manager; foreign pointers throw
  // std::invalid_argument. Shared by every operation taking a Window&;
  // `operation` names the caller in the message (the existing throws'
  // shape).
  void require_owned_window(const Window& window, const char* operation) const;

  // The leaf whose band stack holds the window (derived by scan — the tree
  // stores the membership, so no second store exists to drift). Every live
  // window is in exactly one leaf: create_window joins the root leaf, split
  // moves whole band lists, close_window scrubs before erasing.
  PaneNode& leaf_containing(const Window& window);

  // Derive every pane rectangle from the current terminal bounds and lay
  // out each leaf's window bands (C3c — the tree replaces the C1a'
  // full-screen placeholder). Called after every structural change so
  // geometry is never stale between passes, and from update() when the
  // terminal was resized underneath (Funky's update_size parity: a resize
  // re-derives everything from scratch; the per-mille shares keep splits
  // proportional across the new bounds).
  void relayout();

  // Paint one window: focus-tinted title bar (R3 — always present, even
  // minimized) + content band. Title-bar colours follow Funky's
  // $update_everything (window_manager.fky:600-680): focused
  // TITLE_BAR_FOCUSED_COLOUR, unfocused TITLE_BAR_UNFOCUSED_COLOUR, black
  // text, attributes cleared, title left-aligned at the window's x.
  void paint_window(Window& window) const;

  // The ten move operations (Funky window_manager.fky:1240-1545, one
  // function per key). Every mutation clears up_to_date so the next
  // update() re-runs scroll-follow. Cursor-bearing windows move the
  // cursor; cursor-less windows scroll the band — Funky's two branches.
  // All coordinates are 1-based logical content space (Window's field
  // docs); the band size is the window's canvas height minus its title row.
  void move_left(Window& window);
  void move_right(Window& window);
  void move_up(Window& window);
  void move_down(Window& window);
  void move_page_up(Window& window);
  void move_page_down(Window& window);
  void move_home(Window& window);
  void move_end(Window& window);
  void move_top(Window& window);
  void move_bottom(Window& window);

  // Scroll-follow (Funky check_contents, window_manager.fky:520-576): for
  // every window with a cursor, keep the cursor inside the central band —
  // when it drifts past the 25% margin (band >> 2), scroll just far enough
  // that the margin opens up around it again. Horizontal mirrors vertical.
  void check_contents();

  term::Terminal& terminal;
  std::vector<std::unique_ptr<Window>> windows;
  Window* focused = nullptr;

  // The split layout tree (concept §C.5). v1 wiring keeps every window in
  // the root leaf's band stack — Funky's flat stack IS this degenerate
  // single-leaf tree; the WM's pane operations (split/resize/close exposed
  // to apps) are a separate step after C3c.
  PaneTree pane_tree;

  // The terminal bounds the tree was last laid out for — relayout() keeps
  // it in sync, update() compares against the live Canvas size to detect
  // resizes (the WM has no resize event of its own; the Terminal's public
  // width/height are the observable truth).
  PaneRect root_bounds;

  // Funky's WM-level dirty flag (is_up_to_date): mutations clear it,
  // update() consumes it by running scroll-follow before painting. Layout
  // recomputation is eager on structural changes (create/close) and on
  // detected resizes — geometry is never stale between passes, so the
  // move functions can read band sizes without an update() in between.
  bool up_to_date = true;

  // Title-bar background colours — Funky parity (window_manager.fky
  // $update_everything, lines 600-680). Named constants per the naming
  // doctrine: the raw values carry no meaning to a reader.
  static constexpr uint32_t TITLE_BAR_FOCUSED_COLOUR = 0x00C0C0;
  static constexpr uint32_t TITLE_BAR_UNFOCUSED_COLOUR = 0x70A0A0;
};

}  // namespace fkcpp::wm
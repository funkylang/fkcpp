#pragma once

#include <algorithm>  // std::max (the viewport floors)
#include <atomic>
#include <cstdint>
#include <functional>  // on_close — the closure-notification callback
#include <optional>
#include <string>
#include <utility>  // std::move

#include <fkcpp/canvas.hpp>  // term::Canvas — the window's content surface

namespace fkcpp::wm {

// Window size states — Funky's window state machine (window_manager.fky:
// DEFAULT / MINIMIZED; the maximize state follows the same shape). A
// minimized window shrinks to its title line; a maximized window fills
// its pane (C.5 — pane-level, open question C.X2).
enum class window_size_state { NORMAL, MINIMIZED, MAXIMIZED };

// Title-bar buttons (Funky's SHRINK/ENLARGE/CLOSE, window_manager.fky:
// 98-100 + the $update_windows button sets). The set is DERIVED from the
// size state, never stored: normal windows offer all three, minimized ones
// enlarge+close, maximized ones shrink+close. GLYPHS are Funky's fullwidth
// forms (window_manager.fky:230-232); each occupies two cells (East-Asian
// width), the painted run right-aligned at the band's right edge in BOTH
// scrollbar states (Funky's content width excludes the strip; fkcpp's
// window.width includes it — see title_bar_button_run_start).
enum class window_button { ENLARGE, SHRINK, CLOSE };

// Window — one titled region of the Terminal Canvas, owned by its
// WindowManager. A regular object with pointer
// identity like io::job: the WM stamps a unique id at construction, nothing
// about it is ever copied, and applications may hold Window* for the WM's
// lifetime (the list-backed-stable-pointer lesson from io_object.hpp).
//
// The window is DESIRED STATE ONLY: geometry fields are assigned by
// the WM's layout pass, the title bar and content are painted by the WM into
// the shared Canvas, and the Window itself performs no I/O and holds no
// back-references. Widgets plug into the content band in a later step;
// v1 windows carry an empty content region.
class Window {
 public:
  // Non-copyable, non-movable: identity survives nothing being copied
  // because nothing is copied.
  Window(const Window&) = delete;
  Window& operator=(const Window&) = delete;
  Window(Window&&) = delete;
  Window& operator=(Window&&) = delete;

  // The instance's unique identity (io::job's stamping pattern — for
  // logging and debug comparisons).
  uint64_t window_identity() const { return identity; }

  // Public data IS the interface (naming doctrine 2026-12-19): the title as
  // given at construction, the size state mutated through the WM's
  // shrink/enlarge operations, and the geometry the WM's layout assigns —
  // 0-based cell coordinates, x/y = top-left corner INCLUDING the title bar
  // row (the title bar is the window's first row; content starts at y+1,
  // Funky parity — window_manager.fky "skip title bar").
  std::string title;
  window_size_state size_state = window_size_state::NORMAL;
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;

  // Scroll state — Funky's window state machine (proto_window,
  // window_manager.fky:194-226). Coordinates here are LOGICAL CONTENT
  // coordinates, 1-based exactly like Funky (first_visible_row_of defaults
  // to 1, the move functions floor at 1, cursor_y <= 1 is the top bound):
  // they index the window's content rows, NOT canvas cells — canvas space
  // is only entered at paint time. first_visible_row/column = the content
  // row/column shown at the band's top-left corner.
  int first_visible_row = 1;
  int first_visible_column = 1;

  // The cursor position within the content, Funky parity: nullopt = the
  // window has no cursor (Funky's undefined) — navigation then scrolls the
  // band instead of moving a cursor (move_up/move_down's two branches).
  // 1-based logical content coordinates like the offsets above.
  std::optional<int> cursor_column;
  std::optional<int> cursor_row;

  // The window's content extent in rows/columns — Funky derives these from
  // the content buffer (height_of(content_of(window))). With the per-window
  // canvas (settled 2026-12-26, window-canvas concept Step 1) the extent IS
  // the canvas size: apps grow it through set_content_size / draw into the
  // canvas, and every move_* bound and check_contents margin reads it from
  // here. Default 0x0 = empty content (navigation is inert, matching a
  // window with no content).
  int content_width = 0;
  int content_height = 0;

  // The window's INDEPENDENT CANVAS — Funky's content_of (window_manager.fky
  // proto_window): a cell grid in LOGICAL CONTENT coordinates (1-based rows/
  // columns like the scroll state above), sized to the content extent. Apps
  // draw into it at content coordinates; drawing outside the canvas is
  // impossible by construction (Canvas bounds-checks every cell). Scrolling
  // is a pure view transform: update() blits the visible slice
  // [first_visible_row.., first_visible_column..] into the screen Canvas at
  // the band origin — Michael's model, "scrolling a window is just copying
  // another part of the window's canvas to the terminal" (settled
  // 2026-12-26). The canvas is CONTENT-SIZED (all rows of content, not just
  // the viewport): scrolling needs zero app work; review files are small.
  // FLAGGED mechanism deviation from Funky: its content is an indexed line
  // object ($show_contents copies per row via content(cy)); fkcpp's canvas
  // is a cell grid — one blit covers the whole visible slice. The view
  // semantics (offset into content, chrome on the screen canvas) are Funky's.
  term::Canvas canvas;

  // Set the content extent AND resize the canvas to match (the canvas IS the
  // extent now — one operation keeps them from drifting). Cells outside the
  // new size are lost (a shrink); growth leaves old cells blank — the app
  // paints what it wants shown. Clamped at zero: a negative dimension is
  // meaningless, and 0 = empty content = inert navigation (the documented
  // default). The canvas starts in fkcpp's clean-slate drawing state
  // (black on white — Funky's create_window colour defaults,
  // window_manager.fky:255-256); apps set the canvas's own colours before
  // drawing (canvas.set_fg_color / set_bg_color).
  void set_content_size(int width, int height) {
    content_width = std::max(0, width);
    content_height = std::max(0, height);
    canvas.resize(content_width, content_height);
  }

  // FIXED band height request — Funky's size_of (create_window's SIZE
  // parameter, window_manager.fky:262/275): when set, the band layout gives
  // this window EXACTLY this many CONTENT rows plus its title row, and the
  // window takes no part in the even distribution; unset (the default)
  // means variable-sized. TEDI's one-text-line find bar rides on it
  // (SIZE = 1, editor.fky:2157). A request, not owner data: content_height
  // stays the app's extent to set as usual — with a fixed band the two
  // usually agree (the find bar's single text line), but only this field
  // drives the layout. Fixed windows carry NO scrollbars (Funky's fixed
  // branch forces both flags false, window_manager.fky:993-1000) — a
  // one-line band has no business with bars; compute_scrollbar_needs
  // enforce it. Changed through WindowManager::set_fixed_content_rows: a
  // direct write lacks the relayout arming (the size_state precedent).
  // Mechanism deviation flagged: Funky's layout also stamps
  // content_height_of = size_of there; fkcpp's extent contract keeps
  // content dimensions owner-set, so the app sets the extent itself.
  std::optional<int> fixed_content_rows;

  // Scrollbar state — Funky's per-window flags (proto_window,
  // window_manager.fky:216-219) and its computed necessity
  // ($maybe_add_scrollbars, window_manager.fky:1071-1104). The has_a_*
  // pair mirrors create_window's HORIZONTAL_SCROLLBAR / VERTICAL_SCROLLBAR
  // options (Funky defaults true): an app may opt a window out of either
  // bar. The needs_a_* pair is COMPUTED by the manager's layout pass from
  // the extent against the band — public data like the rest, never set by
  // apps. A bar appears only when the content demands it in the FINAL
  // viewport (settled 2026-12-25): one bar's reservation must never cause
  // the other to appear, and no bar persists for overflow the final
  // viewport does not have.
  bool has_a_horizontal_scrollbar = true;
  bool has_a_vertical_scrollbar = true;
  bool needs_a_horizontal_scrollbar = false;
  bool needs_a_vertical_scrollbar = false;

  // The RESERVED content viewport: what the window's scrollbars leave for
  // content — Funky's content_width_of / content_height_of, the fields
  // $maybe_add_scrollbars stores after its reservations
  // (window_manager.fky:1097-1098). The reservation geometry is Funky's:
  // the vertical bar takes 2 columns, the horizontal bar 1 row, and the
  // title row is never content (the -1). The WM's move bounds, scroll-
  // follow and clamps read these; apps PAINT their content into them (the
  // viewer does) — agreeing with the WM's bounds is what keeps the knobs
  // and the content consistent. Named viewport_* rather than Funky's
  // content_*_of because fkcpp's content_width/content_height are the
  // owner-set EXTENT (the extent contract — a different quantity).
  [[nodiscard]] int viewport_width() const {
    return std::max(0, width - (needs_a_vertical_scrollbar ? 2 : 0));
  }
  [[nodiscard]] int viewport_height() const {
    return std::max(0, height - 1 - (needs_a_horizontal_scrollbar ? 1 : 0));
  }

  // Closure notification: close_window fires this AFTER the
  // window is scrubbed, erased and relaid out — by then the Window object
  // is gone and any pointer to it dangles, so the callback carries nothing:
  // its job is to tell an app holding a Window* that its reference died.
  // Apps set it right after create_window (MenuItem::on_activate's
  // precedent); only close_window notifies — the WM destructor never fires
  // it ("no tragedy"). FLAGGED mechanism deviation: Funky announces closures
  // through its event stream; fkcpp's WM holds no io to emit through, so a
  // callback is the honest equivalent.
  std::function<void()> on_close;

 private:
  // Only the owning manager constructs windows (create_window) — the
  // identity stamp and the ownership contract live with the WM. Apps hold
  // Window* / Window& for the manager's lifetime; they never build one.
  explicit Window(std::string window_title) : title(std::move(window_title)) {}

  friend class WindowManager;

  static uint64_t next_identity() {
    static std::atomic<uint64_t> counter(0);
    return ++counter;
  }

  uint64_t identity = next_identity();
};

}  // namespace fkcpp::wm
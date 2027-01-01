#pragma once

#include <chrono>  // steady_clock — message expiry
#include <cstdint>
#include <deque>  // queued_dialogs — the FIFO wait (the queue rule)
#include <memory>
#include <optional>  // defined-or-clear state (default_message, status)
#include <string>
#include <utility>  // std::move (add_colour_scheme)
#include <vector>

#include <fkcpp/io_object.hpp>         // io::event for handle_event dispatch
#include <fkcpp/keys.hpp>              // term::KeyEvent (handle_menu_key's arg)
#include <fkcpp/wm/colour_scheme.hpp>  // colour_scheme (TEDI's model)
#include <fkcpp/wm/dialog.hpp>         // Dialog (the modal slot's content)
#include <fkcpp/wm/menu.hpp>           // MenuItem / Menu (the bar's vocabulary)
#include <fkcpp/wm/pane.hpp>           // Pane + window_container + PaneRect
#include <fkcpp/wm/window.hpp>         // Window + window_size_state
#include <fkcpp/terminal.hpp>  // the Canvas paint surface (wm paints into it)

namespace fkcpp::wm {

// WindowManager — the application's single entry point into the widget
// toolkit. A regular object like io::IoObject: it owns windows and panes
// as real objects, mutated directly with dirty flags — never threaded
// through return values, the anti-straitjacket principle). Applications
// conventionally name their instance `wm` — Funky's convention
// (window_manager.fky passes &wm through every operation; settled
// 2026-12-23.
//
// The desktop model (Michael's ruling, 2026-12-31 — the flat pane model):
// the manager holds a vector of PANES stacked horizontally (columns);
// each pane holds a vector of WINDOWS stacked vertically. No nested
// splits, no mixed axes. An application without explicit panes uses the
// manager itself as its windows' container — the root pane IS the
// desktop's single area (Funky's flat stack). The manager implements
// window_container for exactly that case.
//
// Governance (settled rulings): this class holds
// NO io reference. It paints windows into the Terminal's Canvas; update()
// returns the pure escape-diff string that the APPLICATION writes through
// its own io queue. Device transitions remain the Terminal's business
// (initialize/finalize) — the WindowManager has none.
class WindowManager : public window_container {
 public:
  // The terminal whose Canvas this manager paints into. Reference semantics
  // like EditWindow's Terminal* — the manager must not outlive it.
  explicit WindowManager(term::Terminal& terminal) : terminal(terminal) {}

  // Non-copyable, non-movable (windows and panes are identity-based).
  WindowManager(const WindowManager&) = delete;
  WindowManager& operator=(const WindowManager&) = delete;
  WindowManager(WindowManager&&) = delete;
  WindowManager& operator=(WindowManager&&) = delete;

  ~WindowManager() = default;

  // Create a window owned by this manager inside its container; the new
  // window joins the container's band stack and takes focus. Michael's
  // ruling (2026-12-31): creating a window REQUIRES specifying its
  // container — the pane it stacks in, or the window-manager object
  // itself when the application has no explicit pane (the desktop's
  // single area: the root pane IS that area, and Funky's flat stack is
  // exactly this degenerate case). Creating through the manager while
  // explicit panes exist throws — placement must name a pane then. The
  // reference stays valid for the manager's lifetime or until
  // close_window() (Window* identity is stamped at construction and
  // nothing about a window is ever copied). Everything about creation:
  // focus, eager relayout, whole-canvas clean slate.
  Window& create_window(window_container& container, const std::string& title);

  // This manager as a window_container (the interface implementation):
  // the root pane's band stack — the desktop's single area for
  // applications without explicit panes.
  std::vector<Window*>& bands() override;

  // Close a window and free it. Closing the focused window moves focus to
  // its successor (wrapping to the first), or to no window when the last
  // one closes. The reference passed in must be a live window of this
  // manager; identity comparison guards against foreign pointers.
  void close_window(Window& window);

  // Size-state operations (Funky's shrink/enlarge, window_manager.fky:
  // 1775-1816, adapted per the 2026-12-31 rulings). shrink minimizes:
  // the band collapses to its title line and the freed rows flow to its
  // pane siblings — ALWAYS, focused or not (Funky's exclusion sparing a
  // minimized FOCUSED window from collapsing read as broken; settled:
  // the button means what it says). A pane whose windows are all
  // minimized shows its title lines over a clean slate — no residue.
  // Enlarging a minimized window restores it to normal; enlarging any
  // other window maximizes it — the window fills its PANE (all content
  // rows, Funky's compute_maximized_layout accounting), every other band
  // in that pane collapses to its title line. Maximizing is per-pane: a
  // window maximized in another pane is untouched, and enlarging one
  // window de-maximizes the others of its own pane (Funky's single-
  // maximized semantics, scoped to the pane). Both operations relayout
  // eagerly — the arming path that direct size_state writes lack.
  // Foreign windows throw (ownership-guard precedent).
  void shrink(Window& window);
  void enlarge(Window& window);

  // Fixed-band height request — Funky's size_of (create_window's SIZE
  // parameter, window_manager.fky:262/275): the band layout gives the
  // window EXACTLY this many content rows plus its title, out of the even
  // distribution, and it carries no scrollbars (Funky's fixed branch forces
  // both flags off, lines 993-1000). nullopt returns the window to variable
  // sizing. TEDI's one-text-line find bar rides on it (SIZE = 1). Changed
  // through THIS operation — a direct fixed_content_rows write lacks the
  // arming path (the size_state precedent above). Foreign windows throw
  // (ownership-guard precedent).
  void set_fixed_content_rows(Window& window, std::optional<int> content_rows);

  // Pane operations (flat model, Michael's ruling 2026-12-31): the
  // desktop holds a vector of panes stacked horizontally; each pane holds
  // a vector of windows stacked vertically. Panes are addressed by
  // reference — a Pane& is valid until remove_pane erases it (removal
  // reabsorbs its windows first). No nested splits, no mixed axes. Every
  // operation relayouts eagerly.
  //
  // add_pane appends a column and re-normalises every share so they sum
  // to 1000 — the new pane starts from an equal slice of the remainder.
  Pane& add_pane();

  // remove_pane erases a column WITHOUT destroying windows — its bands
  // reabsorb into the first surviving pane; when that was the last pane
  // they go to the root pane and the desktop falls back to flat-stack
  // mode. No window is ever destroyed by a pane removal — the
  // reabsorption policy the split layout established. A Pane& must not be
  // held across the removal of its own
  // pane (the documented reference contract).
  void remove_pane(Pane& pane);

  // set_pane_width gives a pane a cell-width request, clamped so every
  // other pane keeps at least one column beside the gutters. The
  // per-mille conversion can overshoot by a column on pane spaces above
  // ~1000 columns; the realised width is verified against the request
  // and corrected, so apps always get what they asked for.
  void set_pane_width(Pane& pane, int cells);

  // Message line + status (Funky's set_status /
  // set_default_message / show_message / remove_message ported). The message
  // line is the BOTTOM band: shown messages stack top-to-bottom inside it
  // (Funky's draw_messages walk), or — when none is shown — the default message
  // occupies the band alone. Heights are LINE counts (text splits on line
  // feeds; defined text is at least one line), and calc_message_height's
  // accounting holds: messages present → their heights sum; else the default's
  // height; else nothing. The status is the TOP band's right-aligned text
  // (BLACK on VERY_LIGHT_GREY, Funky's draw_status); its row exists exactly
  // when a status is set (the menu bar joins this condition with the menu
  // work). An EMPTY string clears a message or status — defined-vs-empty
  // collapses to one rule. Message expiry uses the steady clock inside update()
  // (Funky pulls time from io per event batch; the WM holds no io — flagged
  // mechanism deviation, the semantics "expires timeout seconds after showing"
  // preserved and strengthened: expiry no longer depends on events arriving).
  void set_default_message(const std::string& text);
  void show_message(int id, int timeout_seconds, const std::string& text);
  void remove_message(int id);
  void set_status(const std::string& status);

  // Menu bar (Funky's create_menu ported). add_menu
  // assigns each item its shortcut letter automatically (first unique
  // word-start letter of the label, else the first unused letter — the
  // transcription of create_menu's scan keeps entries collision-free
  // within a menu) and returns the menu's index. The bar occupies the top
  // row left-aligned (titles BOLD, first letter RED per Funky's draw_menus)
  // and joins the status in the first_y inset condition: the top band
  // exists when menus OR status exist.
  //
  // Activation (v1: keyboard — mouse clicks join with the title-bar work, the
  // same deferral as the title-bar buttons): ALT + the menu title's first
  // letter opens (or switches to) that menu's popup; with a popup open, ESC
  // closes it and a printable key equal to an item's shortcut letter fires the
  // item's callback and closes. Arrow-key navigation through the popup and
  // per-item action keys ride with the widget work — Funky routes
  // them through its in-menu rectangles, which fkcpp windows don't have yet.
  //
  // remove_menu(index) splices a menu out; indices shift, so re-take them
  // from add_menu's returns when removing several. An open popup of the
  // removed menu closes.
  int add_menu(const std::string& title, const std::vector<MenuItem>& items);
  void remove_menu(int index);

  // Colour schemes (TEDI's model — new_tedi/main.fky:423-437; see
  // colour_scheme.hpp). The list starts with the three predefined sets in
  // TEDI's order — light, dark, blue — and index 0 (light) selected,
  // matching TEDI's default; both are public data (the naming doctrine:
  // apps read them directly, like Terminal's fds). The methods carry the
  // behaviour: add_colour_scheme appends user-defined sets (existing
  // indices stay valid); set_colour_scheme selects by index — out of range
  // throws (a selection that silently did nothing would let the app's UI
  // state drift from what is painted); cycle_colour_scheme advances with
  // wrap-around, TEDI's $change_colour_set walk. The current scheme styles
  // the dialogs and, once widgets exist, widget content — the title bar and
  // status band keep their Funky-parity tints (settled fidelity bases, not
  // scheme-driven).
  std::vector<colour_scheme> colour_schemes = {
      LIGHT_COLOUR_SCHEME, DARK_COLOUR_SCHEME, BLUE_COLOUR_SCHEME};
  int colour_scheme_index = 0;  // the selection (light — TEDI's default)

  void add_colour_scheme(colour_scheme scheme) {
    colour_schemes.push_back(std::move(scheme));
  }
  void set_colour_scheme(int index);
  void cycle_colour_scheme();
  const colour_scheme& current_colour_scheme() const {
    return colour_schemes[static_cast<std::size_t>(colour_scheme_index)];
  }

  // Modal dialog (Funky's dialog_of SINGLE slot, extended with
  // the queue rule, settled 2026-12-21): ONE dialog displays at a time and
  // every key press routes to it (the modal grab). An open_dialog while
  // another is displayed does NOT replace it — it QUEUES (FIFO), the case
  // being an app reporting a completed job while the user faces a dialog;
  // closing the current one (ESC or close_dialog) immediately displays the
  // next queued dialog. A queued dialog receives no input before its turn.
  // The dialog floats above everything, painted from the CURRENT COLOUR
  // SCHEME (settled ruling: ESC closes); while one is open every other key
  // and mouse event is swallowed as dialog business, navigation and menus
  // stay inert underneath. close_dialog() advances the queue; with none
  // open and none queued it is inert (Funky's guard shape).
  //
  // The dialog widgets add the first interactive controls: radio-choice groups
  // whose options are individually focusable (Funky's radio_button model). TAB
  // / SHIFT_TABULATOR cycle the focus through all options, wrapping at both
  // ends; SPACE selects the focused option — the choice writes into the
  // group IMMEDIATELY (Funky's field write). Focus initializes to the
  // first option when a dialog displays (Funky: create_dialog focuses the
  // first focusable widget). Mouse-click selection and push buttons ride
  // with the next increment.
  void open_dialog(Dialog dialog);
  void close_dialog();
  bool dialog_open() const { return dialog.has_value(); }
  // Queued-but-undisplayed dialogs, in display order (public data — apps
  // may inspect the wait; rare enough that no accessor ceremony is owed).
  std::deque<Dialog> queued_dialogs;

  // The DISPLAYED dialog, or nullptr when none: the live content
  // vessel — apps read widget state (radio selections, the focus) from it
  // while a dialog is open. Queued dialogs are not visible here until
  // their turn displays.
  const Dialog* displayed_dialog() const {
    return dialog.has_value() ? &*dialog : nullptr;
  }

  // Focus cycling (exactly one focused window). With no windows, all
  // focus calls are inert and focused_window() returns nullptr.
  void focus_next_window();
  void focus_previous_window();
  void focus_window(Window& window);
  Window* focused_window();

  // Event routing (Funky's handle_window_event parity):
  // navigation keys move the FOCUSED window — cursor keys scroll or move
  // its cursor, page keys jump by a band, HOME/END and CTRL_HOME/CTRL_END
  // go to the edges; a mouse click focuses the window under it (button
  // hit-tests arrived with the title-bar work). Returns true when the event was
  // consumed; false means pass-through — the app handles it itself (the C.X3
  // ruling: consumption is visible at the call site, not in a query accessor).
  // Wheel events need no special case here: the term layer already
  // promotes them to CURSOR_UP/CURSOR_DOWN keys (B.2), so scrolling with
  // the wheel IS key routing — Funky's single-stream model.
  bool handle_event(const io::event& event);

  // Pure render pass: first detect a terminal resize and
  // relayout when the bounds changed; then — when a mutation left
  // the manager not up to date — run the scroll-follow check
  // (check_contents, Funky parity) over every window; then restore the
  // footprints of overlays that went away or moved (v1's content cells
  // have no repaint source — the clean-slate clear is what restoration
  // can be); then paint each window's title bar into the Canvas in
  // column order (pane by pane, bands top-to-bottom — disjoint geometry
  // since the flat pane model, so windows no longer paint over each
  // other) and return the Terminal's escape diff. An empty string means
  // nothing changed — the app skips the write.
  std::string update();

 private:
  // Ownership guard (close_window/focus_window precedent): the window must
  // be a live window of this manager; foreign pointers throw
  // std::invalid_argument. Shared by every operation taking a Window&;
  // `operation` names the caller in the message (the existing throws'
  // shape).
  void require_owned_window(const Window& window, const char* operation) const;

  // The pane whose band stack holds the window (derived by scan — the
  // membership lives in the panes and the root pane, so no second store
  // exists to drift). Every live window is in exactly one stack:
  // create_window joins its container's, remove_pane reabsorbs before
  // erasing, close_window scrubs. The root pane counts whenever the
  // desktop has no explicit panes (flat-stack mode).
  Pane& pane_containing(const Window& window);

  // Membership guard for the column operations: the pane must be one of
  // this desktop's columns (compared by address — unique_ptr storage).
  bool owns_pane(const Pane& pane) const;

  // Re-normalise the panes' per-mille shares so they sum to exactly
  // 1000 after a structural change (add_pane / remove_pane): existing
  // panes keep their proportions, the remainder lands in the LAST entry
  // (PaneLayout's rule — integer cells always sum exactly). A fresh
  // single-pane desktop normalises to the whole.
  void renormalize_shares();

  // The layout units this pass paints: the explicit panes when the
  // desktop has columns, else the root pane alone (flat-stack mode).
  // Reading order = left to right. Panes are never mutated here; the
  // relayout derives their rectangles and band stacks.
  std::vector<Pane*> layout_units();

  // Chrome helpers. message_height is calc_message_height's
  // accounting: shown messages' heights sum; else the default's; else 0.
  // message_line_count splits on line feeds (defined text >= 1 line).
  // remove_outdated_messages drops expired entries (steady clock) and
  // reports whether the list changed — a change re-derives the layout.
  int message_height() const;
  static int message_line_count(const std::string& text);
  bool remove_outdated_messages();
  void paint_messages() const;
  void paint_message_lines(const std::string& text, int first_row) const;

  // The top band: row 0 carries the menu labels left-aligned and
  // the status right-aligned (BLACK on VERY_LIGHT_GREY, Funky's
  // draw_status/draw_menus); the row is cleared ONCE when either exists —
  // one clear per band, Funky's $draw_menus_and_status shape. The open
  // popup paints LAST over everything (an overlay, never clipped by the
  // window region): thick-box border + items with their shortcut letters
  // RED (Funky's draw_thick_border code points; the colour-darkened shadow
  // strip is deferred — it needs a darken helper no fkcpp layer has yet).
  void paint_top_band() const;
  void paint_open_menu_popup() const;

  // The modal dialog (Funky's $draw_dialog sequence): the box clears in
  // the scheme's background, the thick border draws around it, the title
  // centres ON the top border row (overwriting border cells — Funky's
  // commented-out clear kept: no gap), and the content walks from the
  // origin at (+3 columns, +2 rows): text lines draw as-is; radio groups
  // paint their label row (when present) and one row per option marked
  // with Funky's filled/hollow circle pair. The focused option's row
  // inverts the scheme's pair — Funky emphasizes focus by lightening the
  // widget's clear colour there (a mix toward white/black); with no
  // darken/lighten helper in fkcpp yet, scheme-inversion is the emphasis
  // (flagged deviation). The shadow strip stays deferred with the menu
  // popup's (no darken helper yet). Geometry is Funky's layout_dialog
  // centring: longest line + 6 by ROW count + 4, centred on the terminal.
  void paint_dialog() const;
  PaneRect dialog_rect(const Dialog& dialog_content) const;

  // The dialog widget key machinery (Funky's dialog branch of
  // window_manager.fky handle_key_press): TAB/SHIFT_TABULATOR move the
  // focus through every focusable widget in content order (radio options
  // AND button-row buttons — both are individually focusable in Funky),
  // wrapping at both ends; SPACE or ENTER activates the focused widget —
  // an option writes its choice immediately (Funky's field write), a
  // button fires its callback and closes (close BEFORE the callback, the
  // menu path's rule). A printable letter equal to a displayed button's
  // shortcut fires that button regardless of focus (Funky's
  // get_rectangle_by_key route). All are no-ops when the content holds no
  // widgets. Everything else stays swallowed by the modal grab.
  void move_dialog_focus(int step);
  void activate_focused_dialog_widget();
  void activate_dialog_button_by_shortcut(int key_code);

  // The dialog mouse routing (Funky's handle_mouse_click dialog branch): a
  // press inside the box hit-tests the content rows; a hit on a radio
  // option focuses it AND selects it (Funky sets the focused rectangle to
  // the clicked widget, then runs its click handler — the radio's is the
  // SPACE handler). Text lines and labels are not widgets: hits there do
  // nothing (simplification — Funky would park the focus rectangle on a
  // non-focusable label; invisible in practice since our focus tracks
  // options only). Clicks outside the box, releases, and hits on chrome
  // are swallowed no-ops; every mouse event stays consumed either way
  // (the modal lock). The button identity is ignored — Funky's wire
  // reports no button distinction for dialog clicks.
  void handle_dialog_click(const term::MouseEvent& mouse);

  // Put a dialog into the display slot with its focus initialized (the
  // single path open_dialog and close_dialog's queue-advance share —
  // Funky's create_dialog focusing the first focusable widget).
  void display_new_dialog(Dialog displayed);

  // The closed-rectangle thick border both overlays share (menu popup and
  // dialog): corners + one-cell-thick edges in the terminal's CURRENT
  // colours — callers set the pair first. Funky's draw_thick_border code
  // points; canvas bounds-checking clips boxes hanging off the edge.
  void paint_box_border(const PaneRect& box) const;

  // The single dialog slot (Funky's dialog_of — one at a time; creating
  // replaces). Public API mutates it through open/close_dialog.
  std::optional<Dialog> dialog;

  // The footprints the last update() painted an overlay into:
  // when the popup or dialog goes away or moves, its old cells have no
  // repaint source in v1 (window content belongs to whoever wrote it —
  // the clean-slate-at-creation contract, pinned by the minimized-band
  // test), so update() clears a departed footprint back to the Canvas
  // defaults. Once widgets exist they repaint window content every pass and
  // the residue self-heals; until then this is what keeps closed menus
  // and dialogs from leaving garbage over the bands beneath.
  std::optional<PaneRect> last_popup_footprint;
  std::optional<PaneRect> last_dialog_footprint;

  // Clear one departed overlay footprint (callers gate on the record).
  void clear_stale_overlay_footprint(const PaneRect& footprint) const;

  // Menu key routing (handle_event's menu branch — chrome grabs input
  // before window navigation, Funky's handle_event order): an open popup
  // consumes ESC (close) and its items' shortcut letters (fire + close);
  // otherwise ALT + a menu title's first letter opens/switches popups.
  // Returns true when the key was consumed.
  bool handle_menu_key(const term::KeyEvent& key);

  // The menu mouse routing (Funky's handle_mouse_click menu branch, which
  // runs ahead of the window hit-test): on the BAR row every press is menu
  // business — a title span toggles its popup (closes it when already open)
  // or switches to another menu's; gaps and margins consume the click with
  // no action (Funky's branch always returns consumed). With a popup open,
  // a press on an item row closes it and fires that item (close BEFORE the
  // callback — the keyboard path's rule); inside but off-item consumes with
  // the popup staying open; OUTSIDE closes the popup AND returns not-
  // consumed so the same click falls through to the window hit-test (Funky
  // runs handle_windows after the close). Releases and a missing bar are
  // never menu business. Returns true when the click was consumed.
  bool handle_menu_mouse_click(const term::MouseEvent& mouse);

  // Funky's create_menu shortcut assignment (window_manager.fky:2668-2740)
  // transcribed: per menu, scan each label lower-cased; a word-start letter
  // (position 1 or after a space) that no earlier item took wins IMMEDIATELY
  // (Funky's break); otherwise the first unused letter is kept as fallback
  // and the scan continues (a later word start still outranks it). Letters
  // already assigned within this menu are never reused; an item whose every
  // letter is taken gets '\0' (no shortcut). v1 scope: ASCII letters only —
  // non-ASCII bytes in labels are never candidates. One MenuShortcut per
  // item, assignment order.
  static std::vector<MenuShortcut> assign_menu_shortcuts(
      const std::vector<MenuItem>& items);

  // The popup's canvas rectangle for a menu at its bar column: border box
  // [column .. column + label_width + 3] × [row 1 .. row 1 + items + 1] —
  // Funky's create_menu(wm x 2 content) geometry in 0-based cells.
  static PaneRect popup_rect_for(const Menu& menu, int bar_column);

  // The menu's label column on row 0 — the $x walk of Funky's draw_menus
  // (earlier titles' widths + their separating blank columns).
  int bar_column_of_menu(int index) const;

  std::vector<Menu> menus;
  int open_menu_index = -1;      // -1 = no popup open (the bar stays inert)
  int open_menu_bar_column = 0;  // the open menu's label column on row 0

  // One shown message: identity, expiry instant, and its (multi-line)
  // text. show_message with a known id REPLACES the entry (Funky filters
  // the old one first); the list keeps insertion order — the draw walk's
  // stacking order.
  struct shown_message {
    int id = 0;
    std::chrono::steady_clock::time_point expiry;
    std::string text;
  };

  // A message or status is DEFINED exactly when its string is non-empty —
  // the empty-string-means-clear rule collapses Funky's defined/undefined
  // screen distinction into one visible condition.
  std::optional<std::string> default_message;
  std::vector<shown_message> messages;
  std::optional<std::string> status;

  // Derive every pane rectangle from the current terminal bounds and lay
  // out each unit's window bands (the flat model's columns — or the root
  // pane alone in flat-stack mode). Called after every structural change
  // so geometry is never stale between passes, and from update() when the
  // terminal was resized underneath (Funky's update_size parity: a resize
  // re-derives everything from scratch; the per-mille shares keep the
  // columns proportional across the new bounds).
  void relayout();

  // The window region: the terminal minus the chrome insets (top row when
  // menus or status exist, bottom rows for the message line). The panes
  // only ever see what is left; set_pane_width converts cell requests
  // against it.
  PaneRect current_window_region() const;

  // Paint one window: focus-tinted title bar (always present, even
  // minimized) + content band. Title-bar colours follow Funky's
  // $update_everything (window_manager.fky:600-680): focused
  // TITLE_BAR_FOCUSED_COLOUR, unfocused TITLE_BAR_UNFOCUSED_COLOUR, black
  // text, attributes cleared, title left-aligned at the window's x.
  //
  // Title-bar buttons (Funky's do_show_mouse_ui): when mouse reporting
  // is enabled, the window's button set (derived from its size state) draws
  // right-aligned on the title row, each glyph separated by a blank column.
  void paint_window(Window& window) const;

  // The window's scrollbars (Funky's $draw_scrollbars, window_manager.
  // fky:745-773): the vertical bar in the 2 reserved columns right of the
  // content viewport, the horizontal bar in the reserved row below it,
  // both painted by the slider primitives (transcriptions of Funky's
  // draw_vertical_slider / draw_horizontal_slider). The corner where both
  // meet clears WHITE (Funky parity). Minimized windows have no viewport —
  // paint_window skips them.
  void paint_window_scrollbars(Window& window) const;

  // The pane borders (settled 2026-12-31): the 1-cell gutters carved at
  // every internal-split boundary, painted AFTER all window bands and
  // BEFORE the menu bar / messages / popups / dialogs. That placement IS
  // the ruling: borders are the bottom-most layer together with window
  // contents — menus and dialog boxes may overdraw them; window contents
  // never can (a gutter belongs to no pane's rectangle). The rule glyph
  // follows the split axis: │ down a vertical divider's column, ─ across
  // a horizontal one.
  void paint_pane_dividers() const;

  // The button set for a window's current size state (Funky's
  // $update_windows, window_manager.fky:369-385): normal → all three,
  // minimized → enlarge+close, maximized → shrink+close. Derived, never
  // stored — the size state is the single source of truth.
  static std::vector<window_button> title_bar_buttons_for(const Window& window);

  // The leftmost cell of the title-row icon run: right-aligned at the
  // band's right edge (x+width) in BOTH scrollbar states — Funky's
  // content-width model excludes the strip, fkcpp's window.width includes
  // it. The paint and the hit-test both derive from here so they can never
  // disagree.
  static int title_bar_button_run_start(const Window& window);

  // The button hit-test (Funky's handle_windows title-row branch): a
  // press on the title row scans the right-aligned icon run — each button
  // owns a slot of fullwidth glyph (2 cells) + separator, the run starting
  // at title_bar_button_run_start — and runs the hit button's action:
  // enlarge / shrink call the WM operations; CLOSE closes the window
  // DIRECTLY (flagged deviation: Funky emits a KEY_PRESS the app handles;
  // fkcpp's WM holds no io to emit through, and v1 apps own no per-window
  // close policy). A title-row press that hits no button focuses the window
  // (Funky parity — button hits do NOT change focus). Only runs with mouse
  // reporting enabled: without it no buttons are painted, and keeping the
  // click gate equal to the paint gate keeps what is seen what is clickable
  // (Funky's hit-test is formally ungated but unreachable without reporting
  // — no events ever arrive). Returns true when the press was consumed.
  bool handle_title_bar_button_click(const term::MouseEvent& mouse,
                                     Window& window);

  // The scrollbar click-to-scroll (Funky's handle_windows cond arms,
  // window_manager.fky:2352-2434): a press on a bar's strip jumps the
  // scroll position proportionally to where on the track it landed — no
  // dragging in Funky either (single-press arms; the knob indicates).
  // Cursor-bearing windows move the CURSOR to the clicked proportion
  // instead (Funky's sub-branch); cursor-less windows set the offset.
  // Both formulas round-to-nearest then +1 (Funky's 1-based offsets).
  // Degenerate tracks (divider <= 0) leave the state untouched — Funky
  // errors on its divide-by-zero there; the C7b guard class. Returns
  // whether a bar's strip took the press (the caller's focus stands
  // either way — Funky focuses before the cond).
  bool handle_scrollbar_click(const term::MouseEvent& mouse, Window& window);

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

  // The flat pane model (Michael's ruling, 2026-12-31): explicit columns
  // of the desktop. Empty = flat-stack mode, where the root pane IS the
  // single area (Funky's stack). Windows live in band stacks:
  // create_window places them via their container, remove_pane reabsorbs
  // before erasing, close_window scrubs. A Pane& stays valid until
  // remove_pane erases it (unique_ptr storage — appending or removing
  // other panes never moves the objects).
  std::vector<std::unique_ptr<Pane>> panes;

  // The desktop's single area: the wm-as-container target and the
  // flat-stack band stack. Laid out over the whole window region while
  // `panes` is empty; unused otherwise (creation through the manager
  // then throws — placement must name a pane).
  Pane root_pane;

  // The terminal bounds the desktop was last laid out for — relayout() keeps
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

  // Status-band background — Funky parity (basic/io/colours.fky:65,
  // VERY_LIGHT_GREY '@0xe0e0e0;'). The value now lives in term's palette
  // (the slider tracks share it — the promotion this comment anticipated);
  // the role name stays for the band's paint sites.
  static constexpr uint32_t STATUS_BAND_COLOUR = term::VERY_LIGHT_GREY;
};

}  // namespace fkcpp::wm
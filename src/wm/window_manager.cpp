#include <fkcpp/wm/window_manager.hpp>

#include <algorithm>  // std::find_if / std::any_of / std::min / std::max / std::count
#include <chrono>     // steady_clock — message expiry (R6)
#include <cstddef>    // std::size_t
#include <iterator>   // std::next / std::prev / std::distance
#include <stdexcept>  // std::invalid_argument

#include <fkcpp/color.hpp>  // BLACK for the title-bar text
#include <fkcpp/keys.hpp>   // KeyEvent / MouseEvent / KC (routing types)
#include <fkcpp/wm/band_layout.hpp>  // layout_leaf_bands (leaf band geometry)

namespace fkcpp::wm {

Window& WindowManager::create_window(const std::string& title) {
  // The degenerate placement: every window starts in the root leaf (Funky's
  // flat stack). Apps that split the screen place windows with
  // create_window_in_pane.
  return create_window_in_pane(pane_tree.root_handle(), title);
}

Window& WindowManager::create_window_in_pane(const PaneHandle& pane,
                                             const std::string& title) {
  // Validate BEFORE any side effect: the handle must resolve in this
  // manager's tree (stale/null throw — the ownership-guard precedent) and
  // address a LEAF (only leaves hold bands; an internal handle addresses a
  // split container, which has no band stack of its own).
  PaneNode& target_leaf = pane_tree.node_at(pane);
  if (!target_leaf.is_leaf()) {
    throw std::invalid_argument(
        "create_window_in_pane: only leaf panes hold windows — the handle "
        "addresses a split container");
  }

  // unique_ptr(new ...) rather than make_unique: the Window constructor is
  // private (only the owning manager builds windows), and make_unique's
  // `new` would run inside <memory> where the friendship does not reach —
  // in C terms, this is the malloc whose ownership transfers immediately.
  std::unique_ptr<Window> window(new Window(title));
  target_leaf.window_bands.push_back(window.get());
  windows.push_back(std::move(window));
  // The new window takes focus (Funky parity: creating a window makes it
  // the active one — window_manager.fky's create path).
  focused = windows.back().get();
  relayout();

  // Clean slate across the WHOLE canvas, ONCE at creation: bands shift on
  // every structural change, so cells left by an earlier layout are not
  // necessarily covered by the new one (a shrunk stack or a closed window
  // would otherwise leak stale rows). Later updates do NOT re-clear — the
  // Canvas holds the desired state between passes (the Terminal two-buffer
  // contract), and from C8 on each band belongs to its window's widget.
  terminal.set_fg_color(term::DEFAULT_FG_COLOR);
  terminal.set_bg_color(term::DEFAULT_BG_COLOR);
  terminal.clear_text_attributes();
  terminal.clear_region(0, 0, terminal.width, terminal.height);
  return *focused;
}

void WindowManager::close_window(Window& window) {
  auto window_it =
      std::find_if(windows.begin(), windows.end(),
                   [&window](const std::unique_ptr<Window>& owned_window) {
                     return owned_window.get() == &window;
                   });
  if (window_it == windows.end()) {
    throw std::invalid_argument(
        "close_window: the window is not owned by this manager");
  }
  const std::size_t closed_index =
      static_cast<std::size_t>(std::distance(windows.begin(), window_it));
  if (focused == &window) {
    // Focus moves to the successor, wrapping to the first window; closing
    // the last window leaves no focus (§C.4: exactly one focused window
    // WHILE windows exist).
    if (windows.size() == 1) {
      focused = nullptr;
    } else {
      const std::size_t successor =
          closed_index + 1 < windows.size() ? closed_index + 1 : 0;
      focused = windows[successor].get();
    }
  }
  // Scrub the closed window from every leaf's band stack (the panes hold
  // non-owning Window* — governance §C.4) BEFORE erasing, then relayout so
  // the surviving bands re-stack over the freed rows. Structural change:
  // eager like create_window's.
  std::vector<PaneNode*> leaves;
  pane_tree.collect_leaves(leaves);
  for (PaneNode* leaf : leaves) {
    auto& bands = leaf->window_bands;
    bands.erase(std::remove(bands.begin(), bands.end(), &window), bands.end());
  }
  windows.erase(window_it);
  relayout();
}

void WindowManager::focus_next_window() {
  if (windows.empty()) {
    return;  // nothing to focus — inert, not an error
  }
  auto current_it =
      std::find_if(windows.begin(), windows.end(),
                   [this](const std::unique_ptr<Window>& owned_window) {
                     return owned_window.get() == focused;
                   });
  ++current_it;
  if (current_it == windows.end()) {
    current_it = windows.begin();  // wrap around (Funky cycling)
  }
  focused = current_it->get();
}

void WindowManager::focus_previous_window() {
  if (windows.empty()) {
    return;
  }
  auto current_it =
      std::find_if(windows.begin(), windows.end(),
                   [this](const std::unique_ptr<Window>& owned_window) {
                     return owned_window.get() == focused;
                   });
  if (current_it == windows.begin()) {
    focused = windows.back().get();  // wrap around
  } else {
    focused = std::prev(current_it)->get();
  }
}

void WindowManager::focus_window(Window& window) {
  require_owned_window(window, "focus_window");
  focused = &window;
}

Window* WindowManager::focused_window() { return focused; }

// ============================================================================
// Size-state operations (R3 — Funky shrink/enlarge, adapted to the tree)
// ============================================================================

void WindowManager::shrink(Window& window) {
  require_owned_window(window, "shrink");
  if (window.size_state == window_size_state::minimized) {
    return;  // already minimized — Funky's no-op branch
  }
  window.size_state = window_size_state::minimized;
  relayout();
}

void WindowManager::enlarge(Window& window) {
  require_owned_window(window, "enlarge");
  if (window.size_state == window_size_state::minimized) {
    // Funky's un-minimize branch: restore normal sharing. Funky also
    // clears the WM-level maximized_of here — no fkcpp counterpart: in
    // the tree model maximization is per-pane window state (§C.5
    // generalization), so there is no manager-wide flag to clear.
    window.size_state = window_size_state::normal;
  } else {
    window.size_state = window_size_state::maximized;
    // One maximized window per pane (Funky's single-maximized semantics,
    // scoped to the leaf): de-maximize this pane's other bands. A window
    // maximized in ANOTHER pane is untouched — maximization is per-pane.
    PaneNode& leaf = leaf_containing(window);
    for (Window* band : leaf.window_bands) {
      if (band != &window && band->size_state == window_size_state::maximized) {
        band->size_state = window_size_state::normal;
      }
    }
  }
  relayout();
}

void WindowManager::require_owned_window(const Window& window,
                                         const char* operation) const {
  const bool is_owned =
      std::any_of(windows.begin(), windows.end(),
                  [&window](const std::unique_ptr<Window>& owned_window) {
                    return owned_window.get() == &window;
                  });
  if (!is_owned) {
    throw std::invalid_argument(std::string(operation) +
                                ": the window is not owned by this manager");
  }
}

PaneNode& WindowManager::leaf_containing(const Window& window) {
  // Derived by scan — the tree stores the membership (window_bands), so no
  // second store exists to drift out of sync.
  std::vector<PaneNode*> leaves;
  pane_tree.collect_leaves(leaves);
  for (PaneNode* leaf : leaves) {
    if (std::find(leaf->window_bands.begin(), leaf->window_bands.end(),
                  &window) != leaf->window_bands.end()) {
      return *leaf;
    }
  }
  // Unreachable under the tree's invariants (every live window sits in
  // exactly one leaf: create joins, split moves whole lists, close scrubs
  // before erasing) — the last-resort path for a broken invariant says so.
  throw std::logic_error(
      "leaf_containing: no leaf holds the window — tree invariant violated");
}

// ============================================================================
// Pane operations (R2 — concept §C.5's sketch surface, WM-routed)
// ============================================================================

PaneHandle WindowManager::root_handle() const {
  return pane_tree.root_handle();
}

PaneHandle WindowManager::split_pane(const PaneHandle& pane,
                                     split_direction direction) {
  // The tree does the structural maths (leaf → internal node, bands move to
  // the first half, fresh second half returned); the WM adds the layout
  // pass so every rectangle and band geometry is current immediately.
  const PaneHandle second_half = pane_tree.split_pane(pane, direction);
  relayout();
  return second_half;
}

PaneHandle WindowManager::first_child_handle(const PaneHandle& pane) const {
  return pane_tree.first_child_handle(pane);
}

void WindowManager::resize_pane(const PaneHandle& pane, pane_edge edge,
                                int delta_cells) {
  // Facing-edge drags move the per-mille share; no-op cases (outer edge,
  // cross axis, internal pane, root leaf) change nothing — relayout is
  // harmless either way and keeps the rule one visible line.
  pane_tree.resize_pane(pane, edge, delta_cells);
  relayout();
}

void WindowManager::close_pane(const PaneHandle& pane) {
  PaneNode& node =
      pane_tree.node_at(pane);  // stale/null → throw (guard precedent)
  if (node.pane_identity() == pane_tree.root_handle().pane_identity()) {
    // WM policy: the root pane is permanent — the tree's own root-close
    // path (promote-or-empty) stays internal. Close the root's windows
    // instead; a tree that still needs restructuring keeps at least its
    // root leaf for future creations.
    throw std::invalid_argument(
        "close_pane: the root pane is permanent — close its windows instead");
  }

  // The dying part: a leaf closes itself; an internal node dissolves into
  // its FIRST child, so the SECOND half is what dies with it. Detach those
  // bands first (tree order) — the WM policy: closing a pane never
  // destroys windows (the tree's bare close_pane would throw on a leaf
  // with bands and silently drop an internal node's second half).
  std::vector<Window*> reabsorbed;
  if (node.is_leaf()) {
    detach_subtree_bands(node, reabsorbed);
  } else {
    detach_subtree_bands(*node.second_child, reabsorbed);
  }

  // The tree splices the survivor up over the closed node's region and
  // returns its handle (non-null for every non-root close). The reabsorbed
  // bands land in the successor subtree's leftmost leaf, appended after
  // whatever it already holds.
  const PaneHandle successor = pane_tree.close_pane(pane);
  PaneNode& successor_node = pane_tree.node_at(successor);
  std::vector<Window*>& target_bands =
      first_leaf_of(successor_node).window_bands;
  target_bands.insert(target_bands.end(), reabsorbed.begin(), reabsorbed.end());
  relayout();
}

void WindowManager::detach_subtree_bands(PaneNode& node,
                                         std::vector<Window*>& out) {
  if (node.is_leaf()) {
    for (Window* band : node.window_bands) {
      out.push_back(band);
    }
    node.window_bands.clear();
    return;
  }
  detach_subtree_bands(*node.first_child, out);
  detach_subtree_bands(*node.second_child, out);
}

PaneNode& WindowManager::first_leaf_of(PaneNode& node) {
  // Leftmost descent: first child before second at every level — the same
  // reading order collect_leaves walks, so "first leaf" means what it says.
  PaneNode* current = &node;
  while (!current->is_leaf()) {
    current = current->first_child.get();
  }
  return *current;
}

// ============================================================================
// Message line + status (R6 — concept §6.5; Funky's accounting ported)
// ============================================================================

void WindowManager::set_default_message(const std::string& text) {
  if (text.empty()) {
    default_message.reset();  // empty clears — the one defined-rule
  } else {
    default_message = text;
  }
  relayout();  // the bottom band's height may have changed
}

void WindowManager::show_message(int id, int timeout_seconds,
                                 const std::string& text) {
  if (text.empty()) {
    remove_message(id);  // an empty text is a removal, not a blank message
    return;
  }
  // Funky's replace-first (show_message's filter step): a known id drops
  // its old entry before the new one is pushed.
  std::erase_if(messages, [id](const shown_message& message) {
    return message.id == id;
  });
  messages.push_back(shown_message{
      id,
      std::chrono::steady_clock::now() + std::chrono::seconds(timeout_seconds),
      text});
  relayout();
}

void WindowManager::remove_message(int id) {
  const std::size_t count_before = messages.size();
  std::erase_if(messages, [id](const shown_message& message) {
    return message.id == id;
  });
  if (messages.size() != count_before) {
    relayout();
  }
  // Nothing removed: Funky's remove_message returns the wm unchanged —
  // a silent no-op, not an error.
}

void WindowManager::set_status(const std::string& status_text) {
  if (status_text.empty()) {
    status.reset();  // empty clears — the one defined-rule
  } else {
    status = status_text;
  }
  relayout();  // the top band's row appears or disappears
}

int WindowManager::message_height() const {
  // calc_message_height parity (window_manager.fky:1115-1126): messages
  // present → their heights SUM; else the default's height; else nothing.
  if (!messages.empty()) {
    int total = 0;
    for (const shown_message& message : messages) {
      total += message_line_count(message.text);
    }
    return total;
  }
  if (default_message.has_value()) {
    return message_line_count(*default_message);
  }
  return 0;
}

int WindowManager::message_line_count(const std::string& text) {
  // Defined text is at least one line; a trailing feed opens a final empty
  // line (the screen-copy semantics Funky's heights carry). Callers only
  // pass defined (non-empty) text — the empty rule lives at the API edge.
  return 1 + static_cast<int>(std::count(text.begin(), text.end(), '\n'));
}

bool WindowManager::remove_outdated_messages() {
  // Expiry semantics, Funky's remove_outdated_messages (window_manager.
  // fky:2744-2760): an entry survives while its expiry is STRICTLY AFTER
  // the current time — timeout 0 expires at once, deterministically. The
  // clock is the steady one (the WM holds no io to pull time from); a
  // removal re-derives the layout's bottom band.
  const auto now = std::chrono::steady_clock::now();
  const std::size_t count_before = messages.size();
  std::erase_if(messages, [now](const shown_message& message) {
    return !(message.expiry > now);
  });
  return messages.size() != count_before;
}

void WindowManager::paint_messages() const {
  // Bottom band, Funky's draw_messages walk (window_manager.fky:776-803):
  // shown messages stack top-to-bottom from the band's first row; with
  // none shown, the default message occupies the band alone. Each line is
  // cleared before it is drawn so a shorter successor leaves no stale
  // cells of a longer one. v1 has no per-message colours (Funky's screens
  // carry their own) — the clean-slate defaults serve until widgets make
  // styled content a reality.
  const int height = message_height();
  if (height <= 0) {
    return;  // no band: nothing to paint, nothing to clear
  }
  terminal.set_fg_color(term::DEFAULT_FG_COLOR);
  terminal.set_bg_color(term::DEFAULT_BG_COLOR);
  terminal.clear_text_attributes();

  int y = terminal.height - height;  // 0-based first row of the band
  for (const shown_message& message : messages) {
    paint_message_lines(message.text, y);
    y += message_line_count(message.text);
  }
  if (messages.empty() && default_message.has_value()) {
    paint_message_lines(*default_message, y);
  }
}

void WindowManager::paint_message_lines(const std::string& text,
                                        int first_row) const {
  // One line-feed-separated block starting at first_row; the CALLER owns
  // the walking variable (it advances by the block's height for the next
  // one — Funky's draw_messages y += h walk).
  int y = first_row;
  std::size_t line_start = 0;
  while (true) {
    const std::size_t feed = text.find('\n', line_start);
    const std::string line =
        text.substr(line_start, feed == std::string::npos ? std::string::npos
                                                          : feed - line_start);
    terminal.clear_region(0, y, terminal.width, 1);
    terminal.draw_text(0, y, line);
    if (feed == std::string::npos) {
      return;
    }
    line_start = feed + 1;
    ++y;
  }
}

void WindowManager::paint_status() const {
  // Top band, Funky's draw_status (window_manager.fky:813-820): the text
  // right-aligns on row 0 in BLACK over VERY_LIGHT_GREY; the row is
  // cleared first so a shorter status leaves no stale cells. C4b adds the
  // menu labels to this row — the clear stays shared.
  if (!status.has_value()) {
    return;
  }
  terminal.set_bg_color(STATUS_BAND_COLOUR);
  terminal.set_fg_color(term::BLACK);
  terminal.clear_text_attributes();
  terminal.clear_region(0, 0, terminal.width, 1);
  const int text_x =
      std::max(0, terminal.width - static_cast<int>(status->size()));
  terminal.draw_text(text_x, 0, *status);
}

// ============================================================================
// Event routing (concept §C.6 — Funky handle_window_event parity)
// ============================================================================

bool WindowManager::handle_event(const io::event& event) {
  if (event.type == io::key_event_type) {
    const auto* key = static_cast<const term::KeyEvent*>(&event);
    Window* target = focused;
    if (target == nullptr) {
      return false;  // no window: nothing consumes navigation
    }
    switch (key->code) {
      case term::KC::CURSOR_LEFT:
        move_left(*target);
        return true;
      case term::KC::CURSOR_RIGHT:
        move_right(*target);
        return true;
      case term::KC::CURSOR_UP:
        move_up(*target);
        return true;
      case term::KC::CURSOR_DOWN:
        move_down(*target);
        return true;
      case term::KC::PAGE_UP:
        move_page_up(*target);
        return true;
      case term::KC::PAGE_DOWN:
        move_page_down(*target);
        return true;
      case term::KC::HOME:
        move_home(*target);
        return true;
      case term::KC::END:
        move_end(*target);
        return true;
      case term::KC::CTRL_HOME:
        move_top(*target);
        return true;
      case term::KC::CTRL_END:
        move_bottom(*target);
        return true;
      default:
        return false;  // pass-through — the app handles its own keys
    }
  }

  if (event.type == io::mouse_event_type) {
    const auto* mouse = static_cast<const term::MouseEvent*>(&event);
    // Click-to-focus (R5, Funky handle_windows' hit-test): a press inside a
    // window's rectangle focuses it. Coordinates arrive 1-based from the
    // wire; window geometry is 0-based canvas space, so the comparison
    // converts once here. Button hit-tests (ENLARGE/SHRINK/CLOSE) and
    // scrollbars belong to C6/C7 — for now every in-rect press focuses.
    if (mouse->released || windows.empty()) {
      return false;  // releases carry no focus change; nothing to hit
    }
    const int column = mouse->x - 1;
    const int row = mouse->y - 1;
    for (auto& owned_window : windows) {
      Window& candidate = *owned_window;
      if (column >= candidate.x && column < candidate.x + candidate.width &&
          row >= candidate.y && row < candidate.y + candidate.height) {
        focus_window(candidate);
        return true;
      }
    }
    return false;  // click outside every window: pass-through
  }

  return false;  // other event types are never WM business
}

// ============================================================================
// The ten move operations (Funky window_manager.fky:1240-1545)
// ============================================================================
//
// Every function follows Funky's two branches: a window WITH a cursor moves
// the cursor within the content bounds; a window WITHOUT one scrolls the
// band (first_visible_row/column). Coordinates are Funky's 1-based logical
// content space (Window's field docs); mutations clear up_to_date so the
// next update() re-runs scroll-follow. The band size is the canvas height
// minus the title row (R3: content starts at y+1).

namespace {

int band_height_of(const Window& window) {
  return std::max(0, window.height - 1);
}

int band_width_of(const Window& window) { return std::max(0, window.width); }

}  // namespace

void WindowManager::move_left(Window& window) {
  if (window.cursor_column.has_value()) {
    if (*window.cursor_column <= 1) {
      return;  // Funky: cursor_x <= 1 is the top/left bound — no-op
    }
    *window.cursor_column -= 1;
    up_to_date = false;
    return;
  }
  if (window.first_visible_column > 1) {
    window.first_visible_column -= 1;
    up_to_date = false;
  }
}

void WindowManager::move_right(Window& window) {
  if (window.cursor_column.has_value()) {
    // Funky's quirk, kept verbatim: the cursor may run ten columns past
    // the wider of content and inbounds width (window_manager.fky's
    // `max(content_width inbounds_width)+10`) — typing room at line ends.
    // DEVIATION (flagged): Funky's second term is the window's dedicated
    // inbounds_width_of field (default 80, set from content); fkcpp has no
    // inbounds field until content widgets land (C8), so the band width
    // stands in for it here. Revisit when TextWidget defines real extents.
    const int max_x = std::max(window.content_width, window.width) + 10;
    if (*window.cursor_column < max_x) {
      *window.cursor_column += 1;
      up_to_date = false;
    }
    return;
  }
  if (window.first_visible_column + band_width_of(window) <=
      window.content_width) {
    window.first_visible_column += 1;
    up_to_date = false;
  }
}

void WindowManager::move_up(Window& window) {
  if (window.cursor_row.has_value()) {
    if (*window.cursor_row <= 1) {
      return;
    }
    *window.cursor_row -= 1;
    up_to_date = false;
    return;
  }
  if (window.first_visible_row > 1) {
    window.first_visible_row -= 1;
    up_to_date = false;
  }
}

void WindowManager::move_down(Window& window) {
  if (window.cursor_row.has_value()) {
    if (*window.cursor_row >= window.content_height) {
      return;  // Funky: cursor_y >= content height is the bottom bound
    }
    *window.cursor_row += 1;
    up_to_date = false;
    return;
  }
  if (window.first_visible_row + band_height_of(window) <=
      window.content_height) {
    window.first_visible_row += 1;
    up_to_date = false;
  }
}

void WindowManager::move_page_up(Window& window) {
  const int band = band_height_of(window);
  if (window.cursor_row.has_value()) {
    if (*window.cursor_row <= 1) {
      return;
    }
    window.cursor_row = std::max(1, *window.cursor_row - band);
    up_to_date = false;
    return;
  }
  if (window.first_visible_row > 1) {
    window.first_visible_row = std::max(1, window.first_visible_row - band);
    up_to_date = false;
  }
}

void WindowManager::move_page_down(Window& window) {
  const int band = band_height_of(window);
  if (window.cursor_row.has_value()) {
    if (*window.cursor_row >= window.content_height) {
      return;
    }
    window.cursor_row =
        std::min(window.content_height, *window.cursor_row + band);
    up_to_date = false;
    return;
  }
  if (window.first_visible_row + band <= window.content_height) {
    // Funky's cap: never scroll past content_height+1-band (the last full
    // band position) — window_manager.fky move_page_down.
    window.first_visible_row = std::min(window.content_height + 1 - band,
                                        window.first_visible_row + band);
    up_to_date = false;
  }
}

void WindowManager::move_home(Window& window) {
  window.first_visible_column = 1;
  if (window.cursor_column.has_value()) {
    window.cursor_column = 1;
  }
  up_to_date = false;
}

void WindowManager::move_end(Window& window) {
  if (window.cursor_column.has_value()) {
    // Funky's text-content branch: the cursor goes to the end of its line.
    // With no content buffer yet (widgets arrive in C8) there are no line
    // lengths to read — the faithful stand-in is the content extent's end.
    window.cursor_column = std::max(1, window.content_width);
    up_to_date = false;
    return;
  }
  window.first_visible_column =
      window.content_width - band_width_of(window) + 1;
  // No floor at 1: Funky's move_end transcribes as-is — narrow content can
  // park the offset at or below zero (quirk = spec).
  up_to_date = false;
}

void WindowManager::move_top(Window& window) {
  window.first_visible_row = 1;
  if (window.cursor_row.has_value()) {
    window.cursor_row = 1;
  }
  up_to_date = false;
}

void WindowManager::move_bottom(Window& window) {
  if (window.cursor_row.has_value()) {
    window.cursor_row = window.content_height;
    up_to_date = false;
    return;
  }
  window.first_visible_row = window.content_height - band_height_of(window) + 1;
  // No floor at 1 — same transcription note as move_end.
  up_to_date = false;
}

// ============================================================================
// Scroll-follow (Funky check_contents, window_manager.fky:520-576)
// ============================================================================

void WindowManager::check_contents() {
  for (auto& owned_window : windows) {
    Window& window = *owned_window;
    const int band_height = band_height_of(window);
    const int band_width = band_width_of(window);

    // Vertical: keep cursor_row inside the central (band - 2*margin) zone.
    if (window.cursor_row.has_value()) {
      const int margin = band_height >> 2;  // Funky's 25% margin
      const int top_y = window.first_visible_row + margin;
      if (*window.cursor_row < top_y) {
        window.first_visible_row = std::max(*window.cursor_row - margin, 1);
      } else {
        const int bottom_y =
            window.first_visible_row + band_height - 1 - margin;
        if (*window.cursor_row > bottom_y && bottom_y > 0) {
          const int last_y = window.content_height;
          const int last_visible_row =
              std::max(std::min(*window.cursor_row + margin, last_y),
                       *window.cursor_row);
          window.first_visible_row =
              std::max(last_visible_row - band_height + 1, 1);
        }
      }
    }

    // Horizontal: the same arithmetic on columns (Funky check_column).
    if (window.cursor_column.has_value()) {
      const int margin = band_width >> 2;
      const int left_x = window.first_visible_column + margin;
      if (*window.cursor_column < left_x) {
        window.first_visible_column =
            std::max(*window.cursor_column - margin, 1);
      } else {
        const int right_x =
            window.first_visible_column + band_width - 1 - margin;
        if (*window.cursor_column > right_x && right_x > 0) {
          // Funky bounds this at inbounds_width_of(window); the same
          // stand-in as move_right's DEVIATION note applies until content
          // widgets (C8) define real extents.
          const int last_x = std::max(window.content_width, window.width);
          const int last_visible_column =
              std::max(std::min(*window.cursor_column + margin, last_x),
                       *window.cursor_column);
          window.first_visible_column =
              std::max(last_visible_column - band_width + 1, 1);
        }
      }
    }
  }
}

std::string WindowManager::update() {
  // Message expiry runs FIRST (R6): expired entries change the bottom
  // band's height, so a removal re-derives the layout before anything
  // else. Funky pulls the clock from io per event batch (handle_events'
  // set_time); the WM holds no io (§C.2), so the steady clock decides —
  // flagged mechanism deviation, semantics preserved and strengthened
  // (expiry no longer waits for events).
  if (remove_outdated_messages()) {
    relayout();
  }

  // Resize detection (Funky's update_size parity): the terminal can change
  // size between passes without any WM mutation, so compare the live Canvas
  // bounds against the ones the tree was last laid out for and relayout when
  // they differ. The per-mille shares keep any split proportional across
  // the new bounds.
  const PaneRect current_bounds{0, 0, terminal.width, terminal.height};
  if (current_bounds.x != root_bounds.x || current_bounds.y != root_bounds.y ||
      current_bounds.width != root_bounds.width ||
      current_bounds.height != root_bounds.height) {
    relayout();
  }

  // Funky's prepare_update cycle (window_manager.fky:490-518): when a
  // mutation left the manager not up to date, scroll-follow runs BEFORE
  // painting — the cursor stays visible in the band it was moved into.
  // Layout is eager on structural changes (create/close) and on the resize
  // detected above, so by here every band size is current.
  if (!up_to_date) {
    check_contents();
    up_to_date = true;
  }

  // Paint order = tree order: leaf by leaf (first child before second —
  // collect_leaves' reading order), bands top-to-bottom inside each leaf.
  // Since C3c the rectangles are disjoint, so windows no longer paint over
  // each other. The Terminal's two-buffer diff turns the repaint into a
  // minimal escape stream — unchanged cells emit nothing.
  std::vector<PaneNode*> leaves;
  pane_tree.collect_leaves(leaves);
  for (PaneNode* leaf : leaves) {
    for (Window* window : leaf->window_bands) {
      paint_window(*window);
    }
  }

  // R6 chrome last: the bands are disjoint from the windows by the layout
  // insets, so order is cosmetic — Funky draws messages and menus/status
  // after the windows too ($update_everything's tail).
  paint_status();
  paint_messages();

  // Leave the Canvas in clean-slate drawing state: the title-bar painting
  // used transient colours (BLACK on tint), and widgets like EditWindow
  // render with WHATEVER state is current — leaking the tint into a later
  // app or widget draw would repaint their text on grey-teal. Same
  // philosophy as initialize-implies-clean (§12 ruling), applied to the
  // paint pass: after update() the surface is ready for the next drawer.
  terminal.set_fg_color(term::DEFAULT_FG_COLOR);
  terminal.set_bg_color(term::DEFAULT_BG_COLOR);
  terminal.clear_text_attributes();

  return terminal.update();
}

void WindowManager::relayout() {
  // Derive every rectangle from the live terminal bounds, then lay out each
  // leaf's band stack (C3b's accounting: title rows first, remaining rows
  // distributed evenly, minimized non-focused bands collapsed). root_bounds
  // records the TERMINAL bounds we laid out for — update()'s resize check
  // compares against them. Eager on every structural change, so geometry is
  // never stale between passes.
  root_bounds = PaneRect{0, 0, terminal.width, terminal.height};

  // The R6 bands carve the window region out of the terminal: the top row
  // belongs to the status/menu chrome when either exists (Funky's first_y =
  // 2 condition; C4b adds menus), the bottom rows to the message line
  // (calc_message_height). available_height = height - insets, Funky's
  // arithmetic — the tree only ever sees what is left.
  const int top_inset = status.has_value() ? 1 : 0;
  const int bottom_inset = message_height();
  const int window_height =
      std::max(0, root_bounds.height - top_inset - bottom_inset);
  const PaneRect window_region{0, top_inset, root_bounds.width, window_height};

  pane_tree.relayout_rectangles(window_region);
  std::vector<PaneNode*> leaves;
  pane_tree.collect_leaves(leaves);
  for (PaneNode* leaf : leaves) {
    layout_leaf_bands(leaf->rectangle, leaf->window_bands, focused);
  }
}

void WindowManager::paint_window(Window& window) const {
  // The title bar is the window's top row and ALWAYS present — even
  // minimized (R3: a minimized window shrinks to its title line; Funky's
  // layout keeps the title row for every window). Content starts at y+1
  // ("skip title bar", window_manager.fky:600-680).
  const uint32_t title_bar_colour = focused == &window
                                        ? TITLE_BAR_FOCUSED_COLOUR
                                        : TITLE_BAR_UNFOCUSED_COLOUR;

  // Clear the whole band first so a short title does not leave stale cells
  // from an earlier, longer one (the +2 scrollbar columns of Funky's clear
  // are absent here — v1 has no scrollbars; C7 adds them).
  terminal.set_fg_color(term::BLACK);
  terminal.set_bg_color(title_bar_colour);
  terminal.clear_text_attributes();  // NORMAL attributes (Funky parity)
  terminal.clear_region(window.x, window.y, window.width, 1);

  // Title left-aligned at the window's x. Buttons (ENLARGE/SHRINK/CLOSE)
  // draw only when mouse reporting is enabled (do_show_mouse_ui parity) —
  // deferred to the C6 mouse-integration step by design.
  terminal.draw_text(window.x, window.y, window.title);

  // The content band is NOT touched here: it was cleared at creation (clean
  // slate), and from C8 on the window's widget paints it. A minimized
  // window's layout collapses its band to the title line (R3, C3b's
  // accounting) and the freed rows flow to siblings — but the collapsed
  // band's cells are simply left as they are: clearing them would erase
  // widget content the moment a window shrinks.
}

}  // namespace fkcpp::wm
#include <fkcpp/wm/window_manager.hpp>

#include <algorithm>  // std::find_if / std::any_of / std::min / std::max / std::count
#include <cctype>     // std::tolower (menu shortcut assignment)
#include <chrono>     // steady_clock — message expiry
#include <cmath>      // std::round (the slider knob position — Funky's round)
#include <cstddef>    // std::size_t
#include <iterator>   // std::next / std::prev / std::distance
#include <stdexcept>  // std::invalid_argument
#include <variant>    // std::get_if (dialog content items)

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
  // contract), and once the widget work lands each band belongs to its window's
  // widget.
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
    // the last window leaves no focus (exactly one focused window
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
  // non-owning Window*) BEFORE erasing, then relayout so
  // the surviving bands re-stack over the freed rows. Structural change:
  // eager like create_window's.
  std::vector<PaneNode*> leaves;
  pane_tree.collect_leaves(leaves);
  for (PaneNode* leaf : leaves) {
    auto& bands = leaf->window_bands;
    bands.erase(std::remove(bands.begin(), bands.end(), &window), bands.end());
  }

  // Departure restoration for the window's own cells — the overlay-
  // footprint principle applied to windows: clear the dying band so its
  // title bar leaves no residue when no successor covers it (closing the
  // last window would otherwise freeze its image on the canvas). Content
  // cells are app-owned and get repainted by the app's passes wherever a
  // successor exists; with none, clean slate is what a fresh canvas holds.
  terminal.set_fg_color(term::DEFAULT_FG_COLOR);
  terminal.set_bg_color(term::DEFAULT_BG_COLOR);
  terminal.clear_text_attributes();
  terminal.clear_region(window.x, window.y, window.width, window.height);

  // The notification leaves BEFORE the erase: the callback lives in the
  // dying window (calling it afterwards is use-after-free), and the app's
  // handler must see the final state — pointer gone, bands re-stacked.
  std::function<void()> closing_notification = std::move(window.on_close);
  windows.erase(window_it);
  relayout();
  if (closing_notification) {
    closing_notification();
  }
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
// Size-state operations (Funky shrink/enlarge, adapted to the tree)
// ============================================================================

void WindowManager::shrink(Window& window) {
  require_owned_window(window, "shrink");
  if (window.size_state == window_size_state::MINIMIZED) {
    return;  // already minimized — Funky's no-op branch
  }
  window.size_state = window_size_state::MINIMIZED;
  relayout();
}

void WindowManager::enlarge(Window& window) {
  require_owned_window(window, "enlarge");
  if (window.size_state == window_size_state::MINIMIZED) {
    // Funky's un-minimize branch: restore normal sharing. Funky also
    // clears the WM-level maximized_of here — no fkcpp counterpart: in
    // the tree model maximization is per-pane window state
    // generalization), so there is no manager-wide flag to clear.
    window.size_state = window_size_state::NORMAL;
  } else {
    window.size_state = window_size_state::MAXIMIZED;
    // One maximized window per pane (Funky's single-maximized semantics,
    // scoped to the leaf): de-maximize this pane's other bands. A window
    // maximized in ANOTHER pane is untouched — maximization is per-pane.
    PaneNode& leaf = leaf_containing(window);
    for (Window* band : leaf.window_bands) {
      if (band != &window && band->size_state == window_size_state::MAXIMIZED) {
        band->size_state = window_size_state::NORMAL;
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
// Pane operations (WM-routed over the tree's structure)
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
// Message line + status (Funky's accounting ported)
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

void WindowManager::paint_top_band() const {
  // Row 0 of the canvas is the chrome band, Funky's $draw_menus_and_status
  // shape: cleared ONCE (VERY_LIGHT_GREY) when menus or status exist, then
  // the status right-aligns (draw_status: NORMAL BLACK) and the menu labels
  // run left-aligned (draw_menus: BOLD throughout, first letter RED). With
  // no chrome there is no clear — row 0 keeps its cells (the band simply
  // isn't painted; the rows-keep-cells semantics).
  if (menus.empty() && !status.has_value()) {
    return;
  }
  terminal.set_bg_color(STATUS_BAND_COLOUR);
  terminal.set_fg_color(term::BLACK);
  terminal.clear_text_attributes();
  terminal.clear_region(0, 0, terminal.width, 1);

  if (status.has_value()) {
    const int text_x =
        std::max(0, terminal.width - static_cast<int>(status->size()));
    terminal.draw_text(text_x, 0, *status);
  }

  // Labels: title width + one blank column between them ($x += width+1).
  int x = 0;
  for (const Menu& menu : menus) {
    if (menu.title.empty()) {
      continue;  // a title-less entry has no bar presence (degenerate input)
    }
    terminal.add_text_attributes(term::text_attribute::BOLD);
    // The first letter draws RED — v1 reads it as the ASCII byte it is:
    // non-ASCII titles keep the whole label BLACK (the Alt activation key
    // only exists for a-z anyway; proper first-CODEPOINT painting rides
    // until the widget work's width/decode, same simplification class as the
    // status's byte-width right-align).
    const bool first_letter_ascii =
        static_cast<unsigned char>(menu.title[0]) < 0x80;
    if (first_letter_ascii) {
      terminal.set_fg_color(term::RED);
      terminal.draw_text(
          x, 0, std::u32string(1, static_cast<char32_t>(menu.title[0])));
      terminal.set_fg_color(term::BLACK);
      if (menu.title.size() > 1) {
        terminal.draw_text(x + 1, 0, menu.title.substr(1));
      }
    } else {
      terminal.draw_text(x, 0, menu.title);
    }
    x += static_cast<int>(menu.title.size()) + 1;
  }
  // update()'s clean-slate tail restores NORMAL attributes after the pass —
  // the band's BOLD state never leaks into later drawers (the window-core
  // precedent).
}

void WindowManager::paint_open_menu_popup() const {
  // The open popup paints LAST, over everything: an overlay is never
  // clipped by the window region (Funky's draw order — $draw_menus runs
  // after the windows, the popup over them). Geometry is Funky's
  // create_menu(wm x 2 content) in 0-based cells: border box
  // [column .. column + width + 3] × [1 .. items + 2], items inside with
  // one blank column either side. v1 draws the consistent HEAVY box set
  // (┏ ┓ ┗ ┛ ━ ┃ — every corner carries the heavy weight to match the
  // edges); note the reference's draw_thick_border has no corner glyphs at
  // all — it draws four thick lines whose corners overlap — so the glyph
  // set is fkcpp's consistent rendering of the same thick border. The
  // colour-darkened shadow strip is deferred — it needs a darken helper no
  // fkcpp layer has yet. Canvas ops are bounds-checked, so a popup hanging
  // off the edge clips exactly like Funky's screen ops do.
  if (open_menu_index < 0 ||
      open_menu_index >= static_cast<int>(menus.size())) {
    return;
  }
  const Menu& menu = menus[static_cast<std::size_t>(open_menu_index)];
  const PaneRect box = popup_rect_for(menu, open_menu_bar_column);

  terminal.set_bg_color(STATUS_BAND_COLOUR);
  terminal.set_fg_color(term::BLACK);
  terminal.clear_text_attributes();
  terminal.clear_region(box.x, box.y, box.width, box.height);
  paint_box_border(box);

  // Items: one row each from box.y + 1 (Funky's content copy sits directly
  // under the top border — horizontal padding exists, vertical does not),
  // label BOLD BLACK with the assigned shortcut letter overdrawn BOLD RED
  // at its recorded position (create_menu's item screens). An item without
  // a shortcut is plain. Rows clip at the canvas edge for degenerate boxes.
  terminal.add_text_attributes(term::text_attribute::BOLD);
  for (std::size_t i = 0; i < menu.items.size(); ++i) {
    const int row = box.y + 1 + static_cast<int>(i);
    if (row >= terminal.height) {
      break;
    }
    const MenuItem& item = menu.items[i];
    terminal.set_fg_color(term::BLACK);
    terminal.draw_text(box.x + 2, row, item.label);
    const MenuShortcut shortcut =
        i < menu.shortcuts.size() ? menu.shortcuts[i] : MenuShortcut{};
    if (shortcut.letter != '\0' && shortcut.label_index >= 0 &&
        shortcut.label_index < static_cast<int>(item.label.size())) {
      // Funky redraws label(pos) — the label's ORIGINAL character (upper
      // case and all) in RED at the assigned position; the lower-cased
      // letter is the matching key, not the painted glyph.
      terminal.set_fg_color(term::RED);
      terminal.draw_text(
          box.x + 2 + shortcut.label_index, row,
          std::u32string(
              1, static_cast<char32_t>(item.label[shortcut.label_index])));
    }
  }
}

PaneRect WindowManager::popup_rect_for(const Menu& menu, int bar_column) {
  // Funky's box: width = longest label + 4 (border, blank column, content,
  // blank column, border), height = item count + 2 (border rows above and
  // below the content rows). The left border aligns with the menu's bar
  // column; row 1 sits directly under the chrome band.
  int widest_label = 0;
  for (const MenuItem& item : menu.items) {
    widest_label = std::max(widest_label, static_cast<int>(item.label.size()));
  }
  const int item_count = static_cast<int>(menu.items.size());
  return PaneRect{bar_column, 1, widest_label + 4, item_count + 2};
}

std::vector<MenuShortcut> WindowManager::assign_menu_shortcuts(
    const std::vector<MenuItem>& items) {
  // Funky's create_menu scan, transcribed per item (window_manager.
  // fky:2680-2730): skip letters already assigned within this menu; a
  // WORD-START letter (position 1, or after a space) wins immediately
  // (Funky's break); otherwise the first unused letter is kept as fallback
  // and the scan continues — a later word start still outranks it. An item
  // whose every letter is taken gets '\0' (Funky's '@nul;' entry). v1:
  // ASCII letters are the only candidates; UTF-8 continuation bytes and
  // non-letter ASCII never are (documented limitation; the widget work revisits
  // with proper code-point walking).
  std::vector<MenuShortcut> shortcuts(items.size());
  std::string
      assigned_letters;  // this menu's taken letters (Funky's `shortcuts`)

  for (std::size_t i = 0; i < items.size(); ++i) {
    const std::string& label = items[i].label;
    char word_start_letter = '\0';
    int word_start_index = -1;
    char fallback_letter = '\0';
    int fallback_index = -1;

    for (std::size_t pos = 0; pos < label.size(); ++pos) {
      const unsigned char raw_byte = static_cast<unsigned char>(label[pos]);
      if (raw_byte >= 0x80) {
        continue;  // not an ASCII candidate (v1 scope)
      }
      const char letter =
          static_cast<char>(std::tolower(static_cast<int>(raw_byte)));
      // v1 scope: ASCII letters are the only candidates (post-tolower the
      // range check is complete — digits, spaces and punctuation skip).
      if (letter < 'a' || letter > 'z') {
        continue;
      }
      if (assigned_letters.find(letter) != std::string::npos) {
        continue;  // an earlier item took it
      }
      const bool word_start = pos == 0 || label[pos - 1] == ' ';
      if (word_start) {
        word_start_letter = letter;
        word_start_index = static_cast<int>(pos);
        break;  // Funky: the word start wins immediately
      }
      if (fallback_letter == '\0') {
        fallback_letter = letter;
        fallback_index = static_cast<int>(pos);
        // Funky keeps scanning: a later word start still outranks this.
      }
    }

    if (word_start_letter != '\0') {
      shortcuts[i] = MenuShortcut{word_start_letter, word_start_index};
      assigned_letters.push_back(word_start_letter);
    } else if (fallback_letter != '\0') {
      shortcuts[i] = MenuShortcut{fallback_letter, fallback_index};
      assigned_letters.push_back(fallback_letter);
    } else {
      shortcuts[i] = MenuShortcut{'\0', -1};  // Funky's '@nul;' entry
    }
  }
  return shortcuts;
}

int WindowManager::add_menu(const std::string& title,
                            const std::vector<MenuItem>& items) {
  menus.push_back(Menu{title, items, assign_menu_shortcuts(items)});
  relayout();  // the bar makes the top band exist (first_y inset)
  return static_cast<int>(menus.size()) - 1;
}

void WindowManager::remove_menu(int index) {
  if (index < 0 || index >= static_cast<int>(menus.size())) {
    return;  // an inert no-op — the bar has no ownership guards to throw
  }
  const bool open_was_removed = open_menu_index == index;
  menus.erase(menus.begin() + index);
  if (open_was_removed) {
    open_menu_index = -1;  // the popup died with its menu
  } else if (open_menu_index > index) {
    --open_menu_index;  // splice shift: the open menu kept its identity
  }
  relayout();  // the band may have disappeared entirely
}

// ============================================================================
// Colour schemes (TEDI's model — selection and cycling)
// ============================================================================

void WindowManager::set_colour_scheme(int index) {
  if (index < 0 || index >= static_cast<int>(colour_schemes.size())) {
    // A silent no-op would let the app's UI state drift from what is
    // painted — an out-of-range selection is a bug, and bugs throw here
    // (the ownership guards' precedent).
    throw std::invalid_argument(
        "set_colour_scheme: no scheme at that index in this manager");
  }
  colour_scheme_index = index;
}

void WindowManager::cycle_colour_scheme() {
  // TEDI's $change_colour_set walk: advance one, wrap past the last back
  // to the first (its idx > length -> 1, in 1-based arithmetic).
  colour_scheme_index =
      (colour_scheme_index + 1) % static_cast<int>(colour_schemes.size());
}

// ============================================================================
// Modal dialog (Funky's dialog_of single slot, scheme-painted)
// ============================================================================

namespace {

// The radio option marker pair — Funky's 🔴/⭕ (filled vs hollow circle,
// widgets.fky's radio_button create_screen) in single-cell BMP circles:
// ● U+25CF when selected, ○ U+25CB otherwise. FLAGGED deviation: the
// emoji give way to narrow circles that fit monospace cell geometry; the
// filled/hollow semantics carry over exactly.
constexpr char32_t RADIO_SELECTED_MARKER = U'●';
constexpr char32_t RADIO_UNSELECTED_MARKER = U'○';

// One option's painted row: marker + space prefix + text. The geometry
// counts the 2-cell prefix (byte-measured like all dialog text — the v1
// width measurement limitation, shared).
int radio_option_row_width(const std::string& option) {
  return 2 + static_cast<int>(option.size());
}

// All focusable widgets across the content in content order — the flat
// space the TAB cycle moves through: radio options and button-row buttons
// alike (both are individually focusable in Funky); text lines, labels and
// the spacing between buttons are not widgets.
int focusable_widget_count(const Dialog& dialog_content) {
  int widget_count = 0;
  for (const dialog_item& item : dialog_content.content) {
    if (const auto* group = std::get_if<radio_choice_group>(&item)) {
      widget_count += static_cast<int>(group->options.size());
    } else if (const auto* buttons =
                   std::get_if<std::vector<dialog_push_button>>(&item)) {
      widget_count += static_cast<int>(buttons->size());
    }
  }
  return widget_count;
}

// The painted width of one button-row entry: Funky's " label " padding
// (space-text-space) plus the two-column group spacing between buttons
// (horizontal_group's width arithmetic). The row draws centred on this
// total.
int button_row_width(const std::vector<dialog_push_button>& buttons) {
  int total_width = 0;
  for (std::size_t i = 0; i < buttons.size(); ++i) {
    total_width += static_cast<int>(buttons[i].label.size()) + 2;
    if (i + 1 < buttons.size()) {
      total_width += 2;  // the gap between adjacent buttons
    }
  }
  return total_width;
}

}  // namespace

void WindowManager::open_dialog(Dialog new_dialog) {
  // The queue rule (settled 2026-12-21): ONE dialog displays at a time — an
  // open_dialog while another is displayed does not replace it (Funky's
  // overwrite would lose the displayed one mid-interaction); it QUEUES,
  // FIFO. The motivating case: an app reporting a completed job while the
  // user faces a dialog — the report waits its turn instead of clobbering.
  if (dialog.has_value()) {
    queued_dialogs.push_back(std::move(new_dialog));
    return;
  }
  display_new_dialog(std::move(new_dialog));
}

void WindowManager::close_dialog() {
  // Closing displays the next queued dialog immediately — the wait ends
  // the moment the slot frees. A queued dialog receives no input before
  // its turn (the grab routes keys only to what is DISPLAYED), and with
  // an empty queue closing none open stays inert (Funky's guard shape).
  dialog.reset();
  if (!queued_dialogs.empty()) {
    display_new_dialog(std::move(queued_dialogs.front()));
    queued_dialogs.pop_front();
  }
}

void WindowManager::display_new_dialog(Dialog displayed) {
  // The single path into the display slot: Funky's create_dialog focuses
  // the first focusable widget — for us the first radio option or button
  // (content order), or -1 when the content holds none. Every dialog
  // entering the slot (opened fresh or advanced from the queue) passes
  // here, so focus is never stale and queued dialogs start unfocused
  // until their turn.
  displayed.focused_option = focusable_widget_count(displayed) > 0 ? 0 : -1;
  dialog = std::move(displayed);
}

void WindowManager::move_dialog_focus(int step) {
  // TAB/SHIFT-TAB cycling (Funky's handle_key_press dialog branch walks
  // the content's rectangles skipping non-focusable widgets; radio options
  // and button-row buttons are all focusable stops). The cycle wraps at
  // both ends; content without widgets leaves the focus untouched.
  const int widget_count = focusable_widget_count(*dialog);
  if (widget_count == 0) {
    return;
  }
  const int wrapped =
      ((dialog->focused_option + step) % widget_count + widget_count) %
      widget_count;
  dialog->focused_option = wrapped;
}

void WindowManager::activate_focused_dialog_widget() {
  // SPACE / ENTER on the focused widget (Funky's radio ' ' handler and
  // push_button activation): an option writes its choice immediately; a
  // button CLOSES first, then fires its callback — the menu path's rule
  // (an app reacting by opening another dialog or showing messages sees
  // consistent state). Called from the grab branch, which only runs with
  // a dialog displayed; no focus means nothing to activate.
  const int focused_widget = dialog->focused_option;
  if (focused_widget < 0) {
    return;
  }
  int seen_widgets = 0;
  for (dialog_item& item : dialog->content) {
    if (auto* group = std::get_if<radio_choice_group>(&item)) {
      for (std::size_t option_index = 0; option_index < group->options.size();
           ++option_index) {
        if (seen_widgets == focused_widget) {
          group->selected_option = static_cast<int>(option_index);
          return;
        }
        ++seen_widgets;
      }
    } else if (const auto* buttons =
                   std::get_if<std::vector<dialog_push_button>>(&item)) {
      for (std::size_t button_index = 0; button_index < buttons->size();
           ++button_index) {
        if (seen_widgets == focused_widget) {
          // The callback lives in the dialog being closed — copy it out
          // before close_dialog resets the slot (the on_close lesson).
          std::function<void()> activation =
              (*buttons)[button_index].on_activate;
          close_dialog();
          if (activation) {
            activation();
          }
          return;
        }
        ++seen_widgets;
      }
    }
  }
}

void WindowManager::activate_dialog_button_by_shortcut(int key_code) {
  // A printable letter equal to a displayed button's shortcut fires that
  // button regardless of focus — Funky's get_rectangle_by_key route, which
  // runs ahead of the focused-widget dispatch. Close-before-callback as
  // everywhere; no match means the key stays grab business.
  for (dialog_item& item : dialog->content) {
    const auto* buttons = std::get_if<std::vector<dialog_push_button>>(&item);
    if (buttons == nullptr) {
      continue;
    }
    for (const dialog_push_button& button : *buttons) {
      if (button.shortcut != '\0' &&
          key_code ==
              static_cast<int>(static_cast<unsigned char>(button.shortcut))) {
        std::function<void()> activation = button.on_activate;
        close_dialog();
        if (activation) {
          activation();
        }
        return;
      }
    }
  }
}

void WindowManager::handle_dialog_click(const term::MouseEvent& mouse) {
  // Funky's handle_mouse_click dialog branch (window_manager.fky): the
  // click hit-tests the dialog's widget rectangles in content coordinates
  // (get_rectangle_at); a hit sets the focused rectangle to the clicked
  // widget and runs its click handler — for a radio button that IS the
  // SPACE handler (select + redraw). Our row-based content replaces
  // Funky's rectangle tree: walk the content rows, find the option under
  // the cursor, focus it and select it.
  const PaneRect box = dialog_rect(*dialog);
  const int column = mouse.x - 1;  // the wire delivers 1-based cells
  const int row = mouse.y - 1;
  if (column < box.x || column >= box.x + box.width || row < box.y ||
      row >= box.y + box.height) {
    return;  // outside the box: swallowed no-op (Funky consumes too)
  }

  int content_row = box.y + 2;  // Funky's content origin
  // The running flat-widget offset: radio options AND button-row buttons
  // both occupy stops in the focus cycle, so every item that precedes the
  // clicked row contributes its widgets to the offset.
  int widgets_before_this_item = 0;
  for (const dialog_item& item : dialog->content) {
    if (const auto* button_row =
            std::get_if<std::vector<dialog_push_button>>(&item)) {
      // Button rows are keyboard-activated in v1 (SPACE/ENTER/shortcut);
      // a click there does nothing yet — the row consumes its one line
      // and its widgets still count toward the flat index.
      if (content_row == row) {
        return;
      }
      ++content_row;
      widgets_before_this_item += static_cast<int>(button_row->size());
      continue;
    }
    const radio_choice_group* group = std::get_if<radio_choice_group>(&item);
    if (group == nullptr) {
      if (content_row == row) {
        return;  // a text line: not a widget — nothing happens
      }
      ++content_row;
      continue;
    }
    if (!group->label.empty()) {
      if (content_row == row) {
        return;  // a label: not a widget — nothing happens
      }
      ++content_row;
    }
    for (std::size_t option_index = 0; option_index < group->options.size();
         ++option_index) {
      if (content_row == row) {
        dialog->focused_option =
            widgets_before_this_item + static_cast<int>(option_index);
        activate_focused_dialog_widget();  // the click IS the SPACE handler
        return;
      }
      ++content_row;
    }
    widgets_before_this_item += static_cast<int>(group->options.size());
  }
  // Inside the box but past the last content row (bottom chrome): nothing.
}

PaneRect WindowManager::dialog_rect(const Dialog& dialog_content) const {
  // Funky's layout_dialog: width = content + 6, height = content + 4,
  // centred on the manager. The content is now mixed — text lines and
  // radio groups — so every item contributes ROWS (a text line is one; a
  // group its label's row when it has one, plus one per option) and the
  // longest painted row sets the width (option rows carry the marker
  // prefix). Integer division like the reference (Funky's .div.), so an
  // odd remainder leans left/up by one cell — the same lean Funky's
  // centring gives.
  int longest_line = 0;
  int row_count = 0;
  for (const dialog_item& item : dialog_content.content) {
    const radio_choice_group* group = std::get_if<radio_choice_group>(&item);
    if (group != nullptr) {
      if (!group->label.empty()) {
        longest_line =
            std::max(longest_line, static_cast<int>(group->label.size()));
        ++row_count;
      }
      for (const std::string& option : group->options) {
        longest_line = std::max(longest_line, radio_option_row_width(option));
        ++row_count;
      }
    } else if (const auto* buttons =
                   std::get_if<std::vector<dialog_push_button>>(&item)) {
      // A button row is one centred line; its painted extent feeds the
      // box width like any other row.
      longest_line = std::max(longest_line, button_row_width(*buttons));
      ++row_count;
    } else {
      const std::string& line = std::get<std::string>(item);
      longest_line = std::max(longest_line, static_cast<int>(line.size()));
      ++row_count;
    }
  }
  const int box_width = longest_line + 6;
  const int box_height = row_count + 4;
  const int x = (terminal.width - box_width) / 2;
  const int y = (terminal.height - box_height) / 2;
  return PaneRect{x, y, box_width, box_height};
}

void WindowManager::paint_box_border(const PaneRect& box) const {
  // The closed-rectangle thick border both overlays share (Funky's
  // draw_thick_border code points): corners + one-cell-thick edges, drawn
  // in the terminal's CURRENT colours — callers set the pair first (menu
  // popups: VERY_LIGHT_GREY/BLACK; dialogs: the scheme's pair). Canvas
  // ops are bounds-checked, so boxes hanging off the edge clip.
  //
  // The edges draw CELL BY CELL, one row per call: draw_text paints a
  // string HORIZONTALLY (one cell per code point), so a repeated-┃ string
  // would run sideways along one row instead of down the column — the
  // defect caught on a real screen (┃┃┃ inside the box, bare rows below).
  const int inner_width = std::max(0, box.width - 2);
  const int inner_height = std::max(0, box.height - 2);
  for (int column = box.x + 1; column < box.x + 1 + inner_width; ++column) {
    terminal.draw_text(column, box.y, std::u32string(1, U'━'));
    terminal.draw_text(column, box.y + box.height - 1, std::u32string(1, U'━'));
  }
  for (int row = box.y + 1; row < box.y + 1 + inner_height; ++row) {
    terminal.draw_text(box.x, row, std::u32string(1, U'┃'));
    terminal.draw_text(box.x + box.width - 1, row, std::u32string(1, U'┃'));
  }
  terminal.draw_text(box.x, box.y, std::u32string(1, U'┏'));
  terminal.draw_text(box.x + box.width - 1, box.y, std::u32string(1, U'┓'));
  // The heavy bottom-left (┗ U+2517), NOT the light └ (U+2514): the edges
  // are heavy (━ ┃), so every corner must carry the heavy weight — a light
  // corner on a heavy box is visibly too thin (caught on a real screen).
  terminal.draw_text(box.x, box.y + box.height - 1, std::u32string(1, U'┗'));
  terminal.draw_text(box.x + box.width - 1, box.y + box.height - 1,
                     std::u32string(1, U'┛'));
}

void WindowManager::clear_stale_overlay_footprint(
    const PaneRect& footprint) const {
  // The restoration an overlay's departure can be in v1: clear its old
  // cells back to the Canvas defaults — exactly what a fresh canvas holds
  // there (the clean-slate contract). App-written content under a closed
  // overlay is lost with it; v1 windows own empty content bands, and from
  // once widgets exist they repaint every pass so the residue self-heals
  // anyway.
  terminal.set_fg_color(term::DEFAULT_FG_COLOR);
  terminal.set_bg_color(term::DEFAULT_BG_COLOR);
  terminal.clear_text_attributes();
  terminal.clear_region(footprint.x, footprint.y, footprint.width,
                        footprint.height);
}

void WindowManager::paint_dialog() const {
  // Funky's $draw_dialog sequence (window_manager.fky:864-890): clear the
  // whole box in the content colours — v1's content colours ARE the
  // current scheme's pair — then the thick border, the title centred ON
  // the top border row (Funky's commented-out clear kept: the title
  // overwrites border cells, no gap), and the lines at the content origin
  // (x+3, y+2). The shadow strips stay deferred with the menu popup's
  // (no darken helper yet — flagged).
  if (!dialog.has_value()) {
    return;
  }
  const colour_scheme& scheme = current_colour_scheme();
  const PaneRect box = dialog_rect(*dialog);

  terminal.set_bg_color(scheme.background_colour);
  terminal.set_fg_color(scheme.text_colour);
  terminal.clear_text_attributes();
  terminal.clear_region(box.x, box.y, box.width, box.height);
  paint_box_border(box);

  // The title centres on the border row; an empty title draws nothing.
  if (!dialog->title.empty()) {
    const int title_x =
        box.x + (box.width - static_cast<int>(dialog->title.size())) / 2;
    terminal.draw_text(title_x, box.y, dialog->title);
  }

  // The content walk from Funky's origin (+3 columns, +2 rows): text
  // lines draw as-is; a radio group paints its label row (when present)
  // and one marked row per option — ●/○ prefix per the marker pair above.
  // The FOCUSED option's row inverts the scheme's pair: Funky lightens
  // the widget's clear colour there (a 3:1 mix toward white/black on the
  // focused radio_button's screen); with no lighten helper in fkcpp yet,
  // scheme inversion carries the emphasis (flagged deviation).
  int content_row = box.y + 2;
  // The running flat-widget offset: every focusable widget of earlier
  // items (radio options AND buttons alike) precedes this one in the TAB
  // cycle.
  int widgets_before_this_item = 0;
  for (const dialog_item& item : dialog->content) {
    if (const auto* button_row =
            std::get_if<std::vector<dialog_push_button>>(&item)) {
      // The button row draws CENTRED (Funky's horizontal_group CENTER):
      // each button as " label " (space-text-space padding), adjacent
      // buttons two columns apart. A FOCUSED button inverts the scheme's
      // pair over its own cells — Funky swaps a focused push_button's
      // clear/draw colours; inversion carries the emphasis here (same
      // flagged trade-off as the radio rows).
      const int row_width = button_row_width(*button_row);
      int row_x = box.x + (box.width - row_width) / 2;
      for (std::size_t button_index = 0; button_index < button_row->size();
           ++button_index) {
        const dialog_push_button& button = (*button_row)[button_index];
        const int flat_button =
            widgets_before_this_item + static_cast<int>(button_index);
        const bool is_focused = dialog->focused_option == flat_button;
        if (is_focused) {
          terminal.set_bg_color(scheme.text_colour);
          terminal.set_fg_color(scheme.background_colour);
        }
        terminal.draw_text(row_x, content_row, " " + button.label + " ");
        if (is_focused) {
          terminal.set_bg_color(scheme.background_colour);
          terminal.set_fg_color(scheme.text_colour);
        }
        // Padding + the gap to the next button (none follows the last —
        // the overshoot lands on blank interior cells).
        row_x += static_cast<int>(button.label.size()) + 4;
      }
      ++content_row;
      widgets_before_this_item += static_cast<int>(button_row->size());
      continue;
    }
    const radio_choice_group* group = std::get_if<radio_choice_group>(&item);
    if (group == nullptr) {
      terminal.draw_text(box.x + 3, content_row, std::get<std::string>(item));
      ++content_row;
      continue;
    }
    if (!group->label.empty()) {
      terminal.draw_text(box.x + 3, content_row, group->label);
      ++content_row;
    }
    for (std::size_t option_index = 0; option_index < group->options.size();
         ++option_index) {
      const int flat_option =
          widgets_before_this_item + static_cast<int>(option_index);
      const bool is_focused = dialog->focused_option == flat_option;
      if (is_focused) {
        terminal.set_bg_color(scheme.text_colour);
        terminal.set_fg_color(scheme.background_colour);
        terminal.clear_region(box.x + 1, content_row, box.width - 2, 1);
      }
      const bool is_selected =
          group->selected_option == static_cast<int>(option_index);
      terminal.draw_text(
          box.x + 3, content_row,
          std::u32string(1, is_selected ? RADIO_SELECTED_MARKER
                                        : RADIO_UNSELECTED_MARKER));
      terminal.draw_text(box.x + 4, content_row, group->options[option_index]);
      if (is_focused) {
        terminal.set_bg_color(scheme.background_colour);
        terminal.set_fg_color(scheme.text_colour);
      }
      ++content_row;
    }
    widgets_before_this_item += static_cast<int>(group->options.size());
  }
}

bool WindowManager::handle_menu_key(const term::KeyEvent& key) {
  if (menus.empty()) {
    return false;  // no bar: chrome never consumes anything
  }

  // ALT + a menu title's first letter opens (or SWITCHES TO) that menu —
  // Funky's handle_event runs this Alt-loop ahead of handle_current_menu,
  // so switching works even with a popup open. The KC::ALT_A..Z block is
  // contiguous by enumeration order, so the code arithmetic is exact;
  // non-ASCII first letters have no Alt code and never open (v1 scope,
  // same limitation as the bar's red first letter).
  if (key.is_symbolic()) {
    const int alt_base = static_cast<int>(term::KC::ALT_A);
    const int alt_last = static_cast<int>(term::KC::ALT_Z);
    if (key.code >= alt_base && key.code <= alt_last) {
      const char letter = static_cast<char>('a' + (key.code - alt_base));
      for (std::size_t i = 0; i < menus.size(); ++i) {
        const Menu& menu = menus[i];
        if (!menu.title.empty() &&
            std::tolower(static_cast<unsigned char>(menu.title[0])) == letter) {
          open_menu_index = static_cast<int>(i);
          open_menu_bar_column = bar_column_of_menu(i);
          return true;
        }
      }
    }
  }

  if (open_menu_index < 0) {
    return false;  // no popup: not menu business — navigation may take it
  }

  const Menu& menu = menus[static_cast<std::size_t>(open_menu_index)];
  if (key.code == term::KC::ESCAPE) {
    open_menu_index = -1;  // ESC closes (Funky's handle_current_menu)
    return true;
  }
  // A printable key equal to an item's shortcut letter fires that item
  // and closes the popup. Close BEFORE the callback: an app reacting by
  // showing messages or opening another menu sees consistent state.
  if (key.is_printable()) {
    for (std::size_t i = 0; i < menu.items.size(); ++i) {
      const MenuShortcut shortcut =
          i < menu.shortcuts.size() ? menu.shortcuts[i] : MenuShortcut{};
      if (shortcut.letter != '\0' &&
          key.code ==
              static_cast<int>(static_cast<unsigned char>(shortcut.letter))) {
        open_menu_index = -1;
        if (menu.items[i].on_activate) {
          menu.items[i].on_activate();
        }
        return true;
      }
    }
  }
  // Any other key with a popup open: Funky routes it to the menu's
  // rectangles (arrows, action keys — widget machinery). v1 swallows
  // it as menu business rather than leaking navigation under an open
  // popup; the popup is modal-lite until the widget work lands.
  return true;
}

bool WindowManager::handle_menu_mouse_click(const term::MouseEvent& mouse) {
  if (mouse.released || menus.empty()) {
    return false;  // releases and a missing bar are never menu business
  }
  // Wire coordinates arrive 1-based; canvas geometry is 0-based — convert
  // once here (the click-to-focus branch's convention).
  const int column = mouse.x - 1;
  const int row = mouse.y - 1;

  // BAR ROW (Funky's mouse_y == 1): with a bar, every press on row 0 is
  // menu business — a title-span hit toggles that popup (closes it when
  // already open) or switches to another menu's; gaps and margins consume
  // the click with no action (Funky's branch always returns consumed).
  if (row == 0) {
    for (std::size_t i = 0; i < menus.size(); ++i) {
      const Menu& menu = menus[i];
      const int title_column = bar_column_of_menu(static_cast<int>(i));
      const bool hit_title_span =
          column >= title_column &&
          column < title_column + static_cast<int>(menu.title.size());
      if (hit_title_span) {
        if (open_menu_index == static_cast<int>(i)) {
          open_menu_index = -1;  // the open menu's own title closes it
        } else {
          open_menu_index = static_cast<int>(i);
          open_menu_bar_column = title_column;
        }
        return true;
      }
    }
    return true;  // consumed even off every title (Funky's parity)
  }

  // POPUP branch: only with a popup open does the click become menu
  // business; otherwise the window hit-test decides.
  if (open_menu_index < 0 ||
      open_menu_index >= static_cast<int>(menus.size())) {
    return false;
  }
  const Menu& menu = menus[static_cast<std::size_t>(open_menu_index)];
  const PaneRect box = popup_rect_for(menu, open_menu_bar_column);
  const bool inside_popup = column >= box.x && column < box.x + box.width &&
                            row >= box.y && row < box.y + box.height;
  if (!inside_popup) {
    // Outside: close AND let the same click fall through to the window
    // hit-test — Funky runs handle_windows right after the close, so one
    // click both dismisses the popup and focuses what lies beneath.
    open_menu_index = -1;
    return false;
  }
  // Items sit directly under the top border (one row each).
  const int item_row = row - (box.y + 1);
  if (item_row >= 0 && item_row < static_cast<int>(menu.items.size())) {
    const MenuItem& item = menu.items[static_cast<std::size_t>(item_row)];
    open_menu_index = -1;  // close BEFORE the callback (keyboard path's rule)
    if (item.on_activate) {
      item.on_activate();
    }
    return true;
  }
  return true;  // inside but off-item: consumed, the popup stays open
}

int WindowManager::bar_column_of_menu(int index) const {
  // The label column on row 0: the sum of earlier titles' widths + their
  // separating blank columns ($x walk of Funky's draw_menus). Title-less
  // entries consume nothing (paint skips them).
  int x = 0;
  for (int i = 0; i < index && i < static_cast<int>(menus.size()); ++i) {
    if (!menus[static_cast<std::size_t>(i)].title.empty()) {
      x +=
          static_cast<int>(menus[static_cast<std::size_t>(i)].title.size()) + 1;
    }
  }
  return x;
}

// ============================================================================
// Event routing (Funky handle_window_event parity)
// ============================================================================

bool WindowManager::handle_event(const io::event& event) {
  // The modal dialog grabs FIRST (Funky parity — handle_event routes
  // the dialog ahead of menus AND windows): while one is open, ESC closes
  // it and every key and mouse event is swallowed as dialog business —
  // navigation and menus stay inert underneath until it closes.
  if (dialog.has_value()) {
    if (event.type == io::key_event_type) {
      const auto* key = static_cast<const term::KeyEvent*>(&event);
      if (key->code == term::KC::ESCAPE) {
        close_dialog();  // the settled ruling (Funky closes via widget actions,
                         // which arrive with the dialog widget set)
        return true;
      }
      // The dialog widget keys (Funky's dialog branch of handle_key_press): TAB
      // / SHIFT_TABULATOR cycle the focus through every focusable widget, SPACE
      // or ENTER activates the focused one, and a printable letter equal to a
      // displayed button's shortcut fires that button regardless of focus.
      // Everything else stays swallowed — the modal grab below.
      if (key->code == term::KC::TABULATOR) {
        move_dialog_focus(+1);
        return true;
      }
      if (key->code == term::KC::SHIFT_TABULATOR) {
        move_dialog_focus(-1);
        return true;
      }
      if (key->code == ' ' || key->code == term::KC::RETURN) {
        activate_focused_dialog_widget();
        return true;
      }
      if (key->is_printable()) {
        activate_dialog_button_by_shortcut(key->code);
        // A non-matching letter stays dialog business — swallowed below.
      }
      return true;  // swallowed — modal input grab
    }
    if (event.type == io::mouse_event_type) {
      const auto* mouse = static_cast<const term::MouseEvent*>(&event);
      if (!mouse->released) {
        handle_dialog_click(*mouse);  // presses act on the dialog's widgets
      }
      return true;  // swallowed — clicks reach neither window nor menu
    }
    return false;  // other event types are never dialog business
  }

  if (event.type == io::key_event_type) {
    const auto* key = static_cast<const term::KeyEvent*>(&event);

    // Menu keys route BEFORE window navigation (Funky's handle_event order:
    // the menu branch runs ahead of the window keys). With a popup open it
    // is modal-lite — ESC/shortcuts consume, everything else stays menu
    // business; without one, ALT + a title letter opens. Returns consumed-
    // or-not like the rest of the routing (C.X3).
    if (handle_menu_key(*key)) {
      return true;
    }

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
    // Menu clicks route BEFORE the window hit-test (Funky's
    // handle_mouse_click order: dialog, then menus, then windows). A
    // not-consumed result lets the click fall through to the focus logic
    // below — exactly Funky's behaviour for an outside-popup click after
    // the close.
    if (handle_menu_mouse_click(*mouse)) {
      return true;
    }
    // Click-to-focus (Funky handle_windows' hit-test): a press inside a
    // window's rectangle focuses it. Coordinates arrive 1-based from the
    // wire; window geometry is 0-based canvas space, so the comparison
    // converts once here. Button hit-tests (ENLARGE/SHRINK/CLOSE) and
    // scrollbars and title-bar buttons own this row — for now every in-rect
    // press focuses.
    if (mouse->released || windows.empty()) {
      return false;  // releases carry no focus change; nothing to hit
    }
    const int column = mouse->x - 1;
    const int row = mouse->y - 1;
    for (auto& owned_window : windows) {
      Window& candidate = *owned_window;
      if (column >= candidate.x && column < candidate.x + candidate.width &&
          row >= candidate.y && row < candidate.y + candidate.height) {
        // The title-row routing (Funky's handle_windows title-row branch): a
        // press on the title row routes to the button hit-test when mouse
        // reporting is enabled — the same gate as the paint, so what is seen is
        // what is clickable. Content presses focus, then the scrollbar
        // cond runs (Funky's order: focus_window ahead of the arms — a bar
        // hit scrolls the focused window; a miss stays plain focus business).
        if (row == candidate.y &&
            terminal.mouse_reporting != term::mouse_reporting_mode::DISABLED) {
          return handle_title_bar_button_click(*mouse, candidate);
        }
        focus_window(candidate);
        handle_scrollbar_click(*mouse, candidate);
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
// minus the title row (content starts at y+1).

namespace {

// Slider chrome constants (C7b) — Funky keeps them file-level too
// ($BUTTON_COLOUR and the partial-block lists, window_manager.fky:228,
// 1130-1131). The knob is BUTTON_COLOUR '@0xb0b0b0;'; the track is
// term::VERY_LIGHT_GREY (the status band's palette entry — the promotion
// its own comment anticipated). The glyph tables are indexed by the knob
// edge's sub-cell remainder (1..7; 0 = cell-aligned, no partial row) —
// Funky's lists are 1-BASED (ground-truth fkyrun probe: blocks(0) ->
// INVALID INDEX, blocks(1) -> first element), so C++ access is
// table[remainder - 1]. Horizontal: left-anchored eighths; vertical:
// bottom-anchored eighths (the top edge's knob portion reads as the
// matching bottom-anchored glyph — Funky's pairing, transcribed). One
// code point each; fkcpp's Canvas places one cell per code point.
constexpr uint32_t SLIDER_KNOB_COLOUR = 0xB0B0B0;
constexpr std::u32string_view HORIZONTAL_PARTIAL_BLOCKS = U"▏▎▍▌▋▊▉";
constexpr std::u32string_view VERTICAL_PARTIAL_BLOCKS = U"▇▆▅▄▃▂▁";

// The content viewport: the band minus what the scrollbars reserve. Funky's
// move functions and check_contents read content_height_of /
// content_width_of — the fields $maybe_add_scrollbars stores after its
// reservations (window_manager.fky:1085, 1092, 1097-1098); fkcpp derives
// the same numbers from the computed needs flags instead of storing them
// (one source of truth, nothing to drift). Vertical overflow reserves no
// width; the vertical bar reserves 2 columns; the horizontal bar reserves
// 1 row (Funky's content_height = height-1 minus the row when shown).
int band_height_of(const Window& window) {
  const int reserved_rows = window.needs_a_horizontal_scrollbar ? 1 : 0;
  return std::max(0, window.height - 1 - reserved_rows);
}

int band_width_of(const Window& window) {
  const int reserved_columns = window.needs_a_vertical_scrollbar ? 2 : 0;
  return std::max(0, window.width - reserved_columns);
}

// Funky's $maybe_add_scrollbars (window_manager.fky:1071-1104), transcribed
// in its exact order — judge, reserve, re-judge — which is what makes the
// bars content-demanded only (settled 2026-12-25): every bar that ends up
// flagged corresponds to overflow the FINAL viewport really has, and one
// bar's reservation never summons the other on its own. The extent reads
// max_x/max_y include a defined cursor standing beyond the content (Funky
// lines 1079-1082); the trailing clamps keep the scroll offsets from
// passing the content end (lines 1099-1102) — min() against the current
// offset, so an intentionally smaller offset survives.
//
// Mechanism adaptation (flagged): Funky re-runs this on layout and content
// changes; fkcpp windows carry their extent as unobservable owner data
// until widgets bring a content buffer, so the manager recomputes every
// update() pass instead — pure and idempotent given its inputs, so no
// behaviour drifts, and the call sites can narrow to Funky's triggers when
// C8 lands set_content. The plain-text-mode guard on the vertical bar has
// no fkcpp input yet (TEDI toggles it per window) and joins with the
// widget work.
void compute_scrollbar_needs(Window& window) {
  int width = window.width;
  int content_height = std::max(0, window.height - 1);  // Funky: -1 title row
  int max_x = window.content_width;
  int max_y = window.content_height;
  if (window.cursor_column.has_value()) {
    max_x = std::max(max_x, *window.cursor_column);
  }
  if (window.cursor_row.has_value()) {
    max_y = std::max(max_y, *window.cursor_row);
  }

  bool show_horizontal = window.has_a_horizontal_scrollbar && max_x > width;
  if (show_horizontal) {
    content_height -= 1;  // reserve the bar's row
  }
  const bool show_vertical =
      window.has_a_vertical_scrollbar && max_y > content_height;
  if (show_vertical) {
    width -= 2;  // reserve the bar's columns
  }
  // The recompute (Funky line 1094): with the vertical bar's columns gone,
  // content that now overflows is overflow the user really sees.
  if (!show_horizontal && max_x > width) {
    show_horizontal = true;
    content_height -= 1;
  }

  window.needs_a_horizontal_scrollbar = show_horizontal;
  window.needs_a_vertical_scrollbar = show_vertical;
  window.first_visible_column =
      std::min(window.first_visible_column,
               std::max(1, max_x - band_width_of(window) + 1));
  window.first_visible_row =
      std::min(window.first_visible_row,
               std::max(1, max_y - band_height_of(window) + 1));
}

// ---------------------------------------------------------------------------
// Slider primitives (C7b) — Funky's terminal methods draw_vertical_slider /
// draw_horizontal_slider (window_manager.fky:1133-1232) transcribed. The
// value space is Funky's: sub-cell eighths, total = the content extent,
// current = the viewport size, pos = the 1-based scroll offset. Rounding
// semantics verified against the runtime: `.div.` on non-negative integers
// truncates (C++ `/` agrees), `round(...).to_integer` is C round() (away
// from zero) followed by floor — for the non-negative operands here that
// is plain round-to-nearest. Free functions for now: scrollbars are the WM
// chrome's consumers; a SliderWidget (C8) promotes them if it needs them
// (the status colour's second-consumer precedent).
// ---------------------------------------------------------------------------

// The knob's span in sub-cell units [top, bottom): Funky's top/bottom
// computation including both edge clamps (t==0 but pos!=1 → 1; t==m but
// pos-1 != n → m-1 — the knob never rests exactly at an edge while the
// offset says it is not there). Degenerate inputs (total <= 0, total <=
// current) have no defined knob — Funky's arithmetic errors on them; fkcpp
// returns false and the caller skips the bar.
bool slider_knob_span(int total, int current, int pos, int track_cells,
                      int& top_out, int& bottom_out) {
  if (total <= 0 || total <= current) {
    return false;
  }
  const int bar_size = 8 * track_cells;
  const int slider_size =
      std::max(8, (8 * track_cells * current) / total);  // Funky's .div.
  if (total == current) {
    top_out = 0;
    bottom_out = slider_size;
    return true;
  }
  const int n = total - current;  // the scrollable range
  const int m = bar_size - slider_size;
  int t = static_cast<int>(
      std::round(static_cast<double>((pos - 1) * m) / n));  // Funky: round
  if (t == 0 && pos != 1) {
    t = 1;
  }
  if (t == m && pos - 1 != n) {
    t = m - 1;
  }
  top_out = t;
  bottom_out = t + slider_size;
  return true;
}

// One repeated-glyph row across the slider's width (Funky's dup(... to_string
// width) idiom): the same code point `width` times, drawn at the current
// colours.
void draw_glyph_row(term::Terminal& surface, int column, int row,
                    char32_t glyph, int width) {
  surface.draw_text(column, row,
                    std::u32string(static_cast<std::size_t>(width), glyph));
}

void draw_vertical_slider(term::Terminal& surface, int x, int y, int width,
                          int height, int total, int current, int pos) {
  int top = 0;
  int bottom = 0;
  if (!slider_knob_span(total, current, pos, height, top, bottom)) {
    return;  // degenerate extent — Funky errors here, fkcpp draws nothing
  }

  // The track: empty cells in VERY_LIGHT_GREY (Funky's clear under the
  // track colour).
  surface.set_fg_color(SLIDER_KNOB_COLOUR);
  surface.set_bg_color(term::VERY_LIGHT_GREY);
  surface.clear_text_attributes();
  surface.clear_region(x, y, width, height);

  // The knob's top partial row (skipped when cell-aligned — Funky's
  // top.mod.8 branch): the glyph in KNOB colour on the track, its
  // bottom-anchored eighths matching the knob portion below the edge.
  if (top % 8 != 0) {
    surface.set_fg_color(SLIDER_KNOB_COLOUR);
    draw_glyph_row(
        surface, x, y + top / 8,
        VERTICAL_PARTIAL_BLOCKS[static_cast<std::size_t>(top % 8) - 1], width);
  }

  // The knob body: empty cells in KNOB colour between the first and last
  // fully-covered rows (Funky's $draw_middle ceil/floor walk).
  surface.set_fg_color(SLIDER_KNOB_COLOUR);
  surface.set_bg_color(SLIDER_KNOB_COLOUR);
  const int body_top_row = (top + 7) / 8;  // Funky: top+7 .div. 8
  const int body_bottom_row = bottom / 8;
  surface.clear_region(x, y + body_top_row, width,
                       body_bottom_row - body_top_row);

  // The knob's bottom partial row (skipped when cell-aligned): the glyph
  // in TRACK colour on the knob — the track showing below the edge.
  if (bottom % 8 != 0) {
    surface.set_bg_color(SLIDER_KNOB_COLOUR);
    surface.set_fg_color(term::VERY_LIGHT_GREY);
    draw_glyph_row(
        surface, x, y + body_bottom_row,
        VERTICAL_PARTIAL_BLOCKS[static_cast<std::size_t>(bottom % 8) - 1],
        width);
  }
}

void draw_horizontal_slider(term::Terminal& surface, int x, int y, int width,
                            int height, int total, int current, int pos) {
  int left = 0;
  int right = 0;
  if (!slider_knob_span(total, current, pos, width, left, right)) {
    return;
  }

  // The track (Funky: clear under VERY_LIGHT_GREY).
  surface.set_fg_color(SLIDER_KNOB_COLOUR);
  surface.set_bg_color(term::VERY_LIGHT_GREY);
  surface.clear_text_attributes();
  surface.clear_region(x, y, width, height);

  // The knob's left partial COLUMN (skipped when cell-aligned): Funky
  // draws it glyph-by-glyph down the rows (its from_to walk — a vertical
  // slider's single row has one; a free-standing slider's height wants
  // all). The glyph is the LEFT-anchored eighth in TRACK colour on the
  // knob: the track showing left of the edge.
  if (left % 8 != 0) {
    surface.set_bg_color(SLIDER_KNOB_COLOUR);
    surface.set_fg_color(term::VERY_LIGHT_GREY);
    for (int row = y; row < y + height; ++row) {
      draw_glyph_row(
          surface, x + left / 8, row,
          HORIZONTAL_PARTIAL_BLOCKS[static_cast<std::size_t>(left % 8) - 1], 1);
    }
  }

  // The knob body: empty cells in KNOB colour between the columns.
  surface.set_fg_color(SLIDER_KNOB_COLOUR);
  surface.set_bg_color(SLIDER_KNOB_COLOUR);
  const int body_left_column = (left + 7) / 8;
  const int body_right_column = right / 8;
  surface.clear_region(x + body_left_column, y,
                       body_right_column - body_left_column, height);

  // The knob's right partial COLUMN: the glyph in KNOB colour on the
  // track — the knob showing up to the edge.
  if (right % 8 != 0) {
    surface.set_bg_color(term::VERY_LIGHT_GREY);
    surface.set_fg_color(SLIDER_KNOB_COLOUR);
    for (int row = y; row < y + height; ++row) {
      draw_glyph_row(
          surface, x + body_right_column, row,
          HORIZONTAL_PARTIAL_BLOCKS[static_cast<std::size_t>(right % 8) - 1],
          1);
    }
  }
}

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
    // inbounds field until content widgets land, so the band width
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
    // With no content buffer yet (widgets arrive later) there are no line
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
          // widgets define real extents.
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
  // Message expiry runs FIRST: expired entries change the bottom
  // band's height, so a removal re-derives the layout before anything
  // else. Funky pulls the clock from io per event batch (handle_events'
  // set_time); the WM holds no io, so the steady clock decides —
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

  // Scrollbar necessity + offset clamps run EVERY pass, ahead of
  // scroll-follow: window extents are unobservable owner data in v1 (no
  // set_content operation yet — the mechanism adaptation flagged at
  // compute_scrollbar_needs), so the flags and the first_visible clamps
  // re-derive from the live extent each pass instead of hooking mutation
  // points. Pure and idempotent given its inputs; check_contents and the
  // move functions then read the reserved viewport through band_height_of
  // / band_width_of, exactly Funky's content_height_of / content_width_of
  // reads.
  for (auto& owned_window : windows) {
    compute_scrollbar_needs(*owned_window);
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

  // Overlay footprint restoration: a popup or dialog that went
  // away or moved since the last pass leaves cells v1 has no repaint
  // source for (window content belongs to whoever wrote it — the
  // clean-slate contract), so a departed footprint clears back to the
  // Canvas defaults before anything paints over it. The records then take
  // this pass's overlay geometry; equal footprints need no clearing — the
  // repaint covers the identical cells.
  std::optional<PaneRect> popup_footprint;
  if (open_menu_index >= 0 &&
      open_menu_index < static_cast<int>(menus.size())) {
    popup_footprint = popup_rect_for(
        menus[static_cast<std::size_t>(open_menu_index)], open_menu_bar_column);
  }
  if (last_popup_footprint.has_value() &&
      popup_footprint != last_popup_footprint) {
    clear_stale_overlay_footprint(*last_popup_footprint);
  }
  last_popup_footprint = popup_footprint;

  std::optional<PaneRect> dialog_footprint;
  if (dialog.has_value()) {
    dialog_footprint = dialog_rect(*dialog);
  }
  if (last_dialog_footprint.has_value() &&
      dialog_footprint != last_dialog_footprint) {
    clear_stale_overlay_footprint(*last_dialog_footprint);
  }
  last_dialog_footprint = dialog_footprint;

  // Paint order = tree order: leaf by leaf (first child before second —
  // collect_leaves' reading order), bands top-to-bottom inside each leaf.
  // With the pane tree the rectangles are disjoint, so windows no longer paint
  // over each other. The Terminal's two-buffer diff turns the repaint into a
  // minimal escape stream — unchanged cells emit nothing.
  std::vector<PaneNode*> leaves;
  pane_tree.collect_leaves(leaves);
  for (PaneNode* leaf : leaves) {
    for (Window* window : leaf->window_bands) {
      paint_window(*window);
    }
  }

  // Chrome last: the bands are disjoint from the windows by the layout
  // insets, so order is cosmetic — Funky draws messages and menus/status
  // after the windows too ($update_everything's tail). The open popup and
  // then the modal dialog paint over EVERYTHING (overlays, never clipped —
  // Funky's draw order: $draw_menus then $draw_dialog).
  paint_top_band();
  paint_messages();
  paint_open_menu_popup();
  paint_dialog();

  // Leave the Canvas in clean-slate drawing state: the title-bar painting
  // used transient colours (BLACK on tint), and widgets like EditWindow
  // render with WHATEVER state is current — leaking the tint into a later
  // app or widget draw would repaint their text on grey-teal. Same
  // philosophy as initialize-implies-clean, applied to the
  // paint pass: after update() the surface is ready for the next drawer.
  terminal.set_fg_color(term::DEFAULT_FG_COLOR);
  terminal.set_bg_color(term::DEFAULT_BG_COLOR);
  terminal.clear_text_attributes();

  return terminal.update();
}

void WindowManager::relayout() {
  // Derive every rectangle from the live terminal bounds, then lay out each
  // leaf's band stack (the layout accounting: title rows first, remaining rows
  // distributed evenly, minimized non-focused bands collapsed). root_bounds
  // records the TERMINAL bounds we laid out for — update()'s resize check
  // compares against them. Eager on every structural change, so geometry is
  // never stale between passes.
  root_bounds = PaneRect{0, 0, terminal.width, terminal.height};

  // The chrome bands carve the window region out of the terminal: the top row
  // belongs to the chrome band when menus OR status exist (Funky's first_y
  // = 2 condition, $update_everything's own computation — layout_windows'
  // menus-only check is an inconsistency this unifies), the bottom rows to
  // the message line (calc_message_height). available_height = height -
  // insets, Funky's arithmetic — the tree only ever sees what is left.
  const int top_inset = (menus.empty() && !status.has_value()) ? 0 : 1;
  const int bottom_inset = message_height();
  const int window_height =
      std::max(0, root_bounds.height - top_inset - bottom_inset);
  const PaneRect window_region{0, top_inset, root_bounds.width, window_height};

  pane_tree.relayout_rectangles(window_region);
  std::vector<PaneNode*> leaves;
  pane_tree.collect_leaves(leaves);
  for (PaneNode* leaf : leaves) {
    layout_leaf_bands(leaf->rectangle, leaf->window_bands, focused);
    // Scrollbar necessity rides the geometry: every band re-derives its
    // needs flags + offset clamps the moment its rectangle changes
    // (Funky's layout_windows calls maybe_add_scrollbars per window).
    for (Window* window : leaf->window_bands) {
      compute_scrollbar_needs(*window);
    }
  }
}

namespace {

// The title-bar button glyphs — flagged narrow ASCII where Funky uses the
// fullwidth forms (window.hpp's window_button comment): '+' enlarge, '-'
// shrink, 'X' close. Each occupies exactly one canvas cell, so painted
// geometry, terminal rendering and click spans all agree.
char32_t title_bar_button_glyph(window_button button) {
  if (button == window_button::ENLARGE) {
    return U'+';
  }
  if (button == window_button::SHRINK) {
    return U'-';
  }
  return U'X';  // close — the only remaining enumerator
}

// One button's painted slot: the glyph plus its separating blank column.
// Funky's fullwidth glyph + space = 3 cells; narrow glyph + space = 2.
constexpr int TITLE_BAR_BUTTON_SLOT_WIDTH = 2;

}  // namespace

std::vector<window_button> WindowManager::title_bar_buttons_for(
    const Window& window) {
  // Funky's $update_windows sets (window_manager.fky:369-385), with the
  // tree model's per-window maximized state standing in for Funky's
  // WM-level maximized_of: a minimized window offers enlarge+close, a
  // maximized one shrink+close, a normal one all three. Derived on demand —
  // no stored set can drift from the size state.
  if (window.size_state == window_size_state::MINIMIZED) {
    return {window_button::ENLARGE, window_button::CLOSE};
  }
  if (window.size_state == window_size_state::MAXIMIZED) {
    return {window_button::SHRINK, window_button::CLOSE};
  }
  return {window_button::ENLARGE, window_button::SHRINK, window_button::CLOSE};
}

bool WindowManager::handle_title_bar_button_click(const term::MouseEvent& mouse,
                                                  Window& window) {
  // The title-bar button hit-test (Funky's handle_windows title-row branch):
  // glyphs run right-aligned from the band's last column with a separator
  // column between them (Funky's icons joined with " " — no trailing
  // separator); a glyph-cell hit runs the action (button hits do NOT change
  // focus — Funky parity), a miss focuses the window like any other title-row
  // press. CLOSE closes directly (flagged deviation — see the header
  // comment); shrink/enlarge call the pinned WM operations.
  const std::vector<window_button> buttons = title_bar_buttons_for(window);
  const int last_glyph_column = window.x + window.width - 1;
  for (std::size_t i = 0; i < buttons.size(); ++i) {
    const int glyph_column =
        last_glyph_column -
        static_cast<int>(buttons.size() - 1 - i) * TITLE_BAR_BUTTON_SLOT_WIDTH;
    if (mouse.x - 1 != glyph_column) {
      continue;  // not this slot's glyph cell — the separator never hits
    }
    if (buttons[i] == window_button::CLOSE) {
      close_window(window);
      return true;
    }
    if (buttons[i] == window_button::ENLARGE) {
      enlarge(window);
      return true;
    }
    shrink(window);
    return true;
  }
  focus_window(window);  // title-row press off every button: focus (parity)
  return true;
}

bool WindowManager::handle_scrollbar_click(const term::MouseEvent& mouse,
                                           Window& window) {
  // Funky's handle_windows scrollbar cond (window_manager.fky:2352-2434),
  // transcribed arm for arm. Coordinates arrive 1-based from the wire and
  // convert to canvas space once here — the title-button test's pattern.
  const int column = mouse.x - 1;
  const int row = mouse.y - 1;

  // The vertical arm: the strip is the window's last two columns (where
  // C7b paints the bar), the rows run from the content top through the
  // band — Funky's literal bounds, equivalent under the caller's rect
  // test. The proportional maps are Funky's verbatim: cursor windows
  // place the cursor at relative_y*extent/(track-1); plain windows set
  // the offset to relative_y*(extent-track)/(track-1) — the scrollable
  // range over the track. Round-to-nearest (C round, away from zero —
  // the runtime's real/round) then +1 for Funky's 1-based offsets.
  if (window.needs_a_vertical_scrollbar &&
      column >= window.x + window.width - 2 &&
      column < window.x + window.width && row >= window.y + 1 &&
      row < window.y + 1 + window.height) {
    const int relative_y = row - (window.y + 1);
    // Funky's scrollbar_height: the drawn track's row count — the window
    // height less the title row, and less one more when the horizontal
    // bar reserves a row.
    const int scrollbar_height = window.needs_a_horizontal_scrollbar
                                     ? window.height - 2
                                     : window.height - 1;
    if (scrollbar_height > 1) {  // the degenerate-track guard class
      const double divider = static_cast<double>(scrollbar_height - 1);
      if (window.cursor_row.has_value()) {
        window.cursor_row = static_cast<int>(std::round(
                                relative_y * window.content_height / divider)) +
                            1;
      } else {
        window.first_visible_row =
            static_cast<int>(std::round(
                relative_y * (window.content_height - scrollbar_height) /
                divider)) +
            1;
      }
    }
    up_to_date = false;
    return true;
  }

  // The horizontal arm: the bar's row is the window's bottom row, and
  // the strip stops two columns short of the right edge — Funky excludes
  // that corner UNCONDITIONALLY, even when no vertical bar paints there
  // (quirk kept: a lone horizontal bar's last two cells are painted but
  // not clickable).
  if (window.needs_a_horizontal_scrollbar && column >= window.x &&
      column < window.x + window.width - 2 &&
      row == window.y + window.height - 1) {
    const int relative_x = column - window.x;
    const int scrollbar_width =
        window.needs_a_vertical_scrollbar ? window.width - 2 : window.width;
    if (scrollbar_width > 1) {  // the degenerate-track guard class
      const double divider = static_cast<double>(scrollbar_width - 1);
      if (window.cursor_column.has_value()) {
        window.cursor_column =
            static_cast<int>(
                std::round(relative_x * window.content_width / divider)) +
            1;
      } else {
        window.first_visible_column =
            static_cast<int>(std::round(
                relative_x * (window.content_width - scrollbar_width) /
                divider)) +
            1;
      }
    }
    up_to_date = false;
    return true;
  }
  return false;  // neither strip: the press stays plain focus business
}

void WindowManager::paint_window(Window& window) const {
  // The title bar is the window's top row and ALWAYS present — even
  // minimized (a minimized window shrinks to its title line; Funky's
  // layout keeps the title row for every window). Content starts at y+1
  // ("skip title bar", window_manager.fky:600-680).
  const uint32_t title_bar_colour = focused == &window
                                        ? TITLE_BAR_FOCUSED_COLOUR
                                        : TITLE_BAR_UNFOCUSED_COLOUR;

  // Clear the whole band first so a short title does not leave stale cells
  // from an earlier, longer one. Funky clears width+2 (the +2 covers the
  // vertical bar's strip when it shows); fkcpp clears exactly the window
  // geometry — under full-width bands both are identical, and in split
  // panes Funky's overshoot would eat the neighbour's title cells (flagged
  // adaptation: same coverage wherever Funky's is reachable).
  terminal.set_fg_color(term::BLACK);
  terminal.set_bg_color(title_bar_colour);
  terminal.clear_text_attributes();  // NORMAL attributes (Funky parity)
  terminal.clear_region(window.x, window.y, window.width, 1);

  // Title left-aligned at the window's x. Buttons draw AFTER the title
  // (a collision overwrites title cells — Funky's draw order: title first,
  // icons over).
  terminal.draw_text(window.x, window.y, window.title);

  // Title-bar buttons (Funky's do_show_mouse_ui): right-aligned on
  // the title row when mouse reporting is enabled, glyphs at a 2-column
  // stride (glyph + separator; the band was cleared above, so the
  // separators stay blank). Narrow ASCII glyphs per the flagged deviation
  // in window.hpp — one cell each, paint and click geometry agree. Funky
  // right-aligns the icon run at x+viewport_width(+2 with the vertical
  // bar) — the window's right edge either way, which is what this computes
  // from the geometry; the bar strip does not shift the buttons (Funky
  // parity — the title row above the strip stays clear-tinted).
  if (terminal.mouse_reporting != term::mouse_reporting_mode::DISABLED) {
    const std::vector<window_button> buttons = title_bar_buttons_for(window);
    const int last_glyph_column = window.x + window.width - 1;
    for (std::size_t i = 0; i < buttons.size(); ++i) {
      const int glyph_column =
          last_glyph_column - static_cast<int>(buttons.size() - 1 - i) *
                                  TITLE_BAR_BUTTON_SLOT_WIDTH;
      terminal.draw_text(glyph_column, window.y,
                         std::u32string(1, title_bar_button_glyph(buttons[i])));
    }
  }

  // The content band is NOT touched here: it was cleared at creation (clean
  // slate); once the widget work lands, the window's widget repaints it. A
  // minimized window's layout collapses its band to the title line and the
  // accounting) and the freed rows flow to siblings — but the collapsed
  // band's cells are simply left as they are: clearing them would erase
  // widget content the moment a window shrinks.

  // Scrollbars (Funky's $draw_scrollbars, window_manager.fky:745-773):
  // chrome of the window's EDGES, painted over everything in the band —
  // the vertical bar occupies the 2 reserved columns right of the content
  // viewport, the horizontal bar the reserved row below it. A minimized
  // window has no viewport to bar (its band is the title line), and the
  // bars only exist at all when the content demands them (the C7a
  // computation — settled 2026-12-25).
  if (window.size_state != window_size_state::MINIMIZED) {
    paint_window_scrollbars(window);
  }
}

void WindowManager::paint_window_scrollbars(Window& window) const {
  // Funky's $draw_scrollbars geometry, in the draw scope's bindings:
  // x/y = the window origin with y past the title row (Funky's `inc &y`),
  // width/height = the RESERVED viewport (content_width_of/content_height_of
  // — band_width_of/band_height_of here), total = the content extent, pos =
  // the scroll offset. The vertical bar's total is the RAW extent height;
  // only the horizontal one extends by a cursor standing beyond the
  // content (Funky lines 766-768 — the asymmetry is Funky's, transcribed;
  // the necessity computation extends both).
  const int viewport_width = band_width_of(window);
  const int viewport_height = band_height_of(window);
  const int bar_x = window.x + viewport_width;
  const int bar_y = window.y + 1;  // content top (Funky: skip title bar)

  if (window.needs_a_vertical_scrollbar) {
    draw_vertical_slider(terminal, bar_x, bar_y, 2, viewport_height,
                         window.content_height, viewport_height,
                         window.first_visible_row);
    if (window.needs_a_horizontal_scrollbar) {
      // The corner where both bars meet: cleared WHITE so neither bar's
      // stale cells show through the gap (Funky lines 754-757).
      terminal.set_bg_color(term::WHITE);
      terminal.clear_region(bar_x, bar_y + viewport_height, 2, 1);
    }
  }
  if (window.needs_a_horizontal_scrollbar) {
    int total = window.content_width;
    if (window.cursor_column.has_value()) {
      total = std::max(total, *window.cursor_column);
    }
    draw_horizontal_slider(terminal, window.x, bar_y + viewport_height,
                           viewport_width, 1, total, viewport_width,
                           window.first_visible_column);
  }
}

}  // namespace fkcpp::wm
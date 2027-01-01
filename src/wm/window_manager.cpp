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
#include <fkcpp/wm/band_layout.hpp>  // layout_leaf_bands (band geometry)
#include <fkcpp/wm/pane_layout.hpp>  // PaneLayout (the column allocation)
#include <fkcpp/wm/slider.hpp>       // shared slider primitives (widget layer)

namespace fkcpp::wm {

Window& WindowManager::create_window(window_container& container,
                                     const std::string& title) {
  // Michael's ruling (2026-12-31): placement must name a container. The
  // manager itself is the container only in flat-stack mode — creating
  // through it while explicit panes exist throws: those windows would
  // land in a root pane no pass paints. Foreign containers throw too (the
  // ownership-guard precedent: the container must be this desktop's).
  if (&container == this) {
    if (!panes.empty()) {
      throw std::invalid_argument(
          "create_window: the desktop has explicit panes — placement must "
          "name one (the manager-as-container is the single-area case)");
    }
  } else {
    Pane* as_pane = dynamic_cast<Pane*>(&container);
    if (as_pane == nullptr || !owns_pane(*as_pane)) {
      throw std::invalid_argument(
          "create_window: the container is not a pane of this desktop");
    }
  }

  // unique_ptr(new ...) rather than make_unique: the Window constructor is
  // private (only the owning manager builds windows), and make_unique's
  // `new` would run inside <memory> where the friendship does not reach —
  // in C terms, this is the malloc whose ownership transfers immediately.
  std::unique_ptr<Window> window(new Window(title));
  container.bands().push_back(window.get());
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

std::vector<Window*>& WindowManager::bands() {
  // The manager-as-container (window_container interface): the root pane's
  // band stack — the desktop's single area for applications without
  // explicit panes. create_window guards the mixed case (panes exist +
  // manager-as-container throws).
  return root_pane.bands();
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
  // Scrub the closed window from every band stack (the panes and the root
  // pane hold non-owning Window*) BEFORE erasing, then relayout so
  // the surviving bands re-stack over the freed rows. Structural change:
  // eager like create_window's.
  for (Pane* unit : layout_units()) {
    auto& bands = unit->bands();
    bands.erase(std::remove(bands.begin(), bands.end(), &window), bands.end());
  }
  {
    // The root pane counts even in column mode (a window placed there
    // before the first add_pane, if any slipped past the migration).
    auto& bands = root_pane.bands();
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
  const PaneRect old_rect{window.x, window.y, window.width, window.height};
  window.size_state = window_size_state::MINIMIZED;
  relayout();

  // Ruling 2's clean slate (settled 2026-12-31): the collapsed band's old
  // content rows clear to defaults where no LIVE band covers them any more —
  // the siblings that absorbed rows repaint their own cells every pass, and
  // an uncovered stretch would otherwise freeze as residue. The mutation-time
  // placement follows close_window's departure-restoration precedent: the WM
  // writes the canvas here, update() diffs it afterwards. Direct size_state
  // writes bypass this path by design (the arming caveat in the header).
  const int freed_top = old_rect.y + 1;
  const int freed_bottom = old_rect.y + old_rect.height;
  int run_start = -1;
  for (int row = freed_top; row < freed_bottom; ++row) {
    bool covered = false;
    for (Pane* unit : layout_units()) {
      for (Window* band : unit->bands()) {
        if (band == &window ||
            band->size_state == window_size_state::MINIMIZED) {
          continue;
        }
        const bool x_overlap = band->x < old_rect.x + old_rect.width &&
                               band->x + band->width > old_rect.x;
        if (x_overlap && band->y <= row && row < band->y + band->height) {
          covered = true;
          break;
        }
      }
      if (covered) break;
    }
    if (!covered && run_start < 0) {
      run_start = row;
    } else if (covered && run_start >= 0) {
      terminal.set_fg_color(term::DEFAULT_FG_COLOR);
      terminal.set_bg_color(term::DEFAULT_BG_COLOR);
      terminal.clear_text_attributes();
      terminal.clear_region(old_rect.x, run_start, old_rect.width,
                            row - run_start);
      run_start = -1;
    }
  }
  if (run_start >= 0) {
    terminal.set_fg_color(term::DEFAULT_FG_COLOR);
    terminal.set_bg_color(term::DEFAULT_BG_COLOR);
    terminal.clear_text_attributes();
    terminal.clear_region(old_rect.x, run_start, old_rect.width,
                          freed_bottom - run_start);
  }
}

void WindowManager::enlarge(Window& window) {
  require_owned_window(window, "enlarge");
  if (window.size_state == window_size_state::MINIMIZED) {
    // Funky's un-minimize branch: restore normal sharing. Funky also
    // clears the WM-level maximized_of here — no fkcpp counterpart:
    // maximization is per-pane window state, so there is no manager-wide
    // flag to clear.
    window.size_state = window_size_state::NORMAL;
  } else {
    window.size_state = window_size_state::MAXIMIZED;
    // One maximized window per pane (Funky's single-maximized semantics,
    // scoped to the pane): de-maximize this pane's other bands. A window
    // maximized in ANOTHER pane is untouched — maximization is per-pane.
    Pane& pane = pane_containing(window);
    for (Window* band : pane.bands()) {
      if (band != &window && band->size_state == window_size_state::MAXIMIZED) {
        band->size_state = window_size_state::NORMAL;
      }
    }
  }
  relayout();
}

void WindowManager::set_fixed_content_rows(Window& window,
                                           std::optional<int> content_rows) {
  require_owned_window(window, "set_fixed_content_rows");
  // Fixed-band request (Funky's size_of, create_window's SIZE parameter):
  // writing the field alone lacks the arming path — band geometry is
  // structural, so the request rides the same eager-relayout route as
  // shrink/enlarge (the size_state precedent). No clean-slate clearing
  // here: relayout re-tiles the leaf completely, every row stays covered
  // by a live band, and the next update() repaints them all.
  window.fixed_content_rows = content_rows;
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

bool WindowManager::owns_pane(const Pane& pane) const {
  // Membership guard for the column operations: unique_ptr storage, so
  // panes compare by address (appending or removing others never moves
  // the objects).
  return std::any_of(panes.begin(), panes.end(),
                     [&pane](const std::unique_ptr<Pane>& owned) {
                       return owned.get() == &pane;
                     });
}

Pane& WindowManager::pane_containing(const Window& window) {
  // Derived by scan — the membership lives in the band stacks (the panes
  // and the root pane), so no second store exists to drift out of sync.
  for (auto& pane : panes) {
    if (std::find(pane->bands().begin(), pane->bands().end(), &window) !=
        pane->bands().end()) {
      return *pane;
    }
  }
  if (std::find(root_pane.bands().begin(), root_pane.bands().end(), &window) !=
      root_pane.bands().end()) {
    return root_pane;
  }
  // Unreachable under the model's invariants (every live window sits in
  // exactly one stack: create joins its container's, add_pane migrates the
  // root stack into the first column, remove_pane reabsorbs before
  // erasing, close_window scrubs) — the last-resort path for a broken
  // invariant says so.
  throw std::logic_error(
      "pane_containing: no band stack holds the window — "
      "invariant violated");
}

// ============================================================================
// Pane operations (flat pane model — Michael's ruling 2026-12-31)
// ============================================================================

Pane& WindowManager::add_pane() {
  // The new column joins at the right end. Flat-stack windows migrate into
  // the FIRST column — the split layout's "bands move to the first half"
  // rule, carried over: root_pane is not laid out once columns exist, so
  // adding a pane must never orphan a window.
  panes.push_back(std::unique_ptr<Pane>(new Pane()));
  if (!root_pane.bands().empty()) {
    auto& target = panes.front()->bands();
    target.insert(target.end(), root_pane.bands().begin(),
                  root_pane.bands().end());
    root_pane.bands().clear();
  }
  // Equal slice for the newcomer; the existing panes keep their
  // proportions within the remainder (floor shares, the LAST entry
  // absorbs the rounding so the vector sums to exactly 1000).
  const int count = static_cast<int>(panes.size());
  const int new_share = 1000 / count;
  const int remainder = 1000 - new_share;
  for (std::size_t i = 0; i + 1 < panes.size(); ++i) {
    panes[i]->width_share_pero_mille =
        (panes[i]->width_share_pero_mille * remainder) / 1000;
  }
  panes.back()->width_share_pero_mille = new_share;
  relayout();
  return *panes.back();
}

void WindowManager::remove_pane(Pane& pane) {
  // Ownership guard (the stale-handle precedent, restated for references):
  // the pane must be one of this desktop's columns. Removing the root pane
  // is meaningless — it is not a column and stays permanent.
  if (!owns_pane(pane)) {
    throw std::invalid_argument(
        "remove_pane: the pane is not a column of this desktop");
  }
  auto it = std::find_if(panes.begin(), panes.end(),
                         [&pane](const std::unique_ptr<Pane>& owned) {
                           return owned.get() == &pane;
                         });
  // No window is ever destroyed by a pane removal: the dying column's
  // bands reabsorb into the FIRST surviving pane (the successor rule the
  // split layout established); when that was the last column they go to
  // the root pane and the desktop falls back to flat-stack mode.
  std::vector<Window*> reabsorbed = std::move(pane.bands());
  panes.erase(it);
  if (panes.empty()) {
    auto& target = root_pane.bands();
    target.insert(target.end(), reabsorbed.begin(), reabsorbed.end());
  } else {
    auto& target = panes.front()->bands();
    target.insert(target.end(), reabsorbed.begin(), reabsorbed.end());
  }
  // Re-normalise the survivors proportionally onto 1000 (the removed
  // column's share goes with it), last entry absorbing the rounding.
  renormalize_shares();
  relayout();
}

void WindowManager::set_pane_width(Pane& pane, int cells) {
  if (!owns_pane(pane)) {
    throw std::invalid_argument(
        "set_pane_width: the pane is not a column of this desktop");
  }
  const PaneRect region = current_window_region();
  const std::size_t count = panes.size();
  pane.width_share_pero_mille =
      PaneLayout::width_request_to_share(cells, region, count);
  // The other columns keep their proportions within the remainder
  // (1000 - the request), the LAST of them absorbing the rounding so the
  // vector sums to exactly 1000 — allocate() divides by that sum, so an
  // unnormalised remainder would skew every column.
  if (count > 1) {
    const int remainder = 1000 - pane.width_share_pero_mille;
    long long other_sum = 0;
    for (const auto& owned : panes) {
      if (owned.get() != &pane) {
        other_sum += std::max(0, owned->width_share_pero_mille);
      }
    }
    int assigned = 0;
    for (std::size_t i = 0; i < count; ++i) {
      if (panes[i].get() == &pane) {
        continue;
      }
      const bool last_other = [&]() {
        for (std::size_t j = i + 1; j < count; ++j) {
          if (panes[j].get() != &pane) {
            return false;
          }
        }
        return true;
      }();
      if (last_other) {
        panes[i]->width_share_pero_mille = remainder - assigned;
      } else {
        const int scaled =
            other_sum > 0 ? static_cast<int>(
                                std::max(0, panes[i]->width_share_pero_mille) *
                                remainder / other_sum)
                          : remainder / static_cast<int>(count - 1);
        panes[i]->width_share_pero_mille = scaled;
        assigned += scaled;
      }
    }
  }
  relayout();
  // The per-mille conversion can overshoot by a column on pane spaces
  // above the ~1000-column granularity bound; correct against the REALISED
  // width so the app always gets what it asked for (a bounded walk — one
  // per-mille step is at most one column here).
  for (int attempt = 0; attempt < 2 && pane.rectangle.width != cells;
       ++attempt) {
    if (pane.rectangle.width > cells) {
      pane.width_share_pero_mille -= 1;
    } else {
      pane.width_share_pero_mille += 1;
    }
    relayout();
  }
}

void WindowManager::renormalize_shares() {
  // Scale the existing shares proportionally onto exactly 1000, the LAST
  // entry absorbing the rounding remainder (PaneLayout's rule — integer
  // cells always sum exactly). A zero or negative sum divides equally.
  const std::size_t count = panes.size();
  if (count == 0) {
    return;
  }
  long long sum = 0;
  for (const auto& owned : panes) {
    sum += std::max(0, owned->width_share_pero_mille);
  }
  int assigned = 0;
  for (std::size_t i = 0; i + 1 < count; ++i) {
    const int share = std::max(0, panes[i]->width_share_pero_mille);
    if (sum <= 0) {
      // Equal division: base cells each, the last entry takes the rest.
      panes[i]->width_share_pero_mille = 1000 / static_cast<int>(count);
      assigned += panes[i]->width_share_pero_mille;
    } else {
      const int scaled = static_cast<int>(share * 1000 / sum);
      panes[i]->width_share_pero_mille = scaled;
      assigned += scaled;
    }
  }
  panes.back()->width_share_pero_mille = 1000 - assigned;
}

std::vector<Pane*> WindowManager::layout_units() {
  // The explicit columns when the desktop has them, else the root pane
  // alone (flat-stack mode). Reading order = left to right.
  std::vector<Pane*> units;
  if (panes.empty()) {
    units.push_back(&root_pane);
    return units;
  }
  for (auto& owned : panes) {
    units.push_back(owned.get());
  }
  return units;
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
      // Button-row click (Funky's handle_mouse_click dialog branch: the
      // widget rectangle under the cursor runs its handler): hit-test the
      // drawn " label " spans of the centred row — the SAME geometry
      // $draw_dialog paints with — focus the clicked button and activate
      // it, the close-then-fire path SPACE/ENTER take. A click in the
      // centring margins or the inter-button gap hits no widget:
      // swallowed no-op (Funky consumes too).
      if (content_row == row) {
        const int row_width = button_row_width(*button_row);
        int button_x = box.x + (box.width - row_width) / 2;
        for (std::size_t button_index = 0;
             button_index < button_row->size(); ++button_index) {
          const int drawn_width =
              static_cast<int>((*button_row)[button_index].label.size()) + 2;
          if (column >= button_x && column < button_x + drawn_width) {
            dialog->focused_option = widgets_before_this_item +
                                     static_cast<int>(button_index);
            activate_focused_dialog_widget();  // the click IS the SPACE handler
            return;
          }
          button_x += drawn_width + 2;  // the gap after each button
        }
        return;  // on the button row but between/around buttons: no-op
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
    // converts once here. Title-row presses route to the button
    // hit-test, bar strips to the scrollbar cond, and a plain content
    // press on a CURSOR window places its cursor (below).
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
        if (!handle_scrollbar_click(*mouse, candidate) && row > candidate.y &&
            candidate.cursor_row.has_value() && candidate.content_height >= 1) {
          // A plain content press on a CURSOR window places the cursor on
          // the clicked row — our design for list-style selection (Funky's
          // plain-content arm is focus-only, window_manager.fky:2433). The
          // row maps through the view offset; presses past the content end
          // clamp to the last row. The column stays put — selection
          // semantics are row-based.
          const int relative_row = row - (candidate.y + 1);
          candidate.cursor_row = std::clamp(
              candidate.first_visible_row + relative_row, 1,
              candidate.content_height);
          up_to_date = false;
        }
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

// The reserved viewport reads go through Window::viewport_width /
// viewport_height directly (window.hpp carries the Funky anchors): one
// source of truth for apps and the WM alike — the viewer paints its
// content into the same numbers the move bounds enforce.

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
  if (window.fixed_content_rows.has_value()) {
    // Funky's fixed branch skips maybe_add_scrollbars entirely and forces
    // both bars off (window_manager.fky:993-1000): a fixed band shows
    // exactly the rows it asked for — no bars, and no offset clamping
    // either (the app owns what a fixed band displays).
    window.needs_a_horizontal_scrollbar = false;
    window.needs_a_vertical_scrollbar = false;
    return;
  }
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
               std::max(1, max_x - window.viewport_width() + 1));
  window.first_visible_row =
      std::min(window.first_visible_row,
               std::max(1, max_y - window.viewport_height() + 1));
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
  if (window.first_visible_column + window.viewport_width() <=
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
  if (window.first_visible_row + window.viewport_height() <=
      window.content_height) {
    window.first_visible_row += 1;
    up_to_date = false;
  }
}

void WindowManager::move_page_up(Window& window) {
  const int band = window.viewport_height();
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
  const int band = window.viewport_height();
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
      window.content_width - window.viewport_width() + 1;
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
  window.first_visible_row =
      window.content_height - window.viewport_height() + 1;
  // No floor at 1 — same transcription note as move_end.
  up_to_date = false;
}

// ============================================================================
// Scroll-follow (Funky check_contents, window_manager.fky:520-576)
// ============================================================================

void WindowManager::check_contents() {
  for (auto& owned_window : windows) {
    Window& window = *owned_window;
    const int band_height = window.viewport_height();
    const int band_width = window.viewport_width();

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
  // move functions then read the reserved viewport through Window::
  // viewport_height / viewport_width, exactly Funky's content_height_of /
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

  // Paint order = column order: pane by pane (left to right), bands
  // top-to-bottom inside each pane. The rectangles are disjoint, so windows
  // no longer paint over each other. The Terminal's two-buffer diff turns
  // the repaint into a minimal escape stream — unchanged cells emit nothing.
  for (Pane* unit : layout_units()) {
    for (Window* window : unit->bands()) {
      paint_window(*window);
    }
  }

  // The pane borders ride between the two layers (settled 2026-12-31):
  // AFTER every window band — window contents never cover a border — and
  // BEFORE all overlays, so menus and dialog boxes paint over them.
  paint_pane_dividers();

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

PaneRect WindowManager::current_window_region() const {
  // The chrome bands carve the window region out of the terminal: the top row
  // belongs to the chrome band when menus OR status exist (Funky's first_y
  // = 2 condition, $update_everything's own computation — layout_windows'
  // menus-only check is an inconsistency this unifies), the bottom rows to
  // the message line (calc_message_height). available_height = height -
  // insets, Funky's arithmetic — the panes only ever see what is left.
  const int top_inset = (menus.empty() && !status.has_value()) ? 0 : 1;
  const int bottom_inset = message_height();
  const int window_height =
      std::max(0, terminal.height - top_inset - bottom_inset);
  return PaneRect{0, top_inset, terminal.width, window_height};
}

void WindowManager::relayout() {
  // Derive every rectangle from the live terminal bounds, then lay out each
  // unit's band stack (the layout accounting: title rows first, remaining
  // rows distributed evenly, minimized bands collapsed — ALWAYS, focused or
  // not, per the 2026-12-31 ruling). root_bounds records the TERMINAL bounds
  // we laid out for — update()'s resize check compares against them. Eager
  // on every structural change, so geometry is never stale between passes.
  root_bounds = PaneRect{0, 0, terminal.width, terminal.height};
  const PaneRect window_region = current_window_region();

  if (panes.empty()) {
    // Flat-stack mode: the root pane IS the single area (Funky's stack).
    root_pane.rectangle = window_region;
    layout_leaf_bands(root_pane.rectangle, root_pane.bands());
    for (Window* window : root_pane.bands()) {
      compute_scrollbar_needs(*window);
    }
    return;
  }

  // Column mode: the shares divide the pane space — gutters carved between
  // adjacent columns, floor shares with the last pane absorbing the
  // remainder (PaneLayout, the proven tree arithmetic flattened).
  std::vector<int> shares;
  shares.reserve(panes.size());
  for (const auto& owned : panes) {
    shares.push_back(owned->width_share_pero_mille);
  }
  std::vector<PaneRect> rects;
  PaneLayout::allocate(window_region, shares, rects);
  for (std::size_t i = 0; i < panes.size(); ++i) {
    panes[i]->rectangle = rects[i];
    layout_leaf_bands(rects[i], panes[i]->bands());
    // Scrollbar necessity rides the geometry: every band re-derives its
    // needs flags + offset clamps the moment its rectangle changes
    // (Funky's layout_windows calls maybe_add_scrollbars per window).
    for (Window* window : panes[i]->bands()) {
      compute_scrollbar_needs(*window);
    }
  }
}

namespace {

// The title-bar button glyphs — Funky's fullwidth forms (window.hpp's
// window_button comment): '＋' enlarge, '－' shrink, 'Ｘ' close. Each
// occupies two cells, so painted geometry, terminal rendering and click
// spans all agree on the same span.
char32_t title_bar_button_glyph(window_button button) {
  // Funky's to_string set (window_manager.fky:230-232): fullwidth forms,
  // two cells each (East-Asian width) — the paint and the hit-test agree
  // on the same cell geometry.
  if (button == window_button::ENLARGE) {
    return U'＋';
  }
  if (button == window_button::SHRINK) {
    return U'－';
  }
  return U'Ｘ';  // close — the only remaining enumerator
}

// One button's painted slot: the fullwidth glyph (2 cells) plus its
// separating blank column = Funky's "icons joined with spaces" geometry.
constexpr int TITLE_BAR_BUTTON_SLOT_WIDTH = 3;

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

int WindowManager::title_bar_button_run_start(const Window& window) {
  // Settled 2026-12-31 (revised): the icon run is RIGHT-ALIGNED at the
  // band's right edge — Funky's own anchor (right_x = x+width,
  // window_manager.fky:657-660) — and the run's width is dynamic in the
  // button count: n buttons span 3n-1 cells (a 2-cell glyph + separator
  // each, no trailing separator), so the run starts at x+width-(3n-1) and
  // the final glyph's cell lands ON the band's last column. A minimized /
  // maximized window offers two buttons: the area narrows and stays
  // right-aligned. The earlier inboard-margin experiment (5 columns) was
  // computed against the app-side rule column, which no longer exists —
  // the pane border lives in its own gutter cell (outside every pane's
  // rectangle), so no button can collide with it. Funky's hit slots keep
  // their shape (window_manager.fky:2316-2318: a 2-cell span per button on
  // the same stride) — paint and clicks derive from this one function.
  return window.x + window.width -
         (static_cast<int>(title_bar_buttons_for(window).size()) *
              TITLE_BAR_BUTTON_SLOT_WIDTH -
          1);
}

bool WindowManager::handle_title_bar_button_click(const term::MouseEvent& mouse,
                                                  Window& window) {
  // The title-bar button hit-test (Funky's handle_windows title-row branch):
  // the icon run right-aligns at the band's right edge in BOTH scrollbar
  // states (title_bar_button_run_start), and each button owns a slot of
  // glyph (2 cells) + separator. A hit anywhere on the run's painted cells
  // runs the action (button hits do NOT change focus — Funky parity); a
  // miss focuses the window like any other title-row press. CLOSE closes
  // directly (flagged deviation — see the header comment); shrink/enlarge
  // call the pinned WM operations.
  const std::vector<window_button> buttons = title_bar_buttons_for(window);
  const int run_start_column = title_bar_button_run_start(window);
  for (std::size_t i = 0; i < buttons.size(); ++i) {
    const int glyph_column =
        run_start_column + static_cast<int>(i) * TITLE_BAR_BUTTON_SLOT_WIDTH;
    if (mouse.x - 1 < glyph_column || mouse.x - 1 > glyph_column + 1) {
      continue;  // outside this slot's glyph+separator span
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

  // Title-bar buttons (Funky's do_show_mouse_ui): the icon run right-aligns
  // at the window's right edge — x+width, or x+width+2 when a vertical
  // scrollbar reserves its strip (Funky's right_x, window_manager.fky:
  // 657-660) — glyphs Funky's fullwidth ＋ － Ｘ at a 3-column slot
  // stride (glyph + separator, "icons joined with spaces"). The band was
  // cleared above, so the separators stay blank. The hit-test derives its
  // spans from the same run start (title_bar_button_run_start), so paint
  // and clicks cannot disagree.
  if (terminal.mouse_reporting != term::mouse_reporting_mode::DISABLED) {
    const std::vector<window_button> buttons = title_bar_buttons_for(window);
    const int run_start_column = title_bar_button_run_start(window);
    for (std::size_t i = 0; i < buttons.size(); ++i) {
      const int glyph_column =
          run_start_column + static_cast<int>(i) * TITLE_BAR_BUTTON_SLOT_WIDTH;
      terminal.draw_text(glyph_column, window.y,
                         std::u32string(1, title_bar_button_glyph(buttons[i])));
    }
  }

  // The content band: FIRST clear it with the window's background colour,
  // then blit the canvas's visible slice into it at the band origin. The
  // per-pass clear is Funky's $show_contents safety net (window_manager.fky:
  // "clear view &terminal" with the window's clear colour before copying):
  // without it, cells the blit does not cover — rows below a short
  // content end, columns past a short line, strips a scrollbar left when
  // it disappeared, cells a resize shifted into the band — would survive
  // as screen residue. fkcpp clears the FULL content band (width ×
  // height-1) rather than just the reserved viewport: the slider strips
  // repaint fully anyway, and the wider clear also covers a bar's old
  // strip the moment the bar goes away. The window canvas's background
  // colour IS the window's clear colour (Funky's clear_colour_of, default
  // WHITE = fkcpp's DEFAULT_BG_COLOR).
  //
  // The gate follows the 2026-12-31 ruling: minimized windows ALWAYS
  // collapse to their title line (Funky's focused-exclusion quirk is gone —
  // it read as broken) and paint no content. The band-region clear below
  // covers the DIRECT-WRITE path (size_state set without a relayout: the
  // rect has not collapsed yet, so the old rows would otherwise freeze); in
  // the real collapse flow shrink() already cleared the freed rows at
  // mutation time and this clear is a no-op. Siblings that absorbed rows
  // repaint their own cells every pass — ownership of those rows moved with
  // the geometry, and only UNCOVERED rows ever needed the clean slate.
  const bool minimized = window.size_state == window_size_state::MINIMIZED;
  if (minimized) {
    // A minimized window paints no content. Clearing its band region here
    // covers the DIRECT-WRITE path (size_state set without a relayout — the
    // rect has not collapsed yet, so the old rows would otherwise freeze);
    // in the real collapse flow the rect is already one row tall and this
    // clear is a no-op — shrink() cleared the freed rows at mutation time
    // (the close_window departure-restoration pattern).
    terminal.set_fg_color(term::DEFAULT_FG_COLOR);
    terminal.set_bg_color(term::DEFAULT_BG_COLOR);
    terminal.clear_text_attributes();
    terminal.clear_region(window.x, window.y + 1, window.width,
                          window.height - 1);
  } else {
    terminal.set_bg_color(window.canvas.drawing_bg_color());
    terminal.set_fg_color(window.canvas.drawing_fg_color());
    terminal.clear_text_attributes();
    terminal.clear_region(window.x, window.y + 1, window.width,
                          window.height - 1);
  }

  // The blit: the window's canvas visible slice onto the screen Canvas at
  // the band origin. This is Michael's model made concrete —
  // "scrolling a window is just copying another part of the window's canvas
  // to the terminal" (settled 2026-12-26, window-canvas concept Step 1).
  // Funky's $show_contents (window_manager.fky:673-700) does the same per
  // row via content(cy); fkcpp's cell-grid canvas blits the whole visible
  // slice in one copy_region_to call. The view offset (first_visible_row/
  // column) selects WHICH PART of the canvas is copied; scrolling needs
  // zero app work — the canvas is content-sized, not viewport-sized.
  // Minimized windows have no content band to blit (their band collapsed
  // to the title line and the clear above left the freed rows clean); a
  // maximized window's band fills the pane but the blit geometry is
  // identical.
  if (!minimized && window.content_height > 0 && window.content_width > 0) {
    const int viewport_width = window.viewport_width();
    const int viewport_height = window.viewport_height();
    if (viewport_width > 0 && viewport_height > 0) {
      // The source rectangle in canvas coordinates: rows
      // [first_visible_row-1, first_visible_row-1+viewport_height), columns
      // [first_visible_column-1, first_visible_column-1+viewport_width).
      // Canvas coordinates are 0-based; the scroll state is 1-based Funky
      // parity (Window's field docs), hence the -1.
      const int source_row = window.first_visible_row - 1;
      const int source_column = window.first_visible_column - 1;

      // The destination rectangle in screen Canvas coordinates: the band's
      // content area starts at (window.x, window.y+1) — the title row is
      // window.y, content starts one row below (Funky parity).
      const int target_column = window.x;
      const int target_row = window.y + 1;

      // Blit the visible slice. copy_region_to clips both source and
      // destination per cell, so an offset that reads past the canvas end
      // or writes past the screen edge is safe (the C7 scroll clamp keeps
      // offsets in range anyway, but the blit does not trust it).
      window.canvas.copy_region_to(terminal, source_column, source_row,
                                   viewport_width, viewport_height,
                                   target_column, target_row);
    }
  }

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

void WindowManager::paint_pane_dividers() const {
  // The pane borders (settled 2026-12-31): the 1-cell gutters between
  // adjacent columns of the flat pane model — belonging to no pane, so
  // window contents structurally cannot cover them. Painted AFTER all
  // window bands and BEFORE all overlays: menus and dialog boxes paint over
  // the borders. A gutter exists where the next column starts one cell past
  // this column's edge (PaneLayout carves it whenever the region is wide
  // enough; a degenerate narrow region tiles edge-to-edge with no borders).
  // Colours reproduce the settled look: the scheme's background under the
  // rule in its text colour.
  if (panes.size() < 2) {
    return;  // no column boundaries (flat-stack mode has none)
  }
  std::vector<int> gutter_columns;
  for (std::size_t i = 0; i + 1 < panes.size(); ++i) {
    const int edge = panes[i]->rectangle.x + panes[i]->rectangle.width;
    if (panes[i + 1]->rectangle.x == edge + 1) {
      gutter_columns.push_back(edge);
    }
  }
  if (gutter_columns.empty()) {
    return;
  }
  const colour_scheme& scheme = current_colour_scheme();
  terminal.set_bg_color(scheme.background_colour);
  terminal.set_fg_color(scheme.text_colour);
  terminal.clear_text_attributes();
  for (const int column : gutter_columns) {
    // The rule spans the columns' shared vertical extent (panes are full-
    // region tall): down the gutter cell, over every window region row.
    const int top = panes[0]->rectangle.y;
    const int height = panes[0]->rectangle.height;
    for (int row = top; row < top + height; ++row) {
      terminal.draw_text(column, row, std::u32string(1, U'\u2502'));  // │
    }
  }
}

void WindowManager::paint_window_scrollbars(Window& window) const {
  // Funky's $draw_scrollbars geometry, in the draw scope's bindings:
  // x/y = the window origin with y past the title row (Funky's `inc &y`),
  // width/height = the RESERVED viewport (content_width_of/content_height_of
  // — Window::viewport_width/viewport_height here), total = the content extent,
  // pos = the scroll offset. The vertical bar's total is the RAW extent height;
  // only the horizontal one extends by a cursor standing beyond the
  // content (Funky lines 766-768 — the asymmetry is Funky's, transcribed;
  // the necessity computation extends both).
  const int viewport_width = window.viewport_width();
  const int viewport_height = window.viewport_height();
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
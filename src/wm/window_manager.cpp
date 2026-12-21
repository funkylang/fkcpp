#include <fkcpp/wm/window_manager.hpp>

#include <algorithm>  // std::find_if / std::any_of / std::min / std::max
#include <cstddef>    // std::size_t
#include <iterator>   // std::next / std::prev / std::distance
#include <stdexcept>  // std::invalid_argument

#include <fkcpp/color.hpp>  // BLACK for the title-bar text
#include <fkcpp/keys.hpp>   // KeyEvent / MouseEvent / KC (routing types)

namespace fkcpp::wm {

Window& WindowManager::create_window(const std::string& title) {
  // unique_ptr(new ...) rather than make_unique: the Window constructor is
  // private (only the owning manager builds windows), and make_unique's
  // `new` would run inside <memory> where the friendship does not reach —
  // in C terms, this is the malloc whose ownership transfers immediately.
  std::unique_ptr<Window> window(new Window(title));
  assign_full_screen_geometry(*window);
  windows.push_back(std::move(window));
  // The new window takes focus (Funky parity: creating a window makes it
  // the active one — window_manager.fky's create path).
  focused = windows.back().get();

  // Clean slate under the title bar, ONCE: the content band is empty when
  // the window appears. Later updates do NOT re-clear it — the Canvas holds
  // the desired state between passes (the Terminal two-buffer contract),
  // and from C2 on the band belongs to the window's widget, not to the WM.
  // (Painted through `focused`, not `window`: the unique_ptr was moved into
  // the list above and is null now.)
  terminal.set_fg_color(term::DEFAULT_FG_COLOR);
  terminal.set_bg_color(term::DEFAULT_BG_COLOR);
  terminal.clear_text_attributes();
  if (focused->height > 1) {
    terminal.clear_region(focused->x, focused->y + 1, focused->width,
                          focused->height - 1);
  }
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
  windows.erase(window_it);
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
  const bool is_owned =
      std::any_of(windows.begin(), windows.end(),
                  [&window](const std::unique_ptr<Window>& owned_window) {
                    return owned_window.get() == &window;
                  });
  if (!is_owned) {
    throw std::invalid_argument(
        "focus_window: the window is not owned by this manager");
  }
  focused = &window;
}

Window* WindowManager::focused_window() { return focused; }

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
  // Funky's prepare_update cycle (window_manager.fky:490-518): when a
  // mutation left the manager not up to date, scroll-follow runs BEFORE
  // painting — the cursor stays visible in the band it was moved into.
  // Layout recomputation joins this spot in C3.
  if (!up_to_date) {
    check_contents();
    up_to_date = true;
  }

  // Paint order = creation order; until the pane tree (C3) assigns distinct
  // geometry, every window is full-screen and later windows paint over
  // earlier ones. The Terminal's two-buffer diff turns the repaint into a
  // minimal escape stream — unchanged cells emit nothing.
  for (auto& owned_window : windows) {
    paint_window(*owned_window);
  }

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

void WindowManager::assign_full_screen_geometry(Window& window) const {
  window.x = 0;
  window.y = 0;
  window.width = terminal.width;
  window.height = terminal.height;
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

  // The content band is NOT touched here: it was cleared once at creation
  // (clean slate), and from C2 on the window's widget paints it. A
  // minimized window skips its band entirely (R3) — with no widget yet
  // that means "leave the cells as they are", and the freed rows belong
  // to siblings once the pane tree lands in C3.
}

}  // namespace fkcpp::wm
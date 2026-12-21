#include <fkcpp/wm/window_manager.hpp>

#include <algorithm>  // std::find_if / std::any_of
#include <cstddef>    // std::size_t
#include <iterator>   // std::next / std::prev / std::distance
#include <stdexcept>  // std::invalid_argument

#include <fkcpp/color.hpp>  // BLACK for the title-bar text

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

std::string WindowManager::update() {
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
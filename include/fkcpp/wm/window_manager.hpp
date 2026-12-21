#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <fkcpp/wm/window.hpp>  // Window + window_size_state
#include <fkcpp/terminal.hpp>   // the Canvas paint surface (wm paints into it)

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

  // Create a window owned by this manager; the new window gets focus and
  // full-screen geometry (the C1a' layout — the pane tree arrives in C3,
  // concept §C.5). The reference stays valid for the manager's lifetime or
  // until close_window() (Window* identity is stamped at construction and
  // nothing about a window is ever copied, §C.4).
  Window& create_window(const std::string& title);

  // Close a window and free it. Closing the focused window moves focus to
  // its successor (wrapping to the first), or to no window when the last
  // one closes. The reference passed in must be a live window of this
  // manager; identity comparison guards against foreign pointers.
  void close_window(Window& window);

  // Focus cycling (§C.4: exactly one focused window). With no windows, all
  // focus calls are inert and focused_window() returns nullptr.
  void focus_next_window();
  void focus_previous_window();
  void focus_window(Window& window);
  Window* focused_window();

  // Pure render pass (§12 ruling 2): paint every window's title bar and
  // content band into the Canvas (later windows paint over earlier ones
  // until the pane tree assigns distinct geometry in C3), then return the
  // Terminal's escape diff. An empty string means nothing changed — the
  // app skips the write.
  std::string update();

 private:
  // Assign the C1a' full-screen geometry to a window (x/y at the origin,
  // width/height from the Canvas). The pane-tree layout replaces this in
  // C3; keeping it a named step makes that swap explicit.
  void assign_full_screen_geometry(Window& window) const;

  // Paint one window: focus-tinted title bar (R3 — always present, even
  // minimized) + content band. Title-bar colours follow Funky's
  // $update_everything (window_manager.fky:600-680): focused
  // TITLE_BAR_FOCUSED_COLOUR, unfocused TITLE_BAR_UNFOCUSED_COLOUR, black
  // text, attributes cleared, title left-aligned at the window's x.
  void paint_window(Window& window) const;

  term::Terminal& terminal;
  std::vector<std::unique_ptr<Window>> windows;
  Window* focused = nullptr;

  // Title-bar background colours — Funky parity (window_manager.fky
  // $update_everything, lines 600-680). Named constants per the naming
  // doctrine: the raw values carry no meaning to a reader.
  static constexpr uint32_t TITLE_BAR_FOCUSED_COLOUR = 0x00C0C0;
  static constexpr uint32_t TITLE_BAR_UNFOCUSED_COLOUR = 0x70A0A0;
};

}  // namespace fkcpp::wm
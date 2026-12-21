#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <utility>  // std::move

namespace fkcpp::wm {

// Window size states — Funky's window state machine (window_manager.fky:
// DEFAULT / MINIMIZED; the maximize state follows the same shape). A
// minimized window shrinks to its title line (R3); a maximized window fills
// its pane (C.5 — pane-level, open question C.X2).
enum class window_size_state { normal, minimized, maximized };

// Window — one titled region of the Terminal Canvas, owned by its
// WindowManager (concept doc fkcpp-wm §C.4). A regular object with pointer
// identity like io::job: the WM stamps a unique id at construction, nothing
// about it is ever copied, and applications may hold Window* for the WM's
// lifetime (the list-backed-stable-pointer lesson from io_object.hpp).
//
// The window is DESIRED STATE ONLY (§C.3): geometry fields are assigned by
// the WM's layout pass, the title bar and content are painted by the WM into
// the shared Canvas, and the Window itself performs no I/O and holds no
// back-references. Widgets plug into the content band in a later step (C2+);
// v1 windows carry an empty content region.
class Window {
 public:
  // Non-copyable, non-movable: identity survives nothing being copied
  // because nothing is copied (§C.4).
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
  window_size_state size_state = window_size_state::normal;
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;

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
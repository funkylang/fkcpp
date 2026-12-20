#pragma once

#include <string>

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

  // Pure render pass (§12 ruling 2): relayout dirty windows, paint their
  // Canvas regions, and return the Terminal's escape diff. An empty string
  // means nothing changed — the app skips the write. C1 step: no windows
  // exist yet, so this passes the Terminal's diff through, keeping the
  // contract shape honest until the pane/window steps land.
  std::string update();

 private:
  term::Terminal& terminal;
};

}  // namespace fkcpp::wm
#include <fkcpp/wm/window_manager.hpp>

namespace fkcpp::wm {

std::string WindowManager::update() {
  // C1 skeleton: no windows or panes exist yet, so there is nothing to
  // relayout or paint — the diff comes straight from the Terminal's
  // two-buffer model. The window/pane steps replace this body with
  // "paint dirty regions first" (concept doc fkcpp-wm §C.6).
  return terminal.update();
}

}  // namespace fkcpp::wm
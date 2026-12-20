//
//  Tests for fkcpp::wm — the library skeleton (concept doc fkcpp-wm C0/C1).
//  WindowManager is a regular object painting into the Terminal's Canvas and
//  returning pure diff strings; these smoke tests prove the layering and
//  linkage until panes/windows land in later steps. No io, no PTY needed.
//

#include <fkcpp/wm/window_manager.hpp>

#include <fkcpp/terminal.hpp>

#include <iostream>
#include <string>

namespace {

int failures = 0;

void check(bool condition, const char *what) {
  if (condition) {
    std::cout << "ok   " << what << "\n";
  } else {
    std::cout << "FAIL " << what << "\n";
    ++failures;
  }
}

bool contains(const std::string &haystack, const std::string &needle) {
  return haystack.find(needle) != std::string::npos;
}

// ---------------------------------------------------------------------------
void test_skeleton_update_contract() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 5);
  fkcpp::wm::WindowManager windows(terminal);

  // First pass: the sentinel-forced full redraw of a fresh canvas (the
  // Terminal's contract — an app's initialize() clears the screen, and the
  // first update re-establishes every cell). It establishes the baseline.
  check(!windows.update().empty(), "first pass emits the full-canvas redraw");
  check(windows.update().empty(),
        "an unchanged canvas emits nothing after the baseline");

  // App-painted content reaches the app THROUGH the manager's update — the
  // Terminal two-buffer delegation that keeps the C1 contract shape. One
  // contiguous word: mid-line space cells equal to the baseline are
  // legitimately skipped by the diff model, so a fixture with gaps would
  // not appear as one substring.
  terminal.draw_text(0, 0, "wmtext");
  const std::string redraw = windows.update();
  check(!redraw.empty() && contains(redraw, "wmtext"),
        "canvas content flows through windows.update()");
  check(windows.update().empty(),
        "the pass after content emits nothing (diff model)");
}

}  // namespace

int main() {
  std::cout << "fkcpp::wm skeleton tests\n";
  test_skeleton_update_contract();

  if (failures == 0) {
    std::cout << "\nall wm skeleton tests passed\n";
    return 0;
  }
  std::cout << "\n" << failures << " test(s) FAILED\n";
  return 1;
}
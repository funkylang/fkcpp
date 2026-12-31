#pragma once

#include <vector>

namespace fkcpp::wm {

class Window;  // pointer storage only — this header stays independent of
               // the Window class definition (vector<Window*> needs none)

// A rectangle in canvas cell coordinates (0-based, like Window geometry).
// The shared geometry type of the wm layer: pane rectangles, overlay
// footprints and band layout all speak it. (Lives here since the flat
// pane model — 2026-12-31 — deleted the pane tree that used to define
// it.)
struct PaneRect {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;

  // Value equality — footprints and geometry comparisons (the WM's
  // overlay-footprint restoration diffs rects across passes).
  bool operator==(const PaneRect& other) const = default;
};

// The container interface for window creation (Michael's ruling,
// 2026-12-31): creating a window REQUIRES specifying its container; an
// application without an explicit pane specifies the window manager
// object itself — the WM implements this interface by delegating to its
// root pane (the desktop's single area). Both implementors live in this
// library; the interface exists so create_window() takes ONE parameter
// shape for every placement.
class window_container {
 public:
  virtual ~window_container() = default;

  // The band stack this container stacks windows in, top to bottom. The
  // WindowManager owns every Window; a container's vector holds non-
  // owning references (the same governance Window* handed to apps carry:
  // scrubbed on close, dangling by design afterwards — on_close exists
  // for that hand-off).
  virtual std::vector<Window*>& bands() = 0;
};

// One column of the desktop: windows stack vertically inside it as bands
// (the stacking layout_leaf_bands already implements), and panes stack
// horizontally across the terminal. A pane is ATOMIC horizontally — the
// flat model has no nested splits (Michael's ruling, 2026-12-31: the
// desktop holds a vector of panes; each pane a vector of windows).
//
// Width allocation: per-mille shares of the PANE space (the terminal
// region left after the chrome bands), summing to 1000 across the pane
// vector — the proven tree arithmetic, flattened. Shares survive terminal
// resizes proportionally; set_pane_width() converts a cell request into
// a share against the live pane space. Layout derives every rectangle
// from the root bounds and the shares on each pass (floor share +
// remainder, so integer cells always sum exactly to the parent).
class Pane : public window_container {
 public:
  // Only the owning desktop constructs panes (identity-free by design:
  // panes are ADDRESSED by position or reference in the flat model — no
  // handle layer; a Pane& is valid until remove_pane() erases it, and
  // removal reabsorbs the pane's windows first, so nothing dangles by
  // accident).
  Pane() = default;
  Pane(const Pane&) = delete;
  Pane& operator=(const Pane&) = delete;

  std::vector<Window*>& bands() override { return window_bands; }

  // The pane's share of the pane space along the horizontal axis, in
  // per-mille (500 = half). Derived state: the WM re-normalises the
  // vector's shares on every structural change so they sum to 1000.
  int width_share_pero_mille = 0;

  // The canvas rectangle assigned by the layout pass (0x0 before the
  // first relayout). Derived state — never owner data.
  PaneRect rectangle;

 private:
  std::vector<Window*> window_bands;
};

}  // namespace fkcpp::wm
#pragma once

#include <fkcpp/wm/band_layout.hpp>  // PaneRect (shared geometry type)
#include <vector>

namespace fkcpp::wm {

// The column allocation of the flat pane model: panes stack horizontally
// across a region, each carrying a per-mille share of the PANE space
// (the region left after the chrome bands). The first panes take the
// floor of their share and the remainder lands in the LAST pane, so
// integer cells always sum exactly to the region — the proven tree
// arithmetic, flattened (no nesting, no mixed axes: Michael's ruling,
// 2026-12-31).
//
// A single pane fills the region whole. Shares are re-normalised by the
// desktop on every structural change so they sum to 1000; set_pane_width
// converts a cell request into a share against the live pane space.
class PaneLayout {
 public:
  // Derive every pane's rectangle from the region and the shares (the
  // shares vector parallels the panes one-for-one; its length defines
  // the pane count). Out: one rectangle per pane, left to right, in the
  // input order. A zero-width region yields zero rectangles' worth of
  // cells (degenerate terminals clamp like the tree did: equal shares).
  static void allocate(const PaneRect& region,
                       const std::vector<int>& shares_pero_mille,
                       std::vector<PaneRect>& out);

  // Convert a cell-width request into the per-mille share that realises
  // it against `region` (clamped so every OTHER pane keeps at least one
  // column; a single pane takes everything). The request is what an app
  // states ("list = clamp(W/4, 15, 30)"); the share is what the layout
  // consumes.
  static int width_request_to_share(int cells, const PaneRect& region,
                                    std::size_t pane_count);
};

}  // namespace fkcpp::wm
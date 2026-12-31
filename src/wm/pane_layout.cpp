// The column allocation of the flat pane model — see pane_layout.hpp.
#include <fkcpp/wm/pane_layout.hpp>

#include <algorithm>  // std::max / std::min (the exact-sum clamps)
#include <cstddef>    // std::size_t

namespace fkcpp::wm {

void PaneLayout::allocate(const PaneRect& region,
                          const std::vector<int>& shares_pero_mille,
                          std::vector<PaneRect>& out) {
  out.clear();
  const std::size_t count = shares_pero_mille.size();
  if (count == 0 || region.width <= 0) {
    return;  // no panes / degenerate region: nothing to place
  }

  // The gutters: one cell between adjacent columns — the border belongs
  // to no pane (Michael's layering ruling, 2026-12-31). Carved only when
  // the region can still give every pane at least one column beside the
  // gutters; a narrower region tiles edge-to-edge instead (degenerate
  // terminals keep working, just without borders — the tree's carve
  // rule, flattened).
  const int gutter_total = count > 1 ? static_cast<int>(count) - 1 : 0;
  const bool carve = region.width >= static_cast<int>(count) + gutter_total;
  const int available = carve ? region.width - gutter_total : region.width;

  // The share sum drives the proportional division; a non-positive sum
  // (fresh vector, all zeros) falls back to equal shares — the tree's
  // clamp_share fallback, so panes never collapse.
  long long share_sum = 0;
  for (const int share : shares_pero_mille) {
    share_sum += std::max(0, share);
  }

  int cursor = region.x;
  int assigned = 0;
  for (std::size_t i = 0; i < count; ++i) {
    const bool last = (i + 1 == count);
    int width;
    if (share_sum <= 0) {
      // Equal division: base cells each, the LAST pane takes the
      // remainder — integer cells always sum exactly to `available`.
      const int base = available / static_cast<int>(count);
      width = last ? available - base * static_cast<int>(count - 1) : base;
    } else {
      // Floor share, LAST pane takes the rounding remainder (the proven
      // tree arithmetic: first child floor, second remainder — now flat).
      width = last ? available - assigned
                   : static_cast<int>(static_cast<long long>(available) *
                                      std::max(0, shares_pero_mille[i]) /
                                      share_sum);
    }
    // The clamp keeps the run inside the region even when a degenerate
    // share vector over-feeds an early pane; the sum stays exact.
    width = std::max(0, std::min(width, region.x + region.width - cursor));
    out.push_back(PaneRect{cursor, region.y, width, region.height});
    assigned += width;
    cursor += width + (carve && !last ? 1 : 0);
  }
}

int PaneLayout::width_request_to_share(int cells, const PaneRect& region,
                                       std::size_t pane_count) {
  if (pane_count <= 1) {
    return 1000;  // the only pane takes everything
  }
  if (region.width <= 0) {
    return 0;
  }
  // Every OTHER pane keeps at least one column beside the gutters.
  const int other_minimum = static_cast<int>(pane_count - 1) * 2;
  const int max_cells = region.width - other_minimum;
  const int clamped = std::clamp(cells, 1, std::max(1, max_cells));
  // Per-mille of the PANE space (region minus gutters) — the same space
  // allocate() divides. The conversion rounds UP so truncation cannot
  // eat the requested cell (25 of 99 -> share 252 -> floor 24); for pane
  // spaces below ~1000 columns the ceiling lands EXACTLY on the request
  // (verified exhaustively). Above that bound the per-mille granularity
  // can overshoot by a column — set_pane_width verifies the realised
  // width and corrects, so apps never see the slack.
  const long long available =
      std::max<long long>(1, static_cast<long long>(region.width) -
                                 static_cast<long long>(pane_count - 1));
  const long long numerator =
      static_cast<long long>(clamped) * 1000 + available - 1;
  const long long share = numerator / available;  // ceiling division
  return static_cast<int>(std::clamp(share, 1LL, 999LL));
}

}  // namespace fkcpp::wm
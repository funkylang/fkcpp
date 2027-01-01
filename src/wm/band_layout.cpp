#include <fkcpp/wm/band_layout.hpp>

#include <algorithm>  // std::max (the maximizer's remainder floor)
#include <cstddef>    // std::size_t

#include <fkcpp/wm/window.hpp>  // Window fields the layout assigns

namespace fkcpp::wm {

std::vector<int> distribute_heights(int count, int amount) {
  if (count <= 0) {
    return {};
  }
  if (amount <= 0) {
    // Funky documents a positive amount; a non-positive one yields all-
    // zero shares rather than invented behaviour (negative-height windows
    // would be meaningless — the caller's stack simply overflows the pane,
    // exactly as Funky's does when titles alone exceed the screen).
    return std::vector<int>(static_cast<std::size_t>(count), 0);
  }

  // Funky's bresenham_delta state, transcribed field for field:
  // base_increment = amount div count, delta = amount mod count,
  // steps = count, error starts at count >> 1. Every share subtracts
  // delta from the error; a negative error hands the window +1 and
  // replenishes by steps (Funky's next_value, bresenham.fky:105-120).
  const int base = amount / count;
  const int delta = amount % count;
  int error = count >> 1;

  std::vector<int> shares;
  shares.reserve(static_cast<std::size_t>(count));
  for (int i = 0; i < count; ++i) {
    error -= delta;
    int share = base;
    if (error < 0) {
      error += count;
      share += 1;
    }
    shares.push_back(share);
  }
  return shares;
}

void layout_leaf_bands(const PaneRect& pane_rect, std::vector<Window*>& bands) {
  // Stack order = band order, top to bottom (Funky's for_each walk).
  // Every window keeps its title row: even a minimized window's
  // first row is the title bar. A MINIMIZED band collapses to the title
  // line — ALWAYS, focused or not (settled 2026-12-31: Funky's branch-1
  // exclusion sparing a minimized FOCUSED window read as broken; the
  // button means what it says).
  //
  // The MAXIMIZED branch transcribes Funky's compute_maximized_layout
  // (window_manager.fky:1028-1063): the maximized band takes ALL content
  // rows of the leaf — every title row comes off the stack except its own
  // (height = 1 + available - window_count, Funky's arithmetic) — and
  // every other band collapses to its title line. The first maximized
  // band in stack order wins: the WM enforces one per pane through
  // enlarge(), so a later "maximized" band can only arrive by direct field
  // write; it then collapses like any non-maximized band (deterministic,
  // nothing invented). Maximizing is independent of the minimized
  // exclusion — the maximizer takes the remainder either way.
  //
  // Funky's fixed-size branch (size_of defined) is attached here: a band
  // with fixed_content_rows set takes EXACTLY those content rows (+ title),
  // comes off the distributable pool, and never joins the even split —
  // window_manager.fky's $compute_default_layout subtracts the fixed
  // content heights from available_height before distributing. Its no-
  // scrollbar forcing lives in compute_scrollbar_needs (Funky lines
  // 993-1000). The do_shrink natural-height pre-pass is still unattached:
  // it shrinks variable bands to their content's natural height when every
  // band fits its even share — a layout policy with broad ripple on the
  // existing stacks, kept as its own increment. Without it every non-
  // minimized, non-fixed window shares the remaining rows evenly. The
  // accounting skeleton — title rows first, distribution over the rest — is
  // exactly Funky's.
  int maximizing_index = -1;
  for (std::size_t i = 0; i < bands.size(); ++i) {
    if (bands[i]->size_state == window_size_state::MAXIMIZED) {
      maximizing_index = static_cast<int>(i);
      break;
    }
  }

  std::vector<int> distributing;  // indices of bands sharing the rows
  std::vector<int> share_per_band(bands.size(), 0);

  int distributing_rows = pane_rect.height;
  for (std::size_t i = 0; i < bands.size(); ++i) {
    --distributing_rows;  // every window's title row comes off the top
    Window& window = *bands[i];
    if (static_cast<int>(i) == maximizing_index) {
      continue;  // the maximizer takes the whole remainder below
    }
    const bool minimized_title_only =
        maximizing_index >= 0 ||
        window.size_state == window_size_state::MINIMIZED;
    if (minimized_title_only) {
      continue;  // title-only band: no share, no fixed request honoured
    }
    if (window.fixed_content_rows.has_value()) {
      // Funky: the fixed band's rows leave the pool before distribution.
      const int fixed_rows = std::max(0, *window.fixed_content_rows);
      share_per_band[i] = fixed_rows;
      distributing_rows -= fixed_rows;
      continue;
    }
    distributing.push_back(static_cast<int>(i));
  }

  // Even distribution of the remaining rows (Funky: bresenham_delta(n,
  // available_height) — remainders spread instead of piling on one band).
  const std::vector<int> shares = distribute_heights(
      static_cast<int>(distributing.size()), distributing_rows);
  for (std::size_t s = 0; s < distributing.size(); ++s) {
    share_per_band[static_cast<std::size_t>(distributing[s])] = shares[s];
  }
  if (maximizing_index >= 0) {
    // Every title row is already off the count: the remainder IS the
    // maximizer's content (Funky's 1 + available_height - length_of).
    // Floored at zero by the identity-floor rule — when titles alone exceed
    // the leaf, no band goes below its title line (the stack overflows
    // the pane exactly as Funky's does; negative heights are meaningless).
    share_per_band[static_cast<std::size_t>(maximizing_index)] =
        std::max(0, distributing_rows);
  }

  // Assign canvas geometry: x/width span the leaf; y walks down the stack,
  // each window taking title + content rows. A minimized title-only band
  // consumes exactly one row (Funky branch 1). content_width/content_height
  // are NOT assigned here: they are the owner's data (Window's documented
  // contract — "the extent is public data its owner sets"; Funky derives
  // them from the window's content buffer, never from the band). An earlier
  // v1 pass mirrored the band size into them on every relayout, which made
  // the move_* bounds tautologically dead (fvr + band <= band) and silently
  // destroyed any app-set document extent at the next structural change —
  // add_menu, close, resize all relayout. Extents stay the owner's alone;
  // unset means 0 = empty content = inert navigation (the documented
  // default).
  int y = pane_rect.y;
  for (std::size_t i = 0; i < bands.size(); ++i) {
    Window& window = *bands[i];
    window.x = pane_rect.x;
    window.width = pane_rect.width;
    window.y = y;
    const int content_rows = share_per_band[i];
    window.height = content_rows + 1;  // Funky: `inc &height # title bar`
    y += window.height;
  }
}

}  // namespace fkcpp::wm
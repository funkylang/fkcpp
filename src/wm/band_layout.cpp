#include <fkcpp/wm/band_layout.hpp>

#include <cstddef>  // std::size_t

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

void layout_leaf_bands(const PaneRect& leaf_rect, std::vector<Window*>& bands,
                       Window* focused_window) {
  // Stack order = band order, top to bottom (Funky's for_each walk).
  // Every window keeps its title row — R3: even a minimized window's
  // first row is the title bar. Funky's branch 1: minimized AND not the
  // focused/parent window collapses to the title line; the minimized
  // FOCUSED window keeps its content (Funky's exclusion condition, kept
  // verbatim — it guards the window being operated on; parent_id arrives
  // with dialogs in C5).
  //
  // Funky's fixed-size branch (size_of defined) and the do_shrink natural-
  // height pre-pass have no input in fkcpp yet: windows carry no content
  // buffer until widgets land (C8), so every non-minimized window is
  // variable-sized and shares the remaining rows evenly. The accounting
  // skeleton — title rows first, distribution over the rest — is exactly
  // Funky's, ready for those branches to attach.
  std::vector<int> distributing;  // indices of bands sharing the rows
  std::vector<int> share_per_band(bands.size(), 0);

  int distributing_rows = leaf_rect.height;
  for (std::size_t i = 0; i < bands.size(); ++i) {
    --distributing_rows;  // every window's title row comes off the top
    Window& window = *bands[i];
    const bool minimized_title_only =
        window.size_state == window_size_state::minimized &&
        bands[i] != focused_window;
    if (!minimized_title_only) {
      distributing.push_back(static_cast<int>(i));
    }
  }

  // Even distribution of the remaining rows (Funky: bresenham_delta(n,
  // available_height) — remainders spread instead of piling on one band).
  const std::vector<int> shares = distribute_heights(
      static_cast<int>(distributing.size()), distributing_rows);
  for (std::size_t s = 0; s < distributing.size(); ++s) {
    share_per_band[static_cast<std::size_t>(distributing[s])] = shares[s];
  }

  // Assign canvas geometry: x/width span the leaf; y walks down the stack,
  // each window taking title + content rows. A minimized title-only band
  // consumes exactly one row (Funky branch 1). content_width/content_height
  // mirror Funky's content_width_of/content_height_of assignment so the
  // scroll state (C2) reads the true band size immediately.
  int y = leaf_rect.y;
  for (std::size_t i = 0; i < bands.size(); ++i) {
    Window& window = *bands[i];
    window.x = leaf_rect.x;
    window.width = leaf_rect.width;
    window.y = y;
    const int content_rows = share_per_band[i];
    window.height = content_rows + 1;  // Funky: `inc &height # title bar`
    window.content_width = leaf_rect.width;
    window.content_height = content_rows;
    y += window.height;
  }
}

}  // namespace fkcpp::wm
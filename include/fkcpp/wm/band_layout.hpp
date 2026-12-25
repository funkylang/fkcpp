#pragma once

#include <vector>

#include <fkcpp/wm/pane_tree.hpp>  // PaneRect — the leaf geometry

namespace fkcpp::wm {

class Window;  // bands are non-owning Window* (the WM owns windows)

// Distribute `amount` cells across `count` windows as evenly as integers
// allow — Funky's bresenham_delta iterator (basic/types/iterators/
// bresenham.fky:83), transcribed with its exact accumulator semantics:
// base = amount div count, delta = amount mod count, error starts at
// count >> 1; every step subtracts delta from the error, and whenever the
// error goes negative it gains count back and that window's share gets +1.
// The remainders therefore spread through the stack instead of piling on
// one window (verified against Funky's own test outputs: (3,10) -> 3,4,3;
// (4,10) -> 2,3,2,3; (3,11) -> 4,3,4; (4,11) -> 3,2,3,3).
//
// Degenerate inputs: count <= 0 yields nothing; amount <= 0 yields all
// zeros of the requested length (Funky documents a positive amount — the
// guard keeps callers safe without inventing behaviour).
std::vector<int> distribute_heights(int count, int amount);

// Lay out one leaf pane's window bands inside its rectangle — Funky's
// $layout_variable_sized_windows accounting (window_manager.fky:968-1030)
// transcribed to the tree. Bands stack top-to-bottom in order; EVERY
// window keeps its title row (minimized included); a minimized
// NON-focused band collapses to its title line so the freed rows go to
// its siblings (Funky's branch-1 exclusion: the focused/parent window is
// spared — v1 passes the plain focused pointer; parent_id arrives with
// the dialog work). A MAXIMIZED band takes all content rows of the leaf
// while every other band collapses to its title line (Funky's
// compute_maximized_layout, window_manager.fky:1028-1063 — first
// maximized band in stack order wins; the WM enforces one per pane).
// Geometry is assigned in CANVAS cells ONLY: x/width span the leaf, y
// walks down the stack (title + content rows). The window's content
// extent fields are NOT assigned here — they are the owner's data (the
// extent contract; band_layout.cpp carries the full note).
//
// Funky's fixed-size branch and the do_shrink natural-height pre-pass
// have no input in fkcpp until widgets bring content buffers: every
// non-minimized band is variable-sized and shares the remaining rows
// evenly. The skeleton is exactly Funky's, ready for those branches.
void layout_leaf_bands(const PaneRect& leaf_rect, std::vector<Window*>& bands,
                       Window* focused_window);

}  // namespace fkcpp::wm
#pragma once

#include <fkcpp/canvas.hpp>  // term::Canvas — the drawing surface

namespace fkcpp::wm {

// The shared slider primitives (settled 2026-12-25: sliders are part of
// widgets — they share the drawing code). Funky carries them as terminal
// methods ($std_types::terminal/draw_vertical_slider / draw_horizontal_
// slider, window_manager.fky:1133-1232); fkcpp's shared home is
// deliberately the widget layer — the WM's scrollbar chrome consumes them
// today (paint_window_scrollbars), and the upcoming widgets (a free-
// standing slider control, list/text widget scrollbars) consume the same
// code. The departure from Funky's terminal placement is a settled
// fidelity call.
//
// The value space is Funky's: sub-cell eighths (8 per cell), total = the
// content extent, current = the visible span, pos = the 1-based scroll
// offset. Rounding semantics verified against the runtime: `.div.` on
// non-negative integers truncates (C++ `/` agrees); `round(...).to_
// integer` is C round() (away from zero) followed by floor — plain
// round-to-nearest for the non-negative operands here.

// The knob's span in sub-cell units [top, bottom): Funky's top/bottom
// computation including both edge clamps (t==0 but pos!=1 → 1; t==m but
// pos-1 != n → m-1 — the knob never rests exactly at an edge while the
// offset says it is not there). Degenerate inputs (total <= 0, or extent
// short of the viewport where Funky's arithmetic goes negative) report
// false and callers skip the slider rather than crash; total == current
// is Funky's explicit everything-visible branch — the whole track.
[[nodiscard]] bool slider_knob_span(int total, int current, int pos,
                                    int track_cells, int& top_out,
                                    int& bottom_out);

// Paint a slider into `surface` at (x, y) with the given cell size. The
// track clears in VERY_LIGHT_GREY; the knob paints in BUTTON_COLOUR
// (0xb0b0b0) with partial-block glyph edges — Funky's colouring, kept
// file-local to the implementation (widget code shares the DRAWING, not
// the constants).
void draw_vertical_slider(term::Canvas& surface, int x, int y, int width,
                          int height, int total, int current, int pos);
void draw_horizontal_slider(term::Canvas& surface, int x, int y, int width,
                            int height, int total, int current, int pos);

}  // namespace fkcpp::wm

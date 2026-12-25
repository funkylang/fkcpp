// The shared slider primitives (fkcpp/wm/slider.hpp) — Funky's terminal
// methods draw_vertical_slider / draw_horizontal_slider (window_manager.
// fky:1133-1232) transcribed; the widget-layer home is settled
// 2026-12-25 ("sliders are part of widgets — they share the drawing
// code"), a deliberate departure from Funky's terminal placement.

#include <fkcpp/wm/slider.hpp>

#include <algorithm>  // std::max (the knob floor, the edge clamps)
#include <cmath>      // std::round (Funky's round — away from zero)
#include <cstddef>    // std::size_t
#include <string>     // std::u32string (the repeated-glyph rows)
#include <string_view>

namespace fkcpp::wm {

namespace {

// Slider chrome constants — Funky keeps them file-level too
// ($BUTTON_COLOUR and the partial-block lists, window_manager.fky:228,
// 1130-1131). The knob is BUTTON_COLOUR '@0xb0b0b0;'; the track is
// term::VERY_LIGHT_GREY (the status band's palette entry — the promotion
// its own comment anticipated). The glyph tables are indexed by the knob
// edge's sub-cell remainder (1..7; 0 = cell-aligned, no partial row) —
// Funky's lists are 1-BASED (ground-truth fkyrun probe: blocks(0) ->
// INVALID INDEX, blocks(1) -> first element), so C++ access is
// table[remainder - 1]. Horizontal: left-anchored eighths; vertical:
// bottom-anchored eighths (the top edge's knob portion reads as the
// matching bottom-anchored glyph — Funky's pairing, transcribed). One
// code point each; fkcpp's Canvas places one cell per code point.
constexpr uint32_t SLIDER_KNOB_COLOUR = 0xB0B0B0;
constexpr std::u32string_view HORIZONTAL_PARTIAL_BLOCKS = U"▏▎▍▌▋▊▉";
constexpr std::u32string_view VERTICAL_PARTIAL_BLOCKS = U"▇▆▅▄▃▂▁";

// One repeated-glyph row across the slider's width (Funky's dup(... to_string
// width) idiom): the same code point `width` times, drawn at the current
// colours.
void draw_glyph_row(term::Canvas& surface, int column, int row, char32_t glyph,
                    int width) {
  surface.draw_text(column, row,
                    std::u32string(static_cast<std::size_t>(width), glyph));
}

}  // namespace

bool slider_knob_span(int total, int current, int pos, int track_cells,
                      int& top_out, int& bottom_out) {
  if (total <= 0 || total < current) {
    // No defined knob: Funky's arithmetic goes negative or divides by
    // zero here — fkcpp reports the degenerate state and callers skip.
    return false;
  }
  const int bar_size = 8 * track_cells;
  const int slider_size =
      std::max(8, (8 * track_cells * current) / total);  // Funky's .div.
  if (total == current) {
    // Funky's explicit everything-visible branch (window_manager.fky:
    // 1146-1149): the knob spans from the top, slider_size cells' worth
    // of subunits — the whole track at this ratio.
    top_out = 0;
    bottom_out = slider_size;
    return true;
  }
  const int n = total - current;  // the scrollable range
  const int m = bar_size - slider_size;
  int t = static_cast<int>(
      std::round(static_cast<double>((pos - 1) * m) / n));  // Funky: round
  if (t == 0 && pos != 1) {
    t = 1;
  }
  if (t == m && pos - 1 != n) {
    t = m - 1;
  }
  top_out = t;
  bottom_out = t + slider_size;
  return true;
}

void draw_vertical_slider(term::Canvas& surface, int x, int y, int width,
                          int height, int total, int current, int pos) {
  int top = 0;
  int bottom = 0;
  if (!slider_knob_span(total, current, pos, height, top, bottom)) {
    return;  // degenerate extent — Funky errors here, fkcpp draws nothing
  }

  // The track: empty cells in VERY_LIGHT_GREY (Funky's clear under the
  // track colour).
  surface.set_fg_color(SLIDER_KNOB_COLOUR);
  surface.set_bg_color(term::VERY_LIGHT_GREY);
  surface.clear_text_attributes();
  surface.clear_region(x, y, width, height);

  // The knob's top partial row (skipped when cell-aligned — Funky's
  // top.mod.8 branch): the glyph in KNOB colour on the track, its
  // bottom-anchored eighths matching the knob portion below the edge.
  if (top % 8 != 0) {
    surface.set_fg_color(SLIDER_KNOB_COLOUR);
    draw_glyph_row(
        surface, x, y + top / 8,
        VERTICAL_PARTIAL_BLOCKS[static_cast<std::size_t>(top % 8) - 1], width);
  }

  // The knob body: empty cells in KNOB colour between the first and last
  // fully-covered rows (Funky's $draw_middle ceil/floor walk).
  surface.set_fg_color(SLIDER_KNOB_COLOUR);
  surface.set_bg_color(SLIDER_KNOB_COLOUR);
  const int body_top_row = (top + 7) / 8;  // Funky: top+7 .div. 8
  const int body_bottom_row = bottom / 8;
  surface.clear_region(x, y + body_top_row, width,
                       body_bottom_row - body_top_row);

  // The knob's bottom partial row (skipped when cell-aligned): the glyph
  // in TRACK colour on the knob — the track showing below the edge.
  if (bottom % 8 != 0) {
    surface.set_bg_color(SLIDER_KNOB_COLOUR);
    surface.set_fg_color(term::VERY_LIGHT_GREY);
    draw_glyph_row(
        surface, x, y + body_bottom_row,
        VERTICAL_PARTIAL_BLOCKS[static_cast<std::size_t>(bottom % 8) - 1],
        width);
  }
}

void draw_horizontal_slider(term::Canvas& surface, int x, int y, int width,
                            int height, int total, int current, int pos) {
  int left = 0;
  int right = 0;
  if (!slider_knob_span(total, current, pos, width, left, right)) {
    return;
  }

  // The track (Funky: clear under VERY_LIGHT_GREY).
  surface.set_fg_color(SLIDER_KNOB_COLOUR);
  surface.set_bg_color(term::VERY_LIGHT_GREY);
  surface.clear_text_attributes();
  surface.clear_region(x, y, width, height);

  // The knob's left partial COLUMN (skipped when cell-aligned): Funky
  // draws it glyph-by-glyph down the rows (its from_to walk — a vertical
  // slider's single row has one; a free-standing slider's height wants
  // all). The glyph is the LEFT-anchored eighth in TRACK colour on the
  // knob: the track showing left of the edge.
  if (left % 8 != 0) {
    surface.set_bg_color(SLIDER_KNOB_COLOUR);
    surface.set_fg_color(term::VERY_LIGHT_GREY);
    for (int row = y; row < y + height; ++row) {
      draw_glyph_row(
          surface, x + left / 8, row,
          HORIZONTAL_PARTIAL_BLOCKS[static_cast<std::size_t>(left % 8) - 1], 1);
    }
  }

  // The knob body: empty cells in KNOB colour between the columns.
  surface.set_fg_color(SLIDER_KNOB_COLOUR);
  surface.set_bg_color(SLIDER_KNOB_COLOUR);
  const int body_left_column = (left + 7) / 8;
  const int body_right_column = right / 8;
  surface.clear_region(x + body_left_column, y,
                       body_right_column - body_left_column, height);

  // The knob's right partial COLUMN: the glyph in KNOB colour on the
  // track — the knob showing up to the edge.
  if (right % 8 != 0) {
    surface.set_bg_color(term::VERY_LIGHT_GREY);
    surface.set_fg_color(SLIDER_KNOB_COLOUR);
    for (int row = y; row < y + height; ++row) {
      draw_glyph_row(
          surface, x + body_right_column, row,
          HORIZONTAL_PARTIAL_BLOCKS[static_cast<std::size_t>(right % 8) - 1],
          1);
    }
  }
}

}  // namespace fkcpp::wm

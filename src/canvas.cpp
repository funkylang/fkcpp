//
//  fkcpp::term::Canvas — implementation.
//
//  Simple single-buffer drawing surface. Terminal owns the two-buffer logic.
//

#include <fkcpp/canvas.hpp>
#include <fkcpp/unicode.hpp>  // decode for the UTF-8 draw_text overload
#include <algorithm>

namespace fkcpp::term {

Canvas::Canvas(int canvas_width, int canvas_height) noexcept
    : width(canvas_width), height(canvas_height) {
  assert(width > 0 && height > 0 && "Canvas dimensions must be positive");
  init_buffer();
}

void Canvas::set_cell(int column, int row, const Cell& cell) {
  if (!in_bounds(column, row)) [[unlikely]]
    return;

  cells[index(column, row)] = cell;
}

const Cell& Canvas::get_cell(int column, int row) const noexcept {
  static constexpr Cell empty{};
  if (!in_bounds(column, row)) [[likely]]
    return empty;

  return cells[index(column, row)];
}

void Canvas::clear_cell(int column, int row) {
  if (!in_bounds(column, row)) [[unlikely]]
    return;

  cells[index(column, row)] = Cell{U' ', fg_color, bg_color};
}

void Canvas::clear_region(int column, int row, int region_width,
                          int region_height) {
  // clear_cell is bounds-checked per cell — off-screen parts skip themselves.
  for (int current_row = row; current_row < row + region_height;
       ++current_row) {
    for (int current_column = column; current_column < column + region_width;
         ++current_column) {
      clear_cell(current_column, current_row);
    }
  }
}

void Canvas::draw_text(int column, int row, const std::u32string& text) {
  // Clip to canvas bounds using std::clamp for clarity
  const auto start_column = std::clamp(column, 0, width);
  const auto end_column =
      std::clamp(column + static_cast<int>(text.length()), 0, width);

  // Use iterator range for text clipping
  const auto text_begin = text.begin() + (start_column - column);
  const auto text_end = text.begin() + (end_column - column);

  int current_column = start_column;
  for (auto it = text_begin; it != text_end; ++it, ++current_column) {
    set_cell(current_column, row, Cell{*it, fg_color, bg_color});
  }
}

void Canvas::draw_text(int column, int row, std::string_view utf8) {
  // Decode, then delegate — clipping happens in the code-point overload.
  // (The whole string decodes even when part of it falls off-canvas:
  // out-of-bounds drawing is an app bug, not a hot path.)
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(utf8.data());
  draw_text(column, row, fkcpp::unicode::decode(bytes, utf8.size()));
}

void Canvas::clear() { clear_region(0, 0, width, height); }

}  // namespace fkcpp::term

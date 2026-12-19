//
//  fkcpp::term::Canvas — implementation.
//
//  Simple single-buffer drawing surface. Terminal owns the two-buffer logic.
//

#include <fkcpp/canvas.hpp>
#include <fkcpp/unicode.hpp>  // decode for the UTF-8 draw_text overload
#include <algorithm>

namespace fkcpp::term {

Canvas::Canvas(int width, int height) noexcept
  : width_(width), height_(height) {
  assert(width > 0 && height > 0 && "Canvas dimensions must be positive");
  init_buffer();
}

void Canvas::set_cell(int x, int y, const Cell& cell) {
  if (!in_bounds(x, y)) [[unlikely]] return;

  cells_[index(x, y)] = cell;
}

const Cell& Canvas::get_cell(int x, int y) const noexcept {
  static constexpr Cell empty{};
  if (!in_bounds(x, y)) [[likely]] return empty;

  return cells_[index(x, y)];
}

void Canvas::clear_cell(int x, int y) {
  if (!in_bounds(x, y)) [[unlikely]] return;
  
  cells_[index(x, y)] = Cell{U' ', fg_color_, bg_color_};
}

void Canvas::clear_region(int x, int y, int width, int height) {
  // set_cell is bounds-checked per cell — off-screen parts skip themselves.
  for (int row = y; row < y + height; ++row) {
    for (int col = x; col < x + width; ++col) {
      clear_cell(col, row);
    }
  }
}

void Canvas::draw_text(int x, int y, const std::u32string& text) {
  // Clip to canvas bounds using std::clamp for clarity
  const auto start_x = std::clamp(x, 0, width_);
  const auto end_x = std::clamp(x + static_cast<int>(text.length()), 0, width_);

  // Use iterator range for text clipping
  const auto text_begin = text.begin() + (start_x - x);
  const auto text_end = text.begin() + (end_x - x);

  int cx = start_x;
  for (auto it = text_begin; it != text_end; ++it, ++cx) {
    set_cell(cx, y, Cell{*it, fg_color_, bg_color_});
  }
}

void Canvas::draw_text(int x, int y, std::string_view utf8) {
  // Decode, then delegate — clipping happens in the code-point overload.
  // (The whole string decodes even when part of it falls off-canvas:
  // out-of-bounds drawing is an app bug, not a hot path.)
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(utf8.data());
  draw_text(x, y, fkcpp::unicode::decode(bytes, utf8.size()));
}

void Canvas::clear() { clear_region(0, 0, width_, height_); }

}  // namespace fkcpp::term

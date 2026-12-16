//
//  fkcpp::term::Canvas — implementation.
//
//  Double-buffered terminal rendering with minimal escape sequence generation.
//

#include <fkcpp/canvas.hpp>
#include <sstream>
#include <algorithm>

namespace fkcpp::term {

Canvas::Canvas(int width, int height) noexcept
    : width_(width), height_(height) {
  assert(width > 0 && height > 0 && "Canvas dimensions must be positive");
  init_buffers();
}

void Canvas::set_cell(int x, int y, const Cell& cell) {
  if (!in_bounds(x, y)) [[unlikely]] return;
  
  new_buffer_[index(x, y)] = cell;
}

const Cell& Canvas::get_cell(int x, int y) const noexcept {
  static constexpr Cell empty{};
  if (!in_bounds(x, y)) [[likely]] return empty;
  
  return new_buffer_[index(x, y)];
}

void Canvas::clear_cell(int x, int y) {
  if (!in_bounds(x, y)) [[unlikely]] return;
  
  new_buffer_[index(x, y)] = Cell{U' ', fg_color_, bg_color_};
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

void Canvas::clear() {
  // Fill entire buffer with empty cells using STL algorithm
  const Cell empty_cell{U' ', fg_color_, bg_color_};
  std::fill(new_buffer_.begin(), new_buffer_.end(), empty_cell);
}

std::string Canvas::update() {
  std::ostringstream output;
  
  // Compare each cell and generate escape sequences for changes
  for (int y = 0; y < height_; ++y) {
    int last_changed_x = -1;
    
    const auto row_begin = new_buffer_.begin() + index(0, y);
    const auto current_row_begin = current_buffer_.begin() + index(0, y);
    const auto row_end = row_begin + width_;
    
    // Use iterator pair for row comparison
    auto it_new = row_begin;
    auto it_cur = current_row_begin;
    int x = 0;
    
    for (; it_new != row_end; ++it_new, ++it_cur, ++x) {
      const auto& [new_char, new_fg, new_bg] = *it_new;
      const auto& [cur_char, cur_fg, cur_bg] = *it_cur;
      
      if (new_char != cur_char || new_fg != cur_fg || new_bg != cur_bg) {
        // Move cursor to this position if needed
        if (last_changed_x == -1 || x > last_changed_x + 1) {
          output << "\x1b[" << (y + 1) << ";" << (x + 1) << "H";
        }
        
        // Set colors using RAII-style helper
        auto emit_color = [](std::ostringstream& os, int prefix, uint32_t color) noexcept {
          os << "\x1b[" << prefix << ";2;"
             << ((color >> 16) & 0xFF) << ";"
             << ((color >> 8) & 0xFF) << ";"
             << (color & 0xFF) << "m";
        };
        
        emit_color(output, 38, new_fg);
        emit_color(output, 48, new_bg);
        
        // Output the character (UTF-8 encoded)
        if (new_char < 0x80) {
          output << static_cast<char>(new_char);
        } else {
          output << "?";  // TODO: proper UTF-8 encoding
        }
        
        last_changed_x = x;
      }
    }
  }
  
  // NOTE: do NOT emit \x1b[0m (SGR reset) here. Every emitted cell carries
  // its own fg+bg, so a reset is unnecessary — and it would flip unchanged
  // cells to the terminal's default colors, causing whole-screen inversion
  // on alternating frames (only changed cells get re-emitted each frame).

  // Swap buffers instead of copying (more efficient)
  std::swap(current_buffer_, new_buffer_);
  
  return output.str();
}

}  // namespace fkcpp::term
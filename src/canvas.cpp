//
//  fkcpp::term::Canvas — implementation.
//
//  Double-buffered terminal rendering with minimal escape sequence generation.
//

#include <fkcpp/canvas.hpp>
#include <sstream>

namespace fkcpp::term {

Canvas::Canvas(int width, int height)
    : width_(width), height_(height) {
  init_buffers();
}

void Canvas::init_buffers() {
  new_buffer_.assign(height_, std::vector<Cell>(width_));
  current_buffer_.assign(height_, std::vector<Cell>(width_));
}

bool Canvas::in_bounds(int x, int y) const {
  return x >= 0 && x < width_ && y >= 0 && y < height_;
}

void Canvas::set_cell(int x, int y, const Cell& cell) {
  if (in_bounds(x, y)) {
    new_buffer_[y][x] = cell;
  }
}

const Cell& Canvas::get_cell(int x, int y) const {
  static const Cell empty;
  if (in_bounds(x, y)) {
    return new_buffer_[y][x];
  }
  return empty;
}

void Canvas::clear_cell(int x, int y) {
  if (in_bounds(x, y)) {
    new_buffer_[y][x] = Cell(U' ', fg_color_, bg_color_);
  }
}

void Canvas::draw_text(int x, int y, const std::u32string& text) {
  for (size_t i = 0; i < text.length(); ++i) {
    int cx = x + static_cast<int>(i);
    if (cx >= width_) break;  // clip at right edge
    
    Cell cell(text[i], fg_color_, bg_color_);
    set_cell(cx, y, cell);
  }
}

void Canvas::clear() {
  for (int y = 0; y < height_; ++y) {
    for (int x = 0; x < width_; ++x) {
      new_buffer_[y][x] = Cell(U' ', fg_color_, bg_color_);
    }
  }
}

std::string Canvas::update() {
  std::ostringstream output;
  
  // Compare each cell and generate escape sequences for changes
  for (int y = 0; y < height_; ++y) {
    int last_changed_x = -1;
    
    for (int x = 0; x < width_; ++x) {
      const Cell& new_cell = new_buffer_[y][x];
      const Cell& current_cell = current_buffer_[y][x];
      
      if (new_cell != current_cell) {
        // Move cursor to this position if needed
        if (last_changed_x == -1 || x > last_changed_x + 1) {
          // Use absolute positioning for simplicity
          output << "\x1b[" << (y + 1) << ";" << (x + 1) << "H";
        }
        
        // Set colors if changed
        output << "\x1b[38;2;" 
               << ((new_cell.fg_color >> 16) & 0xFF) << ";"
               << ((new_cell.fg_color >> 8) & 0xFF) << ";"
               << (new_cell.fg_color & 0xFF) << "m";
        output << "\x1b[48;2;" 
               << ((new_cell.bg_color >> 16) & 0xFF) << ";"
               << ((new_cell.bg_color >> 8) & 0xFF) << ";"
               << (new_cell.bg_color & 0xFF) << "m";
        
        // Output the character (UTF-8 encoded)
        if (new_cell.character < 0x80) {
          output << static_cast<char>(new_cell.character);
        } else {
          // Simple UTF-8 encoding (placeholder - should use proper Unicode library)
          output << "?";  // TODO: proper UTF-8 encoding
        }
        
        last_changed_x = x;
      }
    }
  }
  
  // Reset colors
  output << "\x1b[0m";
  
  // Update current buffer to match new buffer
  current_buffer_ = new_buffer_;
  
  return output.str();
}

}  // namespace fkcpp::term
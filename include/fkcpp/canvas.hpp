#pragma once

//
//  fkcpp::term::Canvas — base class for terminal rendering.
//
//  Canvas represents a rectangular grid of cells, each containing a character
//  with foreground and background colors. It provides double buffering: you
//  draw to the canvas, then call update() to generate minimal escape sequences
//  for changes since the last update.
//
//  This is a passive data structure — it does NOT perform I/O. The application
//  is responsible for writing the generated escape sequences via io::IoObject.
//

#include <cstdint>
#include <string>
#include <vector>
#include <cassert>

namespace fkcpp::term {

// A single cell in the canvas: character + colors
struct Cell {
  char32_t character = U' ';
  uint32_t fg_color = 0x000000;  // RGB
  uint32_t bg_color = 0xFFFFFF;  // RGB
  
  Cell() = default;
  Cell(char32_t c, uint32_t fg, uint32_t bg)
      : character(c), fg_color(fg), bg_color(bg) {}
  
  bool operator==(const Cell& other) const noexcept {
    return character == other.character &&
           fg_color == other.fg_color &&
           bg_color == other.bg_color;
  }
};

class Canvas {
 public:
  Canvas(int width, int height) noexcept;
  virtual ~Canvas() = default;

  // Non-copyable (owns buffer data)
  Canvas(const Canvas&) = delete;
  Canvas& operator=(const Canvas&) = delete;

  // Geometry
  [[nodiscard]] int width() const noexcept { return width_; }
  [[nodiscard]] int height() const noexcept { return height_; }

  // Cell access (0-based coordinates) — bounds-checked
  void set_cell(int x, int y, const Cell& cell);
  [[nodiscard]] const Cell& get_cell(int x, int y) const noexcept;
  void clear_cell(int x, int y);

  // Drawing operations (modify the "new" buffer)
  void draw_text(int x, int y, const std::u32string& text);
  void clear();
  
  // Set current drawing colors
  void set_fg_color(uint32_t rgb) noexcept { fg_color_ = rgb; }
  void set_bg_color(uint32_t rgb) noexcept { bg_color_ = rgb; }
  [[nodiscard]] uint32_t fg_color() const noexcept { return fg_color_; }
  [[nodiscard]] uint32_t bg_color() const noexcept { return bg_color_; }

  // Cursor position (0-based)
  void set_cursor(int x, int y) noexcept { cursor_x_ = x; cursor_y_ = y; }
  [[nodiscard]] int cursor_x() const noexcept { return cursor_x_; }
  [[nodiscard]] int cursor_y() const noexcept { return cursor_y_; }

  // Generate escape sequences for changes since last update.
  // Returns the output string to be written to the terminal.
  // After calling this, the current buffer matches the new buffer.
  std::string update();

 protected:
  int width_;
  int height_;

  // Double buffering: two grids of cells (1D for cache efficiency)
    std::vector<Cell> new_buffer_;   // what we're drawing to
    std::vector<Cell> current_buffer_;  // what's currently displayed

    // Current drawing state
    uint32_t fg_color_ = 0x000000;
    uint32_t bg_color_ = 0xFFFFFF;
    int cursor_x_ = 0;
    int cursor_y_ = 0;

    // Internal helpers — bounds-checked indexing (constexpr for compile-time evaluation)
    [[nodiscard]] constexpr bool in_bounds(int x, int y) const noexcept {
      return x >= 0 && x < width_ && y >= 0 && y < height_;
    }

    [[nodiscard]] constexpr std::size_t index(int x, int y) const noexcept {
      return static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) + 
             static_cast<std::size_t>(x);
    }

  private:
    void init_buffers() noexcept {
      const auto size = static_cast<std::size_t>(width_) * height_;
      new_buffer_.resize(size);
      // Sentinel-initialize current_buffer_ with an impossible character so
      // the first update() emits EVERY cell (full redraw). Without this,
      // cells matching the default state are never sent, and the terminal
      // keeps stale colors/content from previous programs.
      const Cell invalid{static_cast<char32_t>(0xFFFFFFFFu), 0, 0};
      current_buffer_.assign(size, invalid);
    }
  };

}  // namespace fkcpp::term
#pragma once

//
//  fkcpp::term::Canvas — simple single-buffer drawing surface.
//
//  Canvas represents a rectangular grid of cells, each containing a character
//  with foreground and background colors. It is a passive data structure that
//  holds the DESIRED state of what should be displayed.
//
//  Terminal owns the two-buffer logic: it compares this canvas against its
//  current_buffer and generates minimal escape sequences for changes.
//

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <cassert>

namespace fkcpp::term {

// Default drawing colours of a clean canvas. The clean-slate contract
// (Michael's ruling 2026-12-19: "the initialize call should imply clear"):
// Terminal::initialize leaves cells AND settings in this default state, so
// applications never need an explicit clear() after initialize.
inline constexpr uint32_t DEFAULT_FG_COLOR = 0x000000;
inline constexpr uint32_t DEFAULT_BG_COLOR = 0xFFFFFF;

// A single cell in the canvas: character + colors.
//
// EMPTY convention (ported from Funky's terminal.fky): a cell holding
// U' ' is "empty". Empty cells are not emitted as characters; trailing
// empties of a row are cleared with CSI K (clear-to-end-of-line) instead,
// so the screen never accumulates trailing spaces (design doc Rule 2 —
// terminals copy trailing spaces into mouse selections).
struct Cell {
  char32_t character = U' ';
  uint32_t fg_color = DEFAULT_FG_COLOR;  // RGB
  uint32_t bg_color = DEFAULT_BG_COLOR;  // RGB

  Cell() = default;
  Cell(char32_t c, uint32_t fg, uint32_t bg)
    : character(c), fg_color(fg), bg_color(bg) {}

  [[nodiscard]] bool is_empty() const noexcept { return character == U' '; }

  bool operator==(const Cell& other) const noexcept {
    return character == other.character &&
           fg_color == other.fg_color &&
           bg_color == other.bg_color;
  }
};

class Canvas {
  public:
    // Default-constructed canvas is EMPTY (0x0, no cells) until resized —
    // the Terminal's uninitialized state lives here (design doc §12:
    // "At this point the terminal has no size or buffers").
    Canvas() noexcept : width_(0), height_(0) {}

    Canvas(int width, int height) noexcept;
    virtual ~Canvas() = default;

    // Non-copyable (owns buffer data)
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    // Reallocate to new dimensions, clearing contents. Used by Terminal's
    // initialize(); the resize-on-SIGWINCH flow builds on this later.
    void resize(int width, int height) noexcept {
      width_ = width;
      height_ = height;
      init_buffer();
    }

    // Geometry
    [[nodiscard]] int width() const noexcept { return width_; }
    [[nodiscard]] int height() const noexcept { return height_; }

    // Cell access (0-based coordinates) — bounds-checked
    void set_cell(int x, int y, const Cell& cell);
    [[nodiscard]] const Cell& get_cell(int x, int y) const noexcept;
    void clear_cell(int x, int y);

    // Clear a rectangular region to empty cells (current drawing colours) —
    // Funky's terminal clears arbitrary rectangles the same way (clear_rows
    // cx cy cw ch, terminal.fky:520). Out-of-bounds parts are skipped per
    // cell, so partial/off-screen regions are safe.
    void clear_region(int x, int y, int width, int height);

    // Drawing operations
    void draw_text(int x, int y, const std::u32string& text);

    // UTF-8 overload — the app's natural text type: decodes bytes to code
    // points and delegates, so callers never convert by hand. (std::string,
    // string literals and string_view all bind here; U"" literals keep
    // binding the u32string overload — no ambiguity between the two.)
    void draw_text(int x, int y, std::string_view utf8);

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

  protected:
    int width_;
    int height_;

    // Single buffer: what we want the screen to be
    std::vector<Cell> cells_;

    // Current drawing state
    uint32_t fg_color_ = DEFAULT_FG_COLOR;
    uint32_t bg_color_ = DEFAULT_BG_COLOR;
    int cursor_x_ = 0;
    int cursor_y_ = 0;

    // Reset the drawing settings (colours, desired cursor position) to the
    // construction-time defaults. The cell buffer's clean state is covered by
    // resize()/init_buffer(); this completes the clean-slate contract for
    // re-initialization (Terminal::initialize implies clear — ruling
    // 2026-12-19). Cursor VISIBILITY lives in Terminal, not here.
    void reset_settings() noexcept {
      fg_color_ = DEFAULT_FG_COLOR;
      bg_color_ = DEFAULT_BG_COLOR;
      cursor_x_ = 0;
      cursor_y_ = 0;
    }

    // Internal helpers — bounds-checked indexing
    [[nodiscard]] constexpr bool in_bounds(int x, int y) const noexcept {
      return x >= 0 && x < width_ && y >= 0 && y < height_;
    }

    [[nodiscard]] constexpr std::size_t index(int x, int y) const noexcept {
      return static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
             static_cast<std::size_t>(x);
    }

  private:
    void init_buffer() noexcept {
      const auto size = static_cast<std::size_t>(width_) * height_;
      cells_.assign(size, Cell{});
    }
};

}  // namespace fkcpp::term
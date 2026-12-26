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

#include <fkcpp/color.hpp>  // text_attribute for cell + drawing state

namespace fkcpp::term {

// Default drawing colours of a clean canvas. The clean-slate contract
// (settled 2026-12-19: "the initialize call should imply clear"):
// Terminal::initialize leaves cells AND settings in this default state, so
// applications never need an explicit clear() after initialize.
inline constexpr uint32_t DEFAULT_FG_COLOR = 0x000000;
inline constexpr uint32_t DEFAULT_BG_COLOR = 0xFFFFFF;

// A single cell in the canvas: character + colors + text attributes.
//
// EMPTY convention (ported from Funky's terminal.fky): a cell holding
// U' ' is "empty". Empty cells are not emitted as characters; trailing
// empties of a row are cleared with CSI K (clear-to-end-of-line) instead,
// so the screen never accumulates trailing spaces (terminals copy
// trailing spaces into mouse selections).
struct Cell {
  char32_t character = U' ';
  uint32_t fg_color = DEFAULT_FG_COLOR;  // RGB
  uint32_t bg_color = DEFAULT_BG_COLOR;  // RGB
  uint16_t text_attributes = 0;          // bitmask of term::text_attribute

  Cell() = default;
  Cell(char32_t cell_character, uint32_t foreground, uint32_t background)
      : character(cell_character), fg_color(foreground), bg_color(background) {}
  Cell(char32_t cell_character, uint32_t foreground, uint32_t background,
       text_attribute cell_text_attributes)
      : character(cell_character),
        fg_color(foreground),
        bg_color(background),
        text_attributes(static_cast<uint16_t>(cell_text_attributes)) {}

  [[nodiscard]] bool is_empty() const noexcept { return character == U' '; }

  bool operator==(const Cell& other) const noexcept {
    return character == other.character && fg_color == other.fg_color &&
           bg_color == other.bg_color &&
           text_attributes == other.text_attributes;
  }
};

class Canvas {
 public:
  // Default-constructed canvas is EMPTY (0x0, no cells) until resized —
  // the Terminal's uninitialized state lives here:
  // "At this point the terminal has no size or buffers").
  Canvas() noexcept : width(0), height(0) {}

  Canvas(int canvas_width, int canvas_height) noexcept;
  virtual ~Canvas() = default;

  // Non-copyable (owns buffer data)
  Canvas(const Canvas&) = delete;
  Canvas& operator=(const Canvas&) = delete;

  // Reallocate to new dimensions, clearing contents. Used by Terminal's
  // initialize(); the resize-on-SIGWINCH flow builds on this later.
  void resize(int new_width, int new_height) noexcept {
    width = new_width;
    height = new_height;
    init_buffer();
  }

  // Geometry (cell counts — the public data IS the interface; naming
  // doctrine 2026-12-19: no trailing underscores, no accessor/member
  // same-name pairs)
  int width = 0;
  int height = 0;

  // Cell access (0-based cell coordinates) — bounds-checked
  void set_cell(int column, int row, const Cell& cell);
  [[nodiscard]] const Cell& get_cell(int column, int row) const noexcept;
  void clear_cell(int column, int row);

  // Clear a rectangular region to empty cells (current drawing colours) —
  // Funky's terminal clears arbitrary rectangles the same way (clear_rows
  // cx cy cw ch, terminal.fky:520). Out-of-bounds parts are skipped per
  // cell, so partial/off-screen regions are safe.
  void clear_region(int column, int row, int region_width, int region_height);

  // Drawing operations (cell coordinates)
  void draw_text(int column, int row, const std::u32string& text);

  // UTF-8 overload — the app's natural text type: decodes bytes to code
  // points and delegates, so callers never convert by hand. (std::string,
  // string literals and string_view all bind here; U"" literals keep
  // binding the u32string overload — no ambiguity between the two.)
  void draw_text(int column, int row, std::string_view utf8);

  // Copy a rectangular region of THIS canvas into another at a target
  // position (cell coordinates in each surface's own space). The source
  // rectangle is clipped to this canvas; destination cells outside the
  // target are skipped — Funky's $std::copy shape (generic_terminal.fky),
  // which the window composite rides: a window canvas blits its visible
  // slice into the screen canvas at the band origin.
  void copy_region_to(Canvas& target, int source_column, int source_row,
                      int region_width, int region_height, int target_column,
                      int target_row) const;

  void clear();

  // Current drawing colours (setters; the clean-slate defaults above are
  // the construction-time values)
  void set_fg_color(uint32_t rgb) noexcept { fg_color = rgb; }
  void set_bg_color(uint32_t rgb) noexcept { bg_color = rgb; }

  // The drawing colours' readers — the WM's band clear reads the canvas
  // background to blank a window's content band with the app's own
  // background colour (Funky's clear view with clear_colour_of,
  // window_manager.fky $show_contents). Named drawing_*_color: the
  // members themselves carry the plain names.
  [[nodiscard]] uint32_t drawing_fg_color() const noexcept { return fg_color; }
  [[nodiscard]] uint32_t drawing_bg_color() const noexcept { return bg_color; }

  // Current text-attribute drawing state (same pattern as the colours):
  // set REPLACES the mask, add ORs bits in, clear resets to none. Cells
  // born from draw_text/clear_cell carry it (the viewers' markdown/HTML/
  // source styling runs set this before drawing).
  void set_text_attributes(text_attribute attributes) noexcept {
    text_attributes = static_cast<uint16_t>(attributes);
  }
  void add_text_attributes(text_attribute attributes) noexcept {
    text_attributes |= static_cast<uint16_t>(attributes);
  }
  void clear_text_attributes() noexcept { text_attributes = 0; }

  // Desired cursor position (cell coordinates). update() moves the
  // hardware cursor here in its finish step.
  void set_cursor(int column, int row) noexcept {
    cursor_column = column;
    cursor_row = row;
  }

 protected:
  // Single buffer: what we want the screen to be
  std::vector<Cell> cells;

  // Current drawing state (colours + text attributes + desired cursor
  // position)
  uint32_t fg_color = DEFAULT_FG_COLOR;
  uint32_t bg_color = DEFAULT_BG_COLOR;
  uint16_t text_attributes = 0;
  int cursor_column = 0;
  int cursor_row = 0;

  // A cell carrying the FULL current drawing state (colours + attributes)
  // — the single place desired-state cells are born (clear_cell/draw_text).
  Cell styled_cell(char32_t cell_character) const noexcept {
    Cell cell{cell_character, fg_color, bg_color};
    cell.text_attributes = text_attributes;
    return cell;
  }

  // Reset the drawing settings (colours, text attributes, desired cursor
  // position) to the construction-time defaults. The cell buffer's clean
  // state is covered by resize()/init_buffer(); this completes the
  // clean-slate contract for re-initialization (Terminal::initialize
  // implies clear — ruling 2026-12-19). Cursor VISIBILITY lives in
  // Terminal, not here.
  void reset_settings() noexcept {
    fg_color = DEFAULT_FG_COLOR;
    bg_color = DEFAULT_BG_COLOR;
    text_attributes = 0;
    cursor_column = 0;
    cursor_row = 0;
  }

  // Internal helpers — bounds-checked indexing
  [[nodiscard]] constexpr bool in_bounds(int column, int row) const noexcept {
    return column >= 0 && column < width && row >= 0 && row < height;
  }

  [[nodiscard]] constexpr std::size_t index(int column,
                                            int row) const noexcept {
    return static_cast<std::size_t>(row) * static_cast<std::size_t>(width) +
           static_cast<std::size_t>(column);
  }

 private:
  void init_buffer() noexcept {
    const auto size = static_cast<std::size_t>(width) * height;
    cells.assign(size, Cell{});
  }
};

}  // namespace fkcpp::term
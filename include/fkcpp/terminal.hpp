#pragma once

#include <string>
#include <cstddef>
#include <cstdint>

#include <fkcpp/io_object.hpp>  // For io namespace access

namespace fkcpp::term {

// Terminal: owns the device state model and provides high-level output methods.
// Tracks cursor position (1-based), manages raw mode with RAII.
class Terminal {
  public:
    Terminal();
    ~Terminal();

    // Non-copyable, non-movable (owns terminal state)
    Terminal(const Terminal&) = delete;
    Terminal& operator=(const Terminal&) = delete;
    Terminal(Terminal&&) = delete;
    Terminal& operator=(Terminal&&) = delete;

    // Geometry
    int width() const { return width_; }
    int height() const { return height_; }
    void resize(); // Re-query terminal size (call on SIGWINCH)

    // Raw mode control
    bool enter_raw_mode();
    void exit_raw_mode();

    // Positioning and writing
    void put(const std::string& text, int col, int row); // 1-based coordinates
    void reposition(int row, int col); // Move cursor only (1-based)
    void write_raw(const std::string& data); // Direct write (no state tracking)
    void clear_screen();
    void clear_line();

    // Cursor visibility
    void show_cursor();
    void hide_cursor();

    // Colours (truecolor RGB)
    void set_draw_colour(uint32_t rgb); // Foreground
    void set_clear_colour(uint32_t rgb); // Background
    void reset_colours();

    // Cursor position tracking
    int cursor_row() const { return cursor_row_; }
    int cursor_col() const { return cursor_col_; }

  private:
    int width_ = 80;
    int height_ = 24;
    int cursor_row_ = 1; // 1-based terminal row
    int cursor_col_ = 1; // 1-based terminal column
    bool raw_mode_active_ = false;

    void query_size();
};

}  // namespace fkcpp::term

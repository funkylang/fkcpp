#pragma once

#include <string>
#include <cstddef>
#include <cstdint>

#include <fkcpp/io_object.hpp>  // io namespace + io::resource base
#include <fkcpp/keys.hpp>       // KeyScanner for key_event transform
#include <fkcpp/posix.hpp>      // terminal_attributes, file_descriptor

namespace fkcpp::term {

using fkcpp::posix::file_descriptor;      // typed descriptor in the class below
using fkcpp::posix::terminal_attributes;  // raw-mode device state

// Terminal: the abstraction of the text-terminal device.
//
// It is an io::resource: applications explicitly create Terminal instances,
// optionally bound to specific file descriptors (for multi-client servers).
// Each terminal manages its own raw mode state and restores it on destruction.
// Output always goes through the io object.
class Terminal : public io::resource {
  public:
    // Default constructor: uses stdin/stdout.
    Terminal();

    // Constructor for specific file descriptors (multi-client support).
    Terminal(const file_descriptor& input, const file_descriptor& output);

    ~Terminal(); // finalization: restore device state if still owned

    // Non-copyable, non-movable (owns terminal state)
    Terminal(const Terminal&) = delete;
    Terminal& operator=(const Terminal&) = delete;
    Terminal(Terminal&&) = delete;
    Terminal& operator=(Terminal&&) = delete;

    // Register this terminal as an io resource. Call this after construction
    // if you want the io-object to manage its lifetime (recommended).
    void register_with_io();

    // Geometry
    int width() const { return width_; }
    int height() const { return height_; }
    void resize(); // Re-query terminal size (call on SIGWINCH)

    // Raw mode control (device state owned by this resource).
    bool enter_raw_mode();
    void exit_raw_mode();

    // Positioning and writing
    void put(const std::string& text, int col, int row); // 1-based
    void reposition(int row, int col); // Move cursor only (1-based)
    void write_raw(const std::string& data); // Through the io object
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

    // Is the device input attached to a terminal?
    bool is_input_terminal() const;

    // Enable automatic key scanning: registers an internal READ handler
    // that scans for keys and emits key_events for each detected key.
    void enable_key_scanning();

  private:
    file_descriptor input_fd;
    file_descriptor output_fd;

    // Raw-mode device state (restored on finalization).
    terminal_attributes saved_termios{};
    bool owns_device_state = false;
    bool raw_mode_active_ = false;

    int width_ = 80;
    int height_ = 24;
    int cursor_row_ = 1; // 1-based terminal row
    int cursor_col_ = 1; // 1-based terminal column

    // Library-level key transform state: the scanner (with its buffering of
    // split escape sequences) and whether enable_key_scanning() has run.
    KeyScanner key_scanner_;
    bool key_scanning_enabled_ = false;

    void query_size();
};

// ============================================================================
// Free helper functions (not lazy singletons - just convenience wrappers).
// ============================================================================

// Is the standard input a terminal?
bool is_tty();

// Get terminal size from the standard input (with COLUMNS/LINES fallbacks).
void get_terminal_size(int& width_out, int& height_out);

}  // namespace fkcpp::term

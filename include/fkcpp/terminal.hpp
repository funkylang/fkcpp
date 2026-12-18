#pragma once

#include <string>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>

#include <fkcpp/canvas.hpp>      // Canvas base class (single-buffer drawing surface)
#include <fkcpp/io_object.hpp>  // io namespace + IoObject reference
#include <fkcpp/keys.hpp>       // KeyScanner for key_event transform
#include <fkcpp/posix.hpp>      // terminal_attributes, file_descriptor

namespace fkcpp::term {

using fkcpp::posix::file_descriptor;      // typed descriptor in the class below
using fkcpp::posix::terminal_attributes;  // raw-mode device state

// Terminal dimensions — only constructible with valid (positive) values.
// This makes it impossible to accidentally create a Terminal with invalid size.
struct TerminalSize {
  int width;
  int height;

  TerminalSize(int w, int h) : width(w), height(h) {
    if (w <= 0 || h <= 0) {
      throw std::invalid_argument("Terminal dimensions must be positive");
    }
  }
};

// Query terminal size from a file descriptor. Returns nullopt on failure.
std::optional<TerminalSize> query_terminal_size(const file_descriptor& fd);

// Terminal: a Canvas with terminal-specific features (raw mode, key scanning).
//
// Terminal inherits from Canvas for rendering. It manages raw mode state
// and key scanning, but does NOT perform I/O directly. Applications must
// call render() to flush changes via io::IoObject.
//
// Usage pattern:
//   io::IoObject io;
//   auto terminal = Terminal::create_auto(io);  // queries size, constructs safely
//   terminal->initialize();
//   terminal->draw_text(0, 0, U"Hello");
//   terminal->render();
//   terminal->finalize();
class Terminal : public Canvas {
  public:
    struct Options {
      file_descriptor input_fd = posix::stdin_fd; // for reading key events
      file_descriptor output_fd = posix::stdout_fd; // for writing escape sequences
      bool enable_key_scanning = false;           // auto-register key handler

      Options() = default; // Explicit default constructor for {} initialization
    };

    // Direct constructor: requires valid TerminalSize (throws if invalid).
    Terminal(io::IoObject& io, TerminalSize size, const Options& opts);

    // Factory: queries terminal size and constructs. Returns nullptr on failure.
    // This is the recommended way to create a Terminal.
    static std::unique_ptr<Terminal> create_auto(io::IoObject& io,
                                                 const Options& opts);

    ~Terminal(); // does NOT perform I/O — finalize() must be called explicitly

    // Non-copyable, non-movable (owns terminal state)
    Terminal(const Terminal&) = delete;
    Terminal& operator=(const Terminal&) = delete;
    Terminal(Terminal&&) = delete;
    Terminal& operator=(Terminal&&) = delete;

    // Initialize the terminal: enter raw mode, optionally set up key scanning.
    // Must be called before using the terminal for I/O operations.
    void initialize();

    // Finalize the terminal: restore device state.
    // Must be called explicitly — destructor does NOT perform I/O.
    void finalize();

    // Render: generate escape sequences from Canvas::update() and write via io.
    void render();

    // Raw mode control (device state owned by this terminal).
    bool enter_raw_mode();
    void exit_raw_mode();

    // Cursor visibility
    void show_cursor();
    void hide_cursor();

    // Raw escape sequence output (for EditWindow compatibility)
    void write_raw(const std::string& data) { io_.write(data); }

    // Is the device input attached to a terminal?
    bool is_input_terminal() const;

  private:
    io::IoObject& io_;
    Options opts_;

    // Two-buffer rendering: current_buffer_ tracks what's actually on screen.
    // render() compares this against the Canvas base (desired state) and emits
    // only the differences as escape sequences.
    std::vector<Cell> current_buffer_;
    bool buffer_initialized_ = false;

    // Hardware cursor/colour tracking across renders — the C++ equivalent of
    // what Funky's current_buffer stores (cursor_x_of, cursor_y_of,
    // draw_colour_of, clear_colour_of, cursor_is_visible_of). render() resumes
    // from these and commits its final state back at the end ($finish /
    // update_current_buffer, terminal.fky:1277-1317).
    int hw_cursor_x_ = -1;                 // -1 = undefined (Funky is_undefined)
    int hw_cursor_y_ = -1;
    uint32_t hw_draw_colour_ = 0xFFFFFFFF;   // INVALID_COLOUR sentinel
    uint32_t hw_clear_colour_ = 0xFFFFFFFF;
    bool hw_cursor_visible_ = true;          // visibility as last emitted
    std::optional<uint32_t> hw_cursor_colour_;  // nullopt = default (Funky
                                                // cursor_colour.is_undefined)

    // Desired cursor visibility (Funky: cursor_is_visible_of(terminal)).
    // show_cursor()/hide_cursor() set this; render() emits the change.
    bool cursor_visible_ = true;

    // Raw-mode device state (restored on finalization).
    terminal_attributes saved_termios{};
    bool owns_device_state = false;
    bool raw_mode_active_ = false;
    bool initialized_ = false;

    // Library-level key transform state.
    KeyScanner key_scanner_;
    bool key_scanning_enabled_ = false;

    // Initialize current_buffer_ to match canvas dimensions.
    void init_current_buffer() noexcept {
      const auto size = static_cast<std::size_t>(width_) * height_;
      // Sentinel: impossible character forces full redraw on first render.
      const Cell sentinel{static_cast<char32_t>(0xFFFFFFFFu), 0, 0};
      current_buffer_.assign(size, sentinel);
      buffer_initialized_ = true;
    }
};

// ============================================================================
// Free helper functions (not lazy singletons - just convenience wrappers).
// ============================================================================

// Is the standard input a terminal?
bool is_tty();

// Get terminal size from the standard input (with COLUMNS/LINES fallbacks).
void get_terminal_size(int& width_out, int& height_out);

}  // namespace fkcpp::term

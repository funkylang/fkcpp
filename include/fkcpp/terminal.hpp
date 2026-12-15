#pragma once

#include <string>
#include <cstddef>
#include <cstdint>

#include <fkcpp/canvas.hpp>      // Canvas base class with double buffering
#include <fkcpp/io_object.hpp>  // io namespace + IoObject reference
#include <fkcpp/keys.hpp>       // KeyScanner for key_event transform
#include <fkcpp/posix.hpp>      // terminal_attributes, file_descriptor

namespace fkcpp::term {

using fkcpp::posix::file_descriptor;      // typed descriptor in the class below
using fkcpp::posix::terminal_attributes;  // raw-mode device state

// Terminal: a Canvas with terminal-specific features (raw mode, key scanning).
//
// Terminal inherits from Canvas for double-buffered rendering. It manages
// raw mode state and key scanning, but does NOT perform I/O directly.
// Applications must call render() to flush changes via io::IoObject.
//
// Usage pattern:
//   io::IoObject io;
//   term::Terminal terminal(io, 80, 24);
//   terminal.initialize();  // enter raw mode, register with io
//   terminal.draw_text(0, 0, U"Hello");
//   terminal.render();      // flush changes to terminal
//   terminal.finalize();    // restore device state
class Terminal : public Canvas {
 public:
  struct Options {
    file_descriptor input_fd = posix::stdin_fd;   // for reading key events
    file_descriptor output_fd = posix::stdout_fd; // for writing escape sequences
    bool enable_key_scanning = false;             // auto-register key handler
  };

  // Construct a terminal with given dimensions.
  Terminal(io::IoObject& io, int width, int height, const Options& opts);

  ~Terminal();  // does NOT perform I/O — finalize() must be called explicitly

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

  // Temporary compatibility method for EditWindow (will be removed later)
  void write_raw(const std::string& data) { io_.write(data); }

  // Is the device input attached to a terminal?
  bool is_input_terminal() const;

 private:
  io::IoObject& io_;
  Options opts_;
  
  // Raw-mode device state (restored on finalization).
  terminal_attributes saved_termios{};
  bool owns_device_state = false;
  bool raw_mode_active_ = false;
  bool initialized_ = false;

  // Library-level key transform state.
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

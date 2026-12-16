//
//  fkcpp::term::Terminal — Canvas-based terminal with raw mode and key scanning.
//
//  Terminal inherits from Canvas for double-buffered rendering. It manages
//  raw mode state and key scanning, but does NOT perform I/O directly.
//  Applications must call render() to flush changes via io::IoObject.
//

#include <fkcpp/key_scan.hpp>
#include <fkcpp/terminal.hpp>

#include <cstdlib>  // getenv, atoi

namespace fkcpp::term {

using fkcpp::posix::file_descriptor;
using fkcpp::posix::posix_error;

namespace {

// Resolve device geometry: TIOCGWINSZ first, then COLUMNS/LINES, then 80x24.
void resolve_size(const file_descriptor &fd, int &width_out, int &height_out) {
  int width = 0;
  int height = 0;
  try {
    posix::get_terminal_size(fd, &width, &height);
  } catch (const posix_error &) {
    // fall through to environment fallback
  }
  if (width > 0 && height > 0) {
    width_out = width;
    height_out = height;
    return;
  }

  const char *env_columns = ::getenv("COLUMNS");
  const char *env_lines = ::getenv("LINES");
  width_out = 80;
  height_out = 24;
  if (env_columns && env_lines) {
    int parsed_width = std::atoi(env_columns);
    int parsed_height = std::atoi(env_lines);
    if (parsed_width > 0 && parsed_height > 0) {
      width_out = parsed_width;
      height_out = parsed_height;
    }
  }
}

}  // namespace

std::optional<TerminalSize> query_terminal_size(const file_descriptor& fd) {
  int width = 0, height = 0;
  resolve_size(fd, width, height);
  
  if (width <= 0 || height <= 0) {
    return std::nullopt;
  }
  
  return TerminalSize{width, height};
}

// ============================================================================
// Terminal (Canvas-based with raw mode and key scanning)
// ============================================================================

Terminal::Terminal(io::IoObject& io, TerminalSize size, const Options& opts)
    : Canvas(size.width, size.height), io_(io), opts_(opts) {
  // Canvas is now guaranteed to have valid dimensions
}

std::unique_ptr<Terminal> Terminal::create_auto(io::IoObject& io,
                                                 const Options& opts) {
  auto size = query_terminal_size(opts.input_fd);
  if (!size.has_value()) {
    return nullptr;  // Failed to query terminal size
  }
  
  return std::make_unique<Terminal>(io, *size, opts);
}

Terminal::~Terminal() {
  // Destructor does NOT perform I/O — finalize() must be called explicitly.
  // If finalize() wasn't called, we can't do much here anyway.
}

void Terminal::initialize() {
  if (initialized_) return;
  
  // Enter raw mode — fail explicitly if not a TTY
  if (!enter_raw_mode()) {
    throw std::runtime_error("Failed to enter raw mode (stdin is not a terminal?)");
  }
  
  // Start from a known state: clear screen, home cursor, reset colors.
  // Previous programs (or crashes) may have left the terminal in an
  // arbitrary state; this guarantees deterministic rendering.
  io_.write("\x1b[2J\x1b[H\x1b[0m");
  
  // Show cursor for input indication
  io_.write("\x1b[?25h");
  
  // Set up key scanning if requested
  if (opts_.enable_key_scanning) {
    // Start reading the input descriptor so read_events flow at all.
    io_.start_reading(opts_.input_fd);

    // Library-level READ transform: this handler is filtered to read_event
    // on our input fd, feeds the bytes through the scanner, and RETURNS
    // key_events — the dispatch loop re-delivers them to whatever handler
    // the application registered for key_event.
    io_.register_handler(
        opts_.input_fd, io::read_event_type_id,
        [this](const io::event &ev) { return scan_keys(key_scanner_, ev); });
    key_scanning_enabled_ = true;
  }
  
  initialized_ = true;
}

void Terminal::finalize() {
  if (!initialized_) return;
  
  // Restore terminal state
  exit_raw_mode();
  
  initialized_ = false;
}

void Terminal::render() {
  // Initialize current_buffer on first render (sentinel forces full redraw)
  if (!buffer_initialized_) {
    init_current_buffer();
  }
  
  std::ostringstream output;
  
  // Track cursor position for smart movement (Funky algorithm)
  int current_x = 0;
  int current_y = 0;
  bool cursor_position_valid = false;
  
  // Compare canvas (desired) vs current_buffer_ (actual) and emit differences
  for (int y = 0; y < height_; ++y) {
    for (int x = 0; x < width_; ++x) {
      const std::size_t idx = static_cast<std::size_t>(y) * width_ + x;
      const Cell& desired = cells_[idx];      // Canvas base class buffer
      const Cell& actual = current_buffer_[idx];
      
      // Skip if unchanged
      if (desired.character == actual.character &&
          desired.fg_color == actual.fg_color &&
          desired.bg_color == actual.bg_color) {
        continue;
      }
      
      // Move cursor to this position if needed
      if (!cursor_position_valid || x != current_x || y != current_y) {
        output << "\x1b[" << (y + 1) << ";" << (x + 1) << "H";
        cursor_position_valid = true;
      }
      
      // Emit colors and character
      output << "\x1b[38;2;" 
             << ((desired.fg_color >> 16) & 0xFF) << ";"
             << ((desired.fg_color >> 8) & 0xFF) << ";"
             << (desired.fg_color & 0xFF) << "m";
      output << "\x1b[48;2;" 
             << ((desired.bg_color >> 16) & 0xFF) << ";"
             << ((desired.bg_color >> 8) & 0xFF) << ";"
             << (desired.bg_color & 0xFF) << "m";
      
      // Output character (UTF-8 encoded)
      if (desired.character < 0x80) {
        output << static_cast<char>(desired.character);
      } else {
        output << "?";  // TODO: proper UTF-8 encoding
      }
      
      // Update tracking state
      current_x = x + 1;  // Cursor advances after writing
      current_y = y;
      
      // Update current_buffer to reflect what's now on screen
      current_buffer_[idx] = desired;
    }
  }
  
  if (!output.str().empty()) {
    io_.write(output.str());
  }
  
  // Position cursor at the Canvas cursor location (for input indication)
  int cx = cursor_x_;
  int cy = cursor_y_;
  output.str("");  // Clear and reuse buffer
  output << "\x1b[" << (cy + 1) << ";" << (cx + 1) << "H";
  io_.write(output.str());
}

bool Terminal::is_input_terminal() const {
  return posix::is_terminal(opts_.input_fd);
}

bool Terminal::enter_raw_mode() {
  if (raw_mode_active_) {
    return true;  // Already in raw mode.
  }
  if (!is_input_terminal()) {
    return false;
  }

  try {
    terminal_attributes current = posix::terminal_attributes::get(opts_.input_fd);

    // Save the original so finalization can restore it.
    if (!owns_device_state) {
      saved_termios = current;
      owns_device_state = true;
    }

    // Raw mode: no CR->LF translation, no echo, no flow control.
    current.use_canonical_mode(false);
    current.echo_characters(false);
    current.map_cr_to_lf_on_input(false);
    current.enable_xon_xoff_for_output(false);
    current.minimum_characters_for_canonical_read(1);
    current.timeout_for_reads(0.0);

    current.set(opts_.input_fd);
  } catch (const posix_error &) {
    return false;
  }

  raw_mode_active_ = true;
  // Save cursor position so we can restore it on exit.
  io_.write("\x1b[33s");  // DECSC - Save Cursor Position
  return true;
}

void Terminal::exit_raw_mode() {
  if (!raw_mode_active_) {
    return;
  }
  raw_mode_active_ = false;

  // Restore the saved device state (best effort).
  if (owns_device_state) {
    try {
      saved_termios.set(opts_.input_fd);
    } catch (const posix_error &) {
      // Best effort: still emit the visual restore sequences.
    }
  }
  owns_device_state = false;

  // Restore terminal appearance for a clean hand-back to the shell.
  io_.write("\x1b[r");     // DECSTR - Reset Scroll Region
  io_.write("\x1b[0m");    // SGR Reset
  io_.write("\x1b[u");     // DECRC - Restore Cursor Position
  io_.write("\x1b[?25h");  // Show cursor
}

void Terminal::show_cursor() { io_.write("\x1b[?25h"); }

void Terminal::hide_cursor() { io_.write("\x1b[?25l"); }

// ============================================================================
// Free helper functions (not lazy singletons - just convenience wrappers)
// ============================================================================

bool is_tty() { return posix::is_terminal(posix::stdin_fd); }

void get_terminal_size(int &width_out, int &height_out) {
  // Use stdin as the default terminal device
  resolve_size(posix::stdin_fd, width_out, height_out);
}

}  // namespace fkcpp::term

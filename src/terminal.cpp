//
//  fkcpp::term::Terminal — the text-terminal device as an io::resource.
//
//  Device state (raw mode) is owned here, not by the io object; all output
//  goes through the io object. See terminal.hpp and design doc section 11.
//

#include <fkcpp/key_scan.hpp>
#include <fkcpp/terminal.hpp>

#include <cstdlib> // getenv, atoi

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

} // namespace

// ============================================================================
// Terminal (the resource)
// ============================================================================

Terminal::Terminal()
  : input_fd(posix::stdin_fd), output_fd(posix::stdout_fd) {
  query_size();
}

Terminal::Terminal(const file_descriptor& input, const file_descriptor& output)
  : input_fd(input), output_fd(output) {
  query_size();
}

void Terminal::register_with_io() {
  // Register this terminal with io (io tracks but doesn't own).
  io::register_resource(this);
}

Terminal::~Terminal() {
  // Unregister from io if registered, then clean up device state.
  io::unregister_resource(this);
  exit_raw_mode();
}

void Terminal::query_size() {
  resolve_size(input_fd, width_, height_);
}

void Terminal::resize() {
  query_size();
}

void Terminal::enable_key_scanning() {
  if (key_scanning_enabled_) return;
  key_scanning_enabled_ = true;

  // Start reading the input descriptor so read_events flow at all.
  io::start_reading(input_fd);

  // Library-level READ transform (Funky pattern): this handler is filtered
  // to read_event on our input fd, feeds the bytes through the scanner, and
  // RETURNS key_events — the dispatch loop re-delivers them to whatever
  // handler the application registered for key_event. The application never
  // parses raw bytes; all escape-sequence buffering lives in the scanner.
  io::register_handler(input_fd, io::read_event_type_id,
      [this](const io::event &ev) {
        return scan_keys(key_scanner_, ev);
      });
}

bool Terminal::is_input_terminal() const {
  return posix::is_terminal(input_fd);
}

bool Terminal::enter_raw_mode() {
  if (raw_mode_active_) {
    return true; // Already in raw mode.
  }
  if (!is_input_terminal()) {
    return false;
  }

  try {
    terminal_attributes current = posix::terminal_attributes::get(input_fd);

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

    current.set(input_fd);
  } catch (const posix_error &) {
    return false;
  }

  raw_mode_active_ = true;
  // Save cursor position so we can restore it on exit.
  write_raw("\x1b[33s"); // DECSC - Save Cursor Position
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
      saved_termios.set(input_fd);
    } catch (const posix_error &) {
      // Best effort: still emit the visual restore sequences.
    }
  }
  owns_device_state = false;

  // Restore terminal appearance for a clean hand-back to the shell.
  write_raw("\x1b[r");    // DECSTR - Reset Scroll Region
  write_raw("\x1b[0m");   // SGR Reset
  write_raw("\x1b[u");    // DECRC - Restore Cursor Position
  write_raw("\x1b[?25h"); // Show cursor
}

void Terminal::put(const std::string& text, int col, int row) {
  reposition(row, col);
  write_raw(text);
}

void Terminal::reposition(int row, int col) {
  std::string seq = "\x1b[" + std::to_string(row) + ";" + std::to_string(col) + "H";
  write_raw(seq);
  cursor_row_ = row;
  cursor_col_ = col;
}

void Terminal::write_raw(const std::string& data) {
  // All output goes through the io-object; it is flushed on the next
  // get_events() pass (immediately for a running main loop).
  io::write(data);
}

void Terminal::clear_screen() {
  write_raw("\x1b[2J\x1b[H"); // Clear and home
  cursor_row_ = 1;
  cursor_col_ = 1;
}

void Terminal::clear_line() {
  write_raw("\x1b[2K"); // Clear current line
}

void Terminal::show_cursor() {
  write_raw("\x1b[?25h");
}

void Terminal::hide_cursor() {
  write_raw("\x1b[?25l");
}

void Terminal::set_draw_colour(uint32_t rgb) {
  uint16_t r = (rgb >> 16) & 0xFFFF;
  uint16_t g = (rgb >> 8) & 0xFF;
  uint16_t b = rgb & 0xFF;

  std::string seq = "\x1b[38;2;" + std::to_string(r) + ";" +
                    std::to_string(g) + ";" + std::to_string(b) + "m";
  write_raw(seq);
}

void Terminal::set_clear_colour(uint32_t rgb) {
  uint16_t r = (rgb >> 16) & 0xFFFF;
  uint16_t g = (rgb >> 8) & 0xFF;
  uint16_t b = rgb & 0xFF;

  std::string seq = "\x1b[48;2;" + std::to_string(r) + ";" +
                    std::to_string(g) + ";" + std::to_string(b) + "m";
  write_raw(seq);
}

void Terminal::reset_colours() {
  write_raw("\x1b[39;49m");
}

// ============================================================================
// Free helper functions (not lazy singletons - just convenience wrappers)
// ============================================================================

bool is_tty() {
  return posix::is_terminal(posix::stdin_fd);
}

void get_terminal_size(int& width_out, int& height_out) {
  // Use stdin as the default terminal device
  Terminal term;
  term.resize(); // re-query (TIOCGWINSZ, then COLUMNS/LINES, then 80x24)
  width_out = term.width();
  height_out = term.height();
}

}  // namespace fkcpp::term

#include <fkcpp/terminal.hpp>

#include <unistd.h>  // For ::write() on STDOUT_FILENO

namespace fkcpp::term {

Terminal::Terminal() {
  query_size();
}

Terminal::~Terminal() {
  // RAII: always exit raw mode on destruction
  exit_raw_mode();
}

void Terminal::query_size() {
  int w, h;
  io::get_terminal_size(w, h);
  width_ = w;
  height_ = h;
}

void Terminal::resize() {
  query_size();
}

bool Terminal::enter_raw_mode() {
  if (raw_mode_active_) {
    return true;  // Already in raw mode
  }
  if (!io::enter_raw_mode()) {
    return false;
  }
  raw_mode_active_ = true;
  // Save cursor position so we can restore it later
  write_raw("\x1b[33s");  // DECSC - Save Cursor Position
  return true;
}

void Terminal::exit_raw_mode() {
  if (!raw_mode_active_) {
    return;
  }
  io::exit_raw_mode();
  raw_mode_active_ = false;
  // Restore terminal state for clean shell exit
  write_raw("\x1b[r");    // DECSTR - Reset Scroll Region
  write_raw("\x1b[0m");   // SGR Reset
  write_raw("\x1b[u");    // DECRC - Restore Cursor Position
  write_raw("\x1b[?25h"); // Show cursor
}

void Terminal::put(const std::string& text, int col, int row) {
  // Move cursor and write text (col and row are 1-based)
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
  // Direct write to stdout (immediate, no queuing)
  size_t offset = 0;
  while (offset < data.size()) {
    ssize_t written = ::write(STDOUT_FILENO, data.data() + offset, 
                               data.size() - offset);
    if (written <= 0) break;  // Error or partial write
    offset += static_cast<size_t>(written);
  }
}

void Terminal::clear_screen() {
  write_raw("\x1b[2J\x1b[H");  // Clear and home
  cursor_row_ = 1;
  cursor_col_ = 1;
}

void Terminal::clear_line() {
  write_raw("\x1b[2K");  // Clear current line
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

}  // namespace fkcpp::term

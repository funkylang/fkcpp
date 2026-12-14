// test_size — prints the terminal size as seen through fkcpp::io
#include <fkcpp/io_object.hpp>
#include <fkcpp/terminal.hpp>
#include <string>

int main() {
  int width = 0, height = 0;
  fkcpp::term::get_terminal_size(width, height);

  std::string screen = "\x1b[2J\x1b[H";   // clear screen, move home
  screen += "fkcpp::io reports terminal size: ";
  screen += std::to_string(width);
  screen += " x ";
  screen += std::to_string(height);
  screen += "\n";
  screen += "is_tty: ";
  screen += fkcpp::term::is_tty() ? "yes" : "no";
  screen += "\n";

  fkcpp::io::write(screen);
  fkcpp::io::get_events(0.1);   // flush writes
  return 0;
}

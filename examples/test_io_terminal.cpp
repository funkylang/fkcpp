#include <fkcpp/io_object.hpp>
#include <fkcpp/color.hpp>
#include <fkcpp/terminal.hpp>
#include <thread>
#include <chrono>
#include <cstdlib>  // EXIT_SUCCESS, EXIT_FAILURE

using namespace fkcpp;

int main() {
  io::write("Starting test...\n");
  io::get_events(0.1);  // flush

  // Enter raw mode (explicitly create terminal and register with io)
  term::Terminal screen;
  screen.register_with_io();
  screen.enter_raw_mode();

  io::write("Entering raw mode and testing...\n");
  io::get_events(0.1);  // flush

  // Write some test output with colors
  io::write(term::fg_color(term::RED));  // Red foreground
  io::write("Red text: ");

  io::write(term::fg_color(term::GREEN));  // Green foreground
  io::write("Green text: ");

  io::write(term::fg_color(term::BLUE));  // Blue foreground
  io::write("Blue text\n");

  // Reset colors
  io::write(term::RESET);

  io::write("Waiting for input (press any key to exit)...\n");
  io::get_events(0.1);  // flush

  // Wait a bit then exit
  std::this_thread::sleep_for(std::chrono::seconds(3));

  // Cleanup happens automatically in destructor
  io::write("Done. Terminal should be restored.\n");
  io::get_events(0.1);  // flush before exit

  io::exit(EXIT_SUCCESS);
}

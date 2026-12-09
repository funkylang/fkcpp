#include <fkcpp/io_object.hpp>
#include <fkcpp/terminal_state.hpp>
#include <fkcpp/color.hpp>
#include <iostream>
#include <thread>
#include <chrono>

using namespace fkcpp;

int main() {
  std::cout << "Starting test..." << std::endl;
  
  // Create terminal state handler (RAII)
  term::TerminalState terminal_state;
  
  std::cout << "Entering raw mode and testing..." << std::endl;
  
  // Write some test output with colors
  io::write(term::fg_color(term::RED));   // Red foreground
  io::write("Red text: ");
  
  io::write(term::fg_color(term::GREEN)); // Green foreground
  io::write("Green text: ");
  
  io::write(term::fg_color(term::BLUE));  // Blue foreground
  io::write("Blue text\n");
  
  // Reset colors
  io::write(term::RESET);
  
  std::cout << "Waiting for input (press any key to exit)..." << std::endl;
  
  // Wait a bit then exit
  std::this_thread::sleep_for(std::chrono::seconds(3));
  
  // Cleanup happens automatically in destructor
  std::cout << "Done. Terminal should be restored." << std::endl;
  
  return 0;
}</parameter>

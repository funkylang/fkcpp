// Test the basic I/O functionality of fkcpp-io library
#include <fkcpp/io_object.hpp>
#include <fkcpp/terminal.hpp>

#include <iostream>

using namespace fkcpp;

int main() {
  std::cout << "Testing fkcpp-io library..." << std::endl;

  // Test basic write function.
  io::write("Hello, World! ");

  // Get events (this will execute the queued write), dispatching each by its
  // concrete type via dynamic_cast.
  auto events = io::get_events(0.1); // 100ms timeout

  for (const auto& event : events) {
    std::cout << "Event received: ";
    if (dynamic_cast<const io::write_completed_event*>(event.get())) {
      std::cout << "WRITE_COMPLETED";
    } else if (auto* failed =
                 dynamic_cast<const io::write_failed_event*>(event.get())) {
      std::cout << "WRITE_FAILED";
      std::cout << " (error: " << failed->error << ")";
    } else if (auto* read =
                 dynamic_cast<const io::read_event*>(event.get())) {
      std::cout << "READ";
      if (!read->data.empty()) {
        std::cout << " (data: " << read->data << ")";
      }
    } else {
      std::cout << "UNKNOWN";
    }
    std::cout << std::endl;
  }

  // Test terminal size query.
  int width, height;
  term::get_terminal_size(width, height);
  std::cout << "Terminal size: " << width << "x" << height << std::endl;

  std::cout << "Basic I/O test completed successfully!" << std::endl;

  return 0;
}

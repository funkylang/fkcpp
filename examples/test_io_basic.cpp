// Test the basic I/O functionality of fkcpp-io library
#include <fkcpp/io_object.hpp>

#include <iostream>

using namespace fkcpp;

int main() {
  std::cout << "Testing fkcpp-io library..." << std::endl;
  
  // Test basic write function
  io::write("Hello, World! ");
  
  // Get events (this will execute the queued write)
  auto events = io::get_events(0.1);  // 100ms timeout
  
  if (!events.empty()) {
    for (const auto& event : events) {
      std::cout << "Event received: ";
      switch (event.type) {
        case io::EventType::READ:
          std::cout << "READ";
          break;
        case io::EventType::WRITE_COMPLETED:
          std::cout << "WRITE_COMPLETED";
          break;
        case io::EventType::WRITE_FAILED:
          std::cout << "WRITE_FAILED";
          break;
        default:
          std::cout << "UNKNOWN";
          break;
      }
      if (!event.data.empty()) {
        std::cout << " (data: " << event.data << ")";
      }
      std::cout << std::endl;
    }
  }
  
  // Test terminal size query
  int width, height;
  io::get_terminal_size(width, height);
  std::cout << "Terminal size: " << width << "x" << height << std::endl;
  
  std::cout << "Basic I/O test completed successfully!" << std::endl;
  
  return 0;
}
  

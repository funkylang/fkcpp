// Smoke test for fkcpp-io: verifies the io singleton compiles, links, and runs.
#include <fkcpp/io_object.hpp>
#include <iostream>

int main() {
  // Terminal capability queries through the public API.
  bool is_terminal = fkcpp::io::is_tty();
  std::cout << "is_tty: " << (is_terminal ? "yes" : "no") << "\n";

  int width = 0, height = 0;
  fkcpp::io::get_terminal_size(width, height);
  std::cout << "terminal_size: " << width << "x" << height << "\n";

  // Queue a write and flush it through the event loop.
  fkcpp::io::write("smoke_io ok\n");
  auto events = fkcpp::io::get_events(1.0);
  for (const auto& e : events) {
    if (e.type == fkcpp::io::EventType::WRITE_COMPLETED) {
      std::cout << "write: completed\n";
    } else if (e.type == fkcpp::io::EventType::WRITE_FAILED) {
      std::cerr << "write failed: " << e.data << "\n";
      return 1;
    }
  }

  std::cout << "io smoke test: OK\n";
  return 0;
}

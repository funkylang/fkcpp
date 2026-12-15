// Smoke test for fkcpp-io: verifies the io library compiles, links, and runs.
#include <fkcpp/io_object.hpp>
#include <iostream>

int main() {
  // Create IoObject instance (convention: named "io")
  fkcpp::io::IoObject io;

  // Queue a write and flush it through the event loop, then dispatch the
  // resulting events via dynamic_cast (the TEDI main-loop pattern).
  io.write("smoke_io ok\n");
  for (const auto& e : io.get_events()) {
    if (dynamic_cast<const fkcpp::io::write_completed_event*>(e.get())) {
      std::cout << "write: completed\n";
    } else if (auto* failed =
                   dynamic_cast<const fkcpp::io::write_failed_event*>(
                       e.get())) {
      std::cerr << "write failed: " << failed->error << "\n";
      return 1;
    }
  }

  std::cout << "io smoke test: OK\n";
  return 0;
}

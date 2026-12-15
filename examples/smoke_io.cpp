// Smoke test for fkcpp-io: verifies the io singleton compiles, links, and runs.
#include <fkcpp/io_object.hpp>
#include <fkcpp/terminal.hpp>
#include <iostream>

int main() {
  // Terminal capability queries through the public API.
  bool is_terminal = fkcpp::term::is_tty();
  std::cout << "is_tty: " << (is_terminal ? "yes" : "no") << "\n";

  int width = 0, height = 0;
  fkcpp::term::get_terminal_size(width, height);
  std::cout << "terminal_size: " << width << "x" << height << "\n";

  // Queue a write and flush it through the event loop, then dispatch the
  // resulting events via dynamic_cast (the TEDI main-loop pattern).
  fkcpp::io::write("smoke_io ok\n");
  for (const auto& e : fkcpp::io::get_events(1.0)) {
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

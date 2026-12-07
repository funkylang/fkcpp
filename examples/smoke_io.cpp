// Smoke test for fkcpp-io: verifies io_object compiles, links, and runs.
#include <fkcpp/io_object.hpp>
#include <cstdint>
#include <iostream>

int main() {
  // Create an io_object (move-only) and exercise its basic interface.
  fkcpp::IoObject io_object;

  // Demonstrate move semantics (transfer of ownership).
  fkcpp::IoObject moved_io(std::move(io_object));
  io_object = fkcpp::IoObject();   // re-initialize for the test below

  int width = 0, height = 0;
  io_object.query_size(width, height);
  std::cout << "query_size: " << width << "x" << height << "\n";

  bool is_terminal = io_object.is_tty();
  std::cout << "is_tty: " << (is_terminal ? "yes" : "no") << "\n";

  // Demonstrate that we can move-assign back.
  fkcpp::IoObject target;
  target = std::move(moved_io);

  std::cout << "io_object smoke test: OK\n";
  return 0;
}

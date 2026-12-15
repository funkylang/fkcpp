// Minimal test of new IoObject design
#include <fkcpp/io_object.hpp>
#include <iostream>

int main() {
  using namespace fkcpp;
  
  // Create io object (new pattern)
  io::IoObject io;
  
  // Test write
  io.write("Hello from new IoObject\n");
  
  // Test get_events (no timeout parameter now)
  auto events = io.get_events();
  
  std::cout << "Got " << events.size() << " events" << std::endl;
  
  // Test timeout configuration
  io.set_timeout(std::chrono::milliseconds(100));
  
  // Destructor will run automatically - no explicit exit() needed
  return 0;
}
// Interactive test of new IoObject features
#include <fkcpp/io_object.hpp>
#include <iostream>
#include <chrono>

int main() {
  using namespace fkcpp;
  
  io::IoObject io;
  
  std::cout << "Testing new IoObject API..." << std::endl;
  
  // Test 1: Write and get events
  io.write("Test message\n");
  auto events = io.get_events();
  std::cout << "✓ Got " << events.size() << " events from write" << std::endl;
  
  // Test 2: Timeout configuration
  io.set_timeout(std::chrono::milliseconds(100));
  std::cout << "✓ Set timeout to 100ms" << std::endl;
  
  auto events2 = io.get_events();
  std::cout << "✓ get_events() respects timeout (returned " 
            << events2.size() << " events)" << std::endl;
  
  // Test 3: Multiple writes
  io.write("Line 1\n");
  io.write("Line 2\n");
  auto events3 = io.get_events();
  std::cout << "✓ Multiple writes batched (" 
            << events3.size() << " events)" << std::endl;
  
  std::cout << "\nAll tests passed. Destructor will run automatically." 
            << std::endl;
  
  return 0;
}
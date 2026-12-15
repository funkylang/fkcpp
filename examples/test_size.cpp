// test_size — tests basic IO write functionality
#include <fkcpp/io_object.hpp>
#include <string>

int main() {
  // Create IoObject instance (convention: named "io")
  fkcpp::io::IoObject io;

  std::string output = "fkcpp::io test\n";
  
  io.write(output);
  io.get_events();  // flush writes
  return 0;
}

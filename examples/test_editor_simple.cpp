#include "fkcpp/editor.hpp"
#include <iostream>

using namespace fkcpp::term;

int main() {
  std::cout << "Testing basic construction..." << std::endl;
  try {
    WordWrapEditor editor(80);
    std::cout << "SUCCESS: Editor created with " << editor.lines().size()
              << " lines" << std::endl;
    return 0;
  } catch (const std::exception& e) {
    std::cout << "EXCEPTION: " << e.what() << std::endl;
    return 1;

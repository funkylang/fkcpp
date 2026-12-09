#include <fkcpp/color.hpp>
#include <string>
#include <cstdint>

namespace fkcpp::term {

std::string fg_color(uint32_t color) {
  uint16_t r = (color >> 16) & 0xFFFF;
  uint16_t g = (color >> 8) & 0xFFFF;
  uint16_t b = color & 0xFFFF;
  
  std::string result = "\x1b[38;2;";
  result += std::to_string(r);
  result += ";";
  result += std::to_string(g);
  result += ";";
  result += std::to_string(b);
  result += "m";
  return result;
}

std::string bg_color(uint32_t color) {
  uint16_t r = (color >> 16) & 0xFFFF;
  uint16_t g = (color >> 8) & 0xFFFF;
  uint16_t b = color & 0xFFFF;
  
  std::string result = "\x1b[48;2;";
  result += std::to_string(r);
  result += ";";
  result += std::to_string(g);
  result += ";";
  result += std::to_string(b);
  result += "m";
  return result;
}

std::string attributes(TextAttr attr) {
  if (attr == TextAttr::NORMAL) {
    return std::string(RESET);
  }
  
  std::string result = "\x1b[";
  bool first = true;
  
  // Map each attribute to its escape code
  auto add_attr = [&result, &first, attr](uint8_t code, TextAttr test) {
    uint8_t attr_value = static_cast<uint8_t>(attr);
    uint8_t test_value = static_cast<uint8_t>(test);
    
    if ((attr_value & test_value) == test_value) {
      if (!first) result += ";";
      result += std::to_string(code);
      first = false;
    }
  };
  
  add_attr(1, TextAttr::BOLD);           // Bold
  add_attr(3, TextAttr::ITALIC);         // Italic  
  add_attr(4, TextAttr::UNDERLINE);      // Underline
  add_attr(9, TextAttr::STRIKETHROUGH);  // Strikethrough
  
  result += "m";
  return result;
}

}  // namespace fkcpp::term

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

std::string attributes(text_attribute attr) {
  const uint16_t mask = static_cast<uint16_t>(attr);
  if (mask == 0) {
    return std::string(RESET);
  }

  std::string result = "\x1b[";
  bool first = true;

  // Map each attribute to its SGR on-code (the full set; off-codes are
  // the business of Terminal::update's toggle-pair emission).
  auto add_attr = [&result, &first, mask](uint16_t code, text_attribute test) {
    if ((mask & static_cast<uint16_t>(test)) != 0) {
      if (!first) result += ";";
      result += std::to_string(code);
      first = false;
    }
  };

  add_attr(1, text_attribute::bold);           // Bold
  add_attr(2, text_attribute::dim);            // Dim/faint
  add_attr(3, text_attribute::italic);         // Italic
  add_attr(4, text_attribute::underline);      // Underline
  add_attr(5, text_attribute::blink);          // Blink
  add_attr(7, text_attribute::reverse);        // Reverse video
  add_attr(8, text_attribute::conceal);        // Conceal
  add_attr(9, text_attribute::strikethrough);  // Strikethrough
  add_attr(53, text_attribute::overline);      // Overline

  result += "m";
  return result;
}

}  // namespace fkcpp::term

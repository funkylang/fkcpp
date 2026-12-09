#pragma once

#include <cstdint>
#include <string>

namespace fkcpp::term {

/**
 * @brief Color utilities for terminal output with true color support
 * 
 * Colors are packed as 24-bit RGB values (0-65535 per channel).
 * Uses modern escape sequences that work with contemporary terminals.
 */

// Color constants - named colors for convenience
constexpr uint32_t RED = 0xFF0000;
constexpr uint32_t GREEN = 0x00FF00;
constexpr uint32_t BLUE = 0x0000FF;
constexpr uint32_t YELLOW = 0xFFFF00;
constexpr uint32_t CYAN = 0x00FFFF;
constexpr uint32_t MAGENTA = 0xFF00FF;
constexpr uint32_t WHITE = 0xFFFFFF;
constexpr uint32_t BLACK = 0x000000;

// Additional common colors
constexpr uint32_t DARK_RED = 0x8B0000;
constexpr uint32_t DARK_GREEN = 0x006400;
constexpr uint32_t DARK_BLUE = 0x00008B;
constexpr uint32_t LIGHT_GREY = 0xD3D3D3;
constexpr uint32_t DARK_GREY = 0xA9A9A9;

/**
 * @brief Create a color from RGB components
 * 
 * @param r Red component (0-65535)
 * @param g Green component (0-65535) 
 * @param b Blue component (0-65535)
 * @return Packed 24-bit color value
 */
constexpr uint32_t make_color(uint16_t r, uint16_t g, uint16_t b) {
  return (static_cast<uint32_t>(r) << 16) |
         (static_cast<uint32_t>(g) << 8) |
         static_cast<uint32_t>(b);
}

/**
 * @brief Generate escape sequence to set foreground color
 * 
 * Uses SGR 38;2;R;G;B escape for true color support.
 * Modern terminals (GNOME Terminal, etc.) all support this.
 */
std::string fg_color(uint32_t color);

/**
 * @brief Generate escape sequence to set background color
 * 
 * Uses SGR 48;2;R;G;B escape for true color support.
 */
std::string bg_color(uint32_t color);

/**
 * @brief Generate escape sequence to reset all colors and attributes
 */
constexpr std::string_view RESET = "\x1b[0m";

/**
 * @brief Text attributes as bit flags
 */
enum class TextAttr : uint8_t {
  NORMAL       = 0,        // No attributes
  BOLD         = 1 << 0,   // Bold/bright text
  ITALIC       = 1 << 1,   // Italic text
  UNDERLINE    = 1 << 2,   // Underlined text
  STRIKETHROUGH= 1 << 3,   // Strikethrough text
};

/**
 * @brief Generate escape sequence for text attributes
 * 
 * Combines multiple attributes into a single escape sequence.
 */
std::string attributes(TextAttr attr);

}  // namespace fkcpp::term</parameter>

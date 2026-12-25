#pragma once

#include <cstdint>
#include <string>

namespace fkcpp::term {

/**
 * @brief Color utilities for terminal output with true color support
 *
 * Colors are packed as 24-bit RGB values (0-255 per channel = 16 M colours).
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

// Funky's palette entries the chrome layers share (basic/io/colours.fky):
// VERY_LIGHT_GREY tints the status band and the slider tracks. Promoted
// from the WM's private STATUS_BAND_COLOUR when the slider work became its
// second consumer (the promotion the constant's own comment anticipated).
constexpr uint32_t VERY_LIGHT_GREY = 0xE0E0E0;

/**
 * @brief Create a color from RGB components
 *
 * @param r Red component (0-255)
 * @param g Green component (0-255)
 * @param b Blue component (0-255)
 * @return Packed 24-bit color value
 */
constexpr uint32_t make_color(uint8_t r, uint8_t g, uint8_t b) {
  return (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) |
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
 * @brief Text attributes as bit flags (mask type: uint16_t)
 *
 * The complete practical SGR attribute set, each with its standard
 * off-code pair (see Terminal::update emission). Funky's implemented four
 * are included; the rest follow the same toggle-pair pattern. Bit values
 * are internal — combine and test with the bitwise operators below.
 */
enum class text_attribute : uint16_t {
  BOLD = 1,       // SGR 1  (off: 22)
  DIM = 2,        // SGR 2  (off: 22 — shared with bold; see emission note)
  ITALIC = 4,     // SGR 3  (off: 23)
  UNDERLINE = 8,  // SGR 4  (off: 24)
  BLINK = 16,     // SGR 5  (off: 25)
  REVERSE = 32,   // SGR 7  (off: 27) — fg/bg swapped at emission time
  CONCEAL = 64,   // SGR 8  (off: 28)
  STRIKETHROUGH = 128,  // SGR 9  (off: 29)
  OVERLINE = 256,       // SGR 53 (off: 55)
};

// Bitmask operators (the open_option pattern).
inline constexpr text_attribute operator|(text_attribute a, text_attribute b) {
  return static_cast<text_attribute>(static_cast<uint16_t>(a) |
                                     static_cast<uint16_t>(b));
}
inline constexpr text_attribute operator&(text_attribute a, text_attribute b) {
  return static_cast<text_attribute>(static_cast<uint16_t>(a) &
                                     static_cast<uint16_t>(b));
}
inline constexpr bool has_attribute(uint16_t mask, text_attribute attribute) {
  return (mask & static_cast<uint16_t>(attribute)) != 0;
}

/**
 * @brief Generate escape sequence for text attributes
 *
 * Combines multiple attributes into a single escape sequence.
 */
std::string attributes(text_attribute attr);

}  // namespace fkcpp::term

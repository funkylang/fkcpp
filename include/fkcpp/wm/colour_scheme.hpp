#pragma once

#include <cstdint>
#include <string>

namespace fkcpp::wm {

// A named colour scheme — TEDI's model (new_tedi/main.fky:423-437): the
// text and background colours every surface of the app inherits, selected
// from a list by index. The three predefined sets carry TEDI's exact
// values; user-defined sets append through the manager's API. The blue
// scheme is a reminiscence to Borland (white on the classic console blue)
// — dark for today's youth, light for the Mac generation, blue for the
// veterans (Michael, 2026-12-21).
//
// TEDI's sets also carry an attributes_table hook (per-set attribute
// overrides); it stays out of fkcpp v1 until a consumer needs it — the
// scheme is exactly the two colours plus the name for now.
struct colour_scheme {
  std::string name;
  uint32_t text_colour = 0x000000;        // BLACK — the light default
  uint32_t background_colour = 0xFFFFFF;  // WHITE
};

// The three predefined schemes, TEDI's order and values verbatim:
//   light — BLACK on WHITE   (TEDI's default selection)
//   dark  — 0xF0F0F0 on 0x201010 (near-white on a warm near-black)
//   blue  — WHITE on BLUE    (the Borland reminiscence)
inline const colour_scheme LIGHT_COLOUR_SCHEME{"light", 0x000000, 0xFFFFFF};
inline const colour_scheme DARK_COLOUR_SCHEME{"dark", 0xF0F0F0, 0x201010};
inline const colour_scheme BLUE_COLOUR_SCHEME{
    "blue", 0xFFFFFF, 0x0000FF};  // term::BLUE is 0x0000FF

}  // namespace fkcpp::wm

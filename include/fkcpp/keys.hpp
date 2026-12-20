#pragma once

#include <cstdint>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <fkcpp/io_object.hpp>  // for io::event base class

namespace fkcpp::term {

// Key codes are simple integers:
// - 0 to 0x10FFFF: Unicode code points (printable characters)
// - Above 0x10FFFF: symbolic keys (special keys, combinations)
//
// This makes comparisons direct and readable:
//   if (key == KC::ESCAPE) { ... }
//   if (key == 'a') { ... }

constexpr int UNICODE_MAX = 0x10FFFF;

namespace KC {
// Symbolic keys start above the Unicode range
enum Value : int {
  ESCAPE = UNICODE_MAX + 1,
  RETURN,
  BACKSPACE,
  TABULATOR,

  CURSOR_UP,
  CURSOR_DOWN,
  CURSOR_RIGHT,
  CURSOR_LEFT,

  HOME,
  END,
  PAGE_UP,
  PAGE_DOWN,
  INSERT,
  DELETE,

  F1,
  F2,
  F3,
  F4,
  F5,
  F6,
  F7,
  F8,
  F9,
  F10,
  F11,
  F12,

  SHIFT_TABULATOR,
  SHIFT_CURSOR_UP,
  SHIFT_CURSOR_DOWN,
  SHIFT_CURSOR_RIGHT,
  SHIFT_CURSOR_LEFT,
  SHIFT_HOME,
  SHIFT_END,
  SHIFT_PAGE_UP,
  SHIFT_PAGE_DOWN,
  SHIFT_INSERT,
  SHIFT_DELETE,
  SHIFT_F1,
  SHIFT_F2,
  SHIFT_F3,
  SHIFT_F4,
  SHIFT_F5,
  SHIFT_F6,
  SHIFT_F7,
  SHIFT_F8,
  SHIFT_F9,
  SHIFT_F10,
  SHIFT_F11,
  SHIFT_F12,

  ALT_SPACE,
  ALT_RETURN,
  ALT_BACKSPACE,
  ALT_CURSOR_UP,
  ALT_CURSOR_DOWN,
  ALT_CURSOR_RIGHT,
  ALT_CURSOR_LEFT,
  ALT_HOME,
  ALT_END,
  ALT_PAGE_UP,
  ALT_PAGE_DOWN,
  ALT_INSERT,
  ALT_DELETE,
  ALT_A,
  ALT_B,
  ALT_C,
  ALT_D,
  ALT_E,
  ALT_F,
  ALT_G,
  ALT_H,
  ALT_I,
  ALT_J,
  ALT_K,
  ALT_L,
  ALT_M,
  ALT_N,
  ALT_O,
  ALT_P,
  ALT_Q,
  ALT_R,
  ALT_S,
  ALT_T,
  ALT_U,
  ALT_V,
  ALT_W,
  ALT_X,
  ALT_Y,
  ALT_Z,
  ALT_F1,
  ALT_F2,
  ALT_F3,
  ALT_F4,
  ALT_F5,
  ALT_F6,
  ALT_F7,
  ALT_F8,
  ALT_F9,
  ALT_F10,
  ALT_F11,
  ALT_F12,

  CTRL_CURSOR_UP,
  CTRL_CURSOR_DOWN,
  CTRL_CURSOR_RIGHT,
  CTRL_CURSOR_LEFT,
  CTRL_HOME,
  CTRL_END,
  CTRL_PAGE_UP,
  CTRL_PAGE_DOWN,
  CTRL_BACKSPACE,
  CTRL_INSERT,
  CTRL_DELETE,
  CTRL_F1,
  CTRL_F2,
  CTRL_F3,
  CTRL_F4,
  CTRL_F5,
  CTRL_F6,
  CTRL_F7,
  CTRL_F8,
  CTRL_F9,
  CTRL_F10,
  CTRL_F11,
  CTRL_F12,

  CTRL_ALT_HOME,
  CTRL_ALT_END,
  CTRL_ALT_A,
  CTRL_ALT_B,
  CTRL_ALT_C,
  CTRL_ALT_D,
  CTRL_ALT_E,
  CTRL_ALT_F,
  CTRL_ALT_G,
  CTRL_ALT_H,
  CTRL_ALT_I,
  CTRL_ALT_J,
  CTRL_ALT_K,
  CTRL_ALT_L,
  CTRL_ALT_M,
  CTRL_ALT_N,
  CTRL_ALT_O,
  CTRL_ALT_P,
  CTRL_ALT_Q,
  CTRL_ALT_R,
  CTRL_ALT_S,
  CTRL_ALT_T,
  CTRL_ALT_U,
  CTRL_ALT_V,
  CTRL_ALT_W,
  CTRL_ALT_X,
  CTRL_ALT_Y,
  CTRL_ALT_Z,

  SHIFT_CTRL_CURSOR_UP,
  SHIFT_CTRL_CURSOR_DOWN,
  SHIFT_CTRL_CURSOR_RIGHT,
  SHIFT_CTRL_CURSOR_LEFT,
  SHIFT_CTRL_PAGE_UP,
  SHIFT_CTRL_PAGE_DOWN,
  SHIFT_CTRL_HOME,
  SHIFT_CTRL_END,

  CTRL_SPACE,
  CTRL_A,
  CTRL_B,
  CTRL_C,
  CTRL_D,
  CTRL_E,
  CTRL_F,
  CTRL_G,
  CTRL_J,
  CTRL_K,
  CTRL_L,
  CTRL_M,
  CTRL_N,
  CTRL_O,
  CTRL_P,
  CTRL_Q,
  CTRL_R,
  CTRL_S,
  CTRL_T,
  CTRL_U,
  CTRL_V,
  CTRL_W,
  CTRL_X,
  CTRL_Y,
  CTRL_Z,

  NEW_WINDOW_SIZE,  // carries width/height in separate fields
};
}  // namespace KC

// Key type alias for clarity
using Key = int;

// KeyEvent is a proper event that carries key information.
// It derives from io::event so it can flow through the event system,
// and contains the parsed key code plus optional window dimensions.
struct KeyEvent : io::event {
  Key code = 0;           // Unicode code point or symbolic key (KC::*)
  int window_width = 0;   // for NEW_WINDOW_SIZE events
  int window_height = 0;  // for NEW_WINDOW_SIZE events

  // Constructor that calls base class with this event's type
  KeyEvent() : io::event(io::key_event_type) {}

  explicit KeyEvent(Key k) : io::event(io::key_event_type), code(k) {}

  bool is_symbolic() const { return code > UNICODE_MAX; }
  bool is_printable() const { return code >= 0 && code <= UNICODE_MAX; }
};

// Mouse buttons as decoded from the terminal's reporting sequences. The
// wheel entries carry Funky's raw X10 wheel codes 64/65 (events.fky:52-55)
// in semantic form; create_key_events() promotes them to CURSOR_UP /
// CURSOR_DOWN KeyEvents exactly like Funky's event layer does, so plain
// editors scroll with the wheel without ever seeing a mouse event.
enum class mouse_button { left, middle, right, wheel_up, wheel_down };

// A decoded mouse-reporting sequence (Funky parity: keys.fky decodes
// `CSI < button;x;y M/m` in the SAME pure chunk parser as keys, and
// events.fky promotes the tuples to MOUSE_CLICK / MOUSE_RELEASE events).
// Coordinates are 1-based cell numbers exactly as the wire format delivers
// them — applications convert to their own geometry. SGR 1006 modifier bits
// (shift/alt/ctrl) ride in the raw button field; v1 decodes the button
// itself and ignores the modifiers (additive extension when a consumer
// needs shift-clicks). The concept doc's dragged/moved flags are deferred
// until the PTY probe pins how motion events actually arrive per mode.
struct MouseEvent : io::event {
  int x = 0;  // 1-based cell column
  int y = 0;  // 1-based cell row
  mouse_button button = mouse_button::left;
  bool released = false;  // 'm' final byte = release; 'M' = press/motion

  // Constructor that calls base class with this event's type
  MouseEvent() : io::event(io::mouse_event_type) {}
};

// Pure chunk parser: raw terminal bytes (UTF-8) -> symbolic keys and
// printable characters. Follows Funky's production-proven model (keys.fky
// extract_keys): each chunk is processed independently — NO persistent escape
// state anywhere (Michael's ruling 2026-12-19: the scanner state was the
// cause of the ESCAPE-detection failures; Funky's extract_keys is a pure
// function of its input) — every consumed character advances the scan
// position, a complete-but-unknown sequence is dropped whole, an incomplete
// sequence at the chunk end is dropped silently, and a bare ESC yields
// ESCAPE consuming just the ESC.
//
// The io-facing handler wrapping this for event dispatch is
// create_key_events() in key_scan.hpp.
std::vector<KeyEvent> extract_keys(const uint8_t* data, std::size_t length,
                                   char32_t backspace_character = 0x7F);

// Mixed input parser — the FULL decoder (Funky's single-pass model): keys
// AND mouse events from one scan, in stream order, so interleaved input
// keeps its sequence. Mouse sequences (`CSI < b;x;y M/m`) become
// MouseEvent; everything else behaves exactly as extract_keys. This is what
// create_key_events() dispatches; extract_keys remains the key-only view.
std::vector<std::unique_ptr<io::event>> extract_input_events(
    const uint8_t* data, std::size_t length,
    char32_t backspace_character = 0x7F);

}  // namespace fkcpp::term

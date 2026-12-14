#pragma once

#include <cstdint>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fkcpp::term {

// Symbolic key constants. These are non-printable keys and special
// combinations that a KeyScanner produces from raw terminal bytes, as distinct
// from ordinary printable characters (which carry the actual character).

enum class Key : unsigned short {
  NONE,

  ESCAPE,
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

  F1, F2, F3, F4, F5, F6,
  F7, F8, F9, F10, F11, F12,

  SHIFT_TABULATOR,
  SHIFT_CURSOR_UP, SHIFT_CURSOR_DOWN,
  SHIFT_CURSOR_RIGHT, SHIFT_CURSOR_LEFT,
  SHIFT_HOME, SHIFT_END,
  SHIFT_PAGE_UP, SHIFT_PAGE_DOWN,
  SHIFT_INSERT, SHIFT_DELETE,
  SHIFT_F1, SHIFT_F2, SHIFT_F3, SHIFT_F4,
  SHIFT_F5, SHIFT_F6, SHIFT_F7, SHIFT_F8,
  SHIFT_F9, SHIFT_F10, SHIFT_F11, SHIFT_F12,

  ALT_SPACE, ALT_RETURN, ALT_BACKSPACE,
  ALT_CURSOR_UP, ALT_CURSOR_DOWN,
  ALT_CURSOR_RIGHT, ALT_CURSOR_LEFT,
  ALT_HOME, ALT_END,
  ALT_PAGE_UP, ALT_PAGE_DOWN,
  ALT_INSERT, ALT_DELETE,
  ALT_A, ALT_B, ALT_C, ALT_D, ALT_E, ALT_F,
  ALT_G, ALT_H, ALT_I, ALT_J, ALT_K, ALT_L,
  ALT_M, ALT_N, ALT_O, ALT_P, ALT_Q, ALT_R,
  ALT_S, ALT_T, ALT_U, ALT_V, ALT_W, ALT_X,
  ALT_Y, ALT_Z,
  ALT_F1, ALT_F2, ALT_F3, ALT_F4,
  ALT_F5, ALT_F6, ALT_F7, ALT_F8,
  ALT_F9, ALT_F10, ALT_F11, ALT_F12,

  CTRL_CURSOR_UP, CTRL_CURSOR_DOWN,
  CTRL_CURSOR_RIGHT, CTRL_CURSOR_LEFT,
  CTRL_HOME, CTRL_END,
  CTRL_PAGE_UP, CTRL_PAGE_DOWN,
  CTRL_BACKSPACE, CTRL_INSERT, CTRL_DELETE,
  CTRL_F1, CTRL_F2, CTRL_F3, CTRL_F4,
  CTRL_F5, CTRL_F6, CTRL_F7, CTRL_F8,
  CTRL_F9, CTRL_F10, CTRL_F11, CTRL_F12,

  CTRL_ALT_HOME, CTRL_ALT_END,
  CTRL_ALT_A, CTRL_ALT_B, CTRL_ALT_C, CTRL_ALT_D,
  CTRL_ALT_E, CTRL_ALT_F, CTRL_ALT_G, CTRL_ALT_H,
  CTRL_ALT_I, CTRL_ALT_J, CTRL_ALT_K, CTRL_ALT_L,
  CTRL_ALT_M, CTRL_ALT_N, CTRL_ALT_O, CTRL_ALT_P,
  CTRL_ALT_Q, CTRL_ALT_R, CTRL_ALT_S, CTRL_ALT_T,
  CTRL_ALT_U, CTRL_ALT_V, CTRL_ALT_W, CTRL_ALT_X,
  CTRL_ALT_Y, CTRL_ALT_Z,

  SHIFT_CTRL_CURSOR_UP, SHIFT_CTRL_CURSOR_DOWN,
  SHIFT_CTRL_CURSOR_RIGHT, SHIFT_CTRL_CURSOR_LEFT,
  SHIFT_CTRL_PAGE_UP, SHIFT_CTRL_PAGE_DOWN,
  SHIFT_CTRL_HOME, SHIFT_CTRL_END,

  CTRL_SPACE,
  CTRL_A, CTRL_B, CTRL_C, CTRL_D, CTRL_E, CTRL_F,
  CTRL_G, CTRL_J, CTRL_K, CTRL_L, CTRL_M, CTRL_N,
  CTRL_O, CTRL_P, CTRL_Q, CTRL_R, CTRL_S, CTRL_T,
  CTRL_U, CTRL_V, CTRL_W, CTRL_X, CTRL_Y, CTRL_Z,

  NEW_WINDOW_SIZE,   // carries width/height (see KeyEvent)
  MOUSE_CLICK,
  MOUSE_RELEASE,
};

// A single parsed key event: either a symbolic Key or a printable character.
// Terminal I/O is UTF-8 at the byte level; once decoded by the scanner a
// printable key carries its code point.
struct KeyEvent {
  enum class Kind : unsigned char { Symbolic = 0, Printable } kind;
  Key symbolic_key = Key::NONE;
  char32_t character = 0;

  // Window geometry carried by NEW_WINDOW_SIZE events (width, height).
  int window_width = 0;
  int window_height = 0;

  KeyEvent() = default;

  static KeyEvent make_symbolic(Key key) {
    KeyEvent e;
    e.kind = Kind::Symbolic;
    e.symbolic_key = key;
    return e;
  }

  static KeyEvent make_printable(char32_t code_point) {
    KeyEvent e;
    e.kind = Kind::Printable;
    e.character = code_point;
    return e;
  }

  static KeyEvent make_window_size(int width, int height) {
    KeyEvent e;
    e.kind = Kind::Symbolic;
    e.symbolic_key = Key::NEW_WINDOW_SIZE;
    e.window_width = width;
    e.window_height = height;
    return e;
  }

  bool is_symbolic() const { return kind == Kind::Symbolic; }
  bool is_printable() const { return kind == Kind::Printable; }

  bool operator==(const KeyEvent& other) const {
    return kind == other.kind &&
           symbolic_key == other.symbolic_key &&
           character == other.character &&
           window_width == other.window_width &&
           window_height == other.window_height;
  }
};

// Converts raw terminal input bytes (UTF-8) into symbolic keys and printable
// characters. Maintains internal state so escape sequences fragmented across
// reads are reassembled correctly.

class KeyScanner {
 public:
  explicit KeyScanner(char32_t backspace_character = 0x7F);

  // Feed raw bytes from a terminal read(); returns the parsed keys/characters.
  std::vector<KeyEvent> feed(const uint8_t* data, std::size_t length);

 private:
  std::optional<KeyEvent> process_regular_char(char32_t code_point);
  std::optional<KeyEvent> process_esc_char(char32_t code_point);

  // Look up a complete CSI body; returns the key plus window dims for NEW_WINDOW_SIZE.
  Key resolve_csi_sequence(std::string_view seq_body,
                           int* out_width, int* out_height) const;

  char32_t backspace_character_;

  // Escape-sequence accumulation state.
  std::string escape_buffer_;
  bool expecting_escape_ = false;   // saw ESC, awaiting continuation
  bool in_csi_mode_ = false;        // saw '[' -> collecting CSI params
};

// Convenience: one-shot extraction from complete input (for testing).
std::vector<KeyEvent> extract_keys(
    const uint8_t* data, std::size_t length, char32_t backspace_character = 0x7F);

}  // namespace fkcpp::term

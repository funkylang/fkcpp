#include "fkcpp/keys.hpp"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

using namespace fkcpp::term;

// Convert a symbolic Key to its string representation for testing.
static std::string key_to_string(Key k) {
  switch (k) {
    case Key::NONE: return "NONE";
    case Key::ESCAPE: return "ESCAPE";
    case Key::RETURN: return "RETURN";
    case Key::BACKSPACE: return "BACKSPACE";
    case Key::TABULATOR: return "TABULATOR";

    case Key::CURSOR_UP: return "CURSOR_UP";
    case Key::CURSOR_DOWN: return "CURSOR_DOWN";
    case Key::CURSOR_RIGHT: return "CURSOR_RIGHT";
    case Key::CURSOR_LEFT: return "CURSOR_LEFT";

    case Key::HOME: return "HOME";
    case Key::END: return "END";
    case Key::PAGE_UP: return "PAGE_UP";
    case Key::PAGE_DOWN: return "PAGE_DOWN";
    case Key::INSERT: return "INSERT";
    case Key::DELETE: return "DELETE";

    case Key::F1: return "F1";
    case Key::F2: return "F2";
    case Key::F3: return "F3";
    case Key::F4: return "F4";
    case Key::F5: return "F5";
    case Key::F6: return "F6";
    case Key::F7: return "F7";
    case Key::F8: return "F8";
    case Key::F9: return "F9";
    case Key::F10: return "F10";
    case Key::F11: return "F11";
    case Key::F12: return "F12";

    case Key::SHIFT_TABULATOR: return "SHIFT_TABULATOR";
    case Key::SHIFT_CURSOR_UP: return "SHIFT_CURSOR_UP";
    case Key::SHIFT_CURSOR_DOWN: return "SHIFT_CURSOR_DOWN";
    case Key::SHIFT_CURSOR_RIGHT: return "SHIFT_CURSOR_RIGHT";
    case Key::SHIFT_CURSOR_LEFT: return "SHIFT_CURSOR_LEFT";
    case Key::SHIFT_HOME: return "SHIFT_HOME";
    case Key::SHIFT_END: return "SHIFT_END";
    case Key::SHIFT_PAGE_UP: return "SHIFT_PAGE_UP";
    case Key::SHIFT_PAGE_DOWN: return "SHIFT_PAGE_DOWN";
    case Key::SHIFT_INSERT: return "SHIFT_INSERT";
    case Key::SHIFT_DELETE: return "SHIFT_DELETE";
    case Key::SHIFT_F1: return "SHIFT_F1";
    case Key::SHIFT_F2: return "SHIFT_F2";
    case Key::SHIFT_F3: return "SHIFT_F3";
    case Key::SHIFT_F4: return "SHIFT_F4";
    case Key::SHIFT_F5: return "SHIFT_F5";
    case Key::SHIFT_F6: return "SHIFT_F6";
    case Key::SHIFT_F7: return "SHIFT_F7";
    case Key::SHIFT_F8: return "SHIFT_F8";
    case Key::SHIFT_F9: return "SHIFT_F9";
    case Key::SHIFT_F10: return "SHIFT_F10";
    case Key::SHIFT_F11: return "SHIFT_F11";
    case Key::SHIFT_F12: return "SHIFT_F12";

    case Key::ALT_SPACE: return "ALT_SPACE";
    case Key::ALT_RETURN: return "ALT_RETURN";
    case Key::ALT_BACKSPACE: return "ALT_BACKSPACE";
    case Key::ALT_CURSOR_UP: return "ALT_CURSOR_UP";
    case Key::ALT_CURSOR_DOWN: return "ALT_CURSOR_DOWN";
    case Key::ALT_CURSOR_RIGHT: return "ALT_CURSOR_RIGHT";
    case Key::ALT_CURSOR_LEFT: return "ALT_CURSOR_LEFT";
    case Key::ALT_HOME: return "ALT_HOME";
    case Key::ALT_END: return "ALT_END";
    case Key::ALT_PAGE_UP: return "ALT_PAGE_UP";
    case Key::ALT_PAGE_DOWN: return "ALT_PAGE_DOWN";
    case Key::ALT_INSERT: return "ALT_INSERT";
    case Key::ALT_DELETE: return "ALT_DELETE";
    case Key::ALT_A: return "ALT_A";
    case Key::ALT_B: return "ALT_B";
    case Key::ALT_C: return "ALT_C";
    case Key::ALT_D: return "ALT_D";
    case Key::ALT_E: return "ALT_E";
    case Key::ALT_F: return "ALT_F";
    case Key::ALT_G: return "ALT_G";
    case Key::ALT_H: return "ALT_H";
    case Key::ALT_I: return "ALT_I";
    case Key::ALT_J: return "ALT_J";
    case Key::ALT_K: return "ALT_K";
    case Key::ALT_L: return "ALT_L";
    case Key::ALT_M: return "ALT_M";
    case Key::ALT_N: return "ALT_N";
    case Key::ALT_O: return "ALT_O";
    case Key::ALT_P: return "ALT_P";
    case Key::ALT_Q: return "ALT_Q";
    case Key::ALT_R: return "ALT_R";
    case Key::ALT_S: return "ALT_S";
    case Key::ALT_T: return "ALT_T";
    case Key::ALT_U: return "ALT_U";
    case Key::ALT_V: return "ALT_V";
    case Key::ALT_W: return "ALT_W";
    case Key::ALT_X: return "ALT_X";
    case Key::ALT_Y: return "ALT_Y";
    case Key::ALT_Z: return "ALT_Z";
    case Key::ALT_F1: return "ALT_F1";
    case Key::ALT_F2: return "ALT_F2";
    case Key::ALT_F3: return "ALT_F3";
    case Key::ALT_F4: return "ALT_F4";
    case Key::ALT_F5: return "ALT_F5";
    case Key::ALT_F6: return "ALT_F6";
    case Key::ALT_F7: return "ALT_F7";
    case Key::ALT_F8: return "ALT_F8";
    case Key::ALT_F9: return "ALT_F9";
    case Key::ALT_F10: return "ALT_F10";
    case Key::ALT_F11: return "ALT_F11";
    case Key::ALT_F12: return "ALT_F12";

    case Key::CTRL_CURSOR_UP: return "CTRL_CURSOR_UP";
    case Key::CTRL_CURSOR_DOWN: return "CTRL_CURSOR_DOWN";
    case Key::CTRL_CURSOR_RIGHT: return "CTRL_CURSOR_RIGHT";
    case Key::CTRL_CURSOR_LEFT: return "CTRL_CURSOR_LEFT";
    case Key::CTRL_HOME: return "CTRL_HOME";
    case Key::CTRL_END: return "CTRL_END";
    case Key::CTRL_PAGE_UP: return "CTRL_PAGE_UP";
    case Key::CTRL_PAGE_DOWN: return "CTRL_PAGE_DOWN";
    case Key::CTRL_BACKSPACE: return "CTRL_BACKSPACE";
    case Key::CTRL_INSERT: return "CTRL_INSERT";
    case Key::CTRL_DELETE: return "CTRL_DELETE";
    case Key::CTRL_F1: return "CTRL_F1";
    case Key::CTRL_F2: return "CTRL_F2";
    case Key::CTRL_F3: return "CTRL_F3";
    case Key::CTRL_F4: return "CTRL_F4";
    case Key::CTRL_F5: return "CTRL_F5";
    case Key::CTRL_F6: return "CTRL_F6";
    case Key::CTRL_F7: return "CTRL_F7";
    case Key::CTRL_F8: return "CTRL_F8";
    case Key::CTRL_F9: return "CTRL_F9";
    case Key::CTRL_F10: return "CTRL_F10";
    case Key::CTRL_F11: return "CTRL_F11";
    case Key::CTRL_F12: return "CTRL_F12";

    case Key::CTRL_ALT_HOME: return "CTRL_ALT_HOME";
    case Key::CTRL_ALT_END: return "CTRL_ALT_END";
    case Key::CTRL_ALT_A: return "CTRL_ALT_A";
    case Key::CTRL_ALT_B: return "CTRL_ALT_B";
    case Key::CTRL_ALT_C: return "CTRL_ALT_C";
    case Key::CTRL_ALT_D: return "CTRL_ALT_D";
    case Key::CTRL_ALT_E: return "CTRL_ALT_E";
    case Key::CTRL_ALT_F: return "CTRL_ALT_F";
    case Key::CTRL_ALT_G: return "CTRL_ALT_G";
    case Key::CTRL_ALT_H: return "CTRL_ALT_H";
    case Key::CTRL_ALT_I: return "CTRL_ALT_I";
    case Key::CTRL_ALT_J: return "CTRL_ALT_J";
    case Key::CTRL_ALT_K: return "CTRL_ALT_K";
    case Key::CTRL_ALT_L: return "CTRL_ALT_L";
    case Key::CTRL_ALT_M: return "CTRL_ALT_M";
    case Key::CTRL_ALT_N: return "CTRL_ALT_N";
    case Key::CTRL_ALT_O: return "CTRL_ALT_O";
    case Key::CTRL_ALT_P: return "CTRL_ALT_P";
    case Key::CTRL_ALT_Q: return "CTRL_ALT_Q";
    case Key::CTRL_ALT_R: return "CTRL_ALT_R";
    case Key::CTRL_ALT_S: return "CTRL_ALT_S";
    case Key::CTRL_ALT_T: return "CTRL_ALT_T";
    case Key::CTRL_ALT_U: return "CTRL_ALT_U";
    case Key::CTRL_ALT_V: return "CTRL_ALT_V";
    case Key::CTRL_ALT_W: return "CTRL_ALT_W";
    case Key::CTRL_ALT_X: return "CTRL_ALT_X";
    case Key::CTRL_ALT_Y: return "CTRL_ALT_Y";
    case Key::CTRL_ALT_Z: return "CTRL_ALT_Z";

    case Key::SHIFT_CTRL_CURSOR_UP: return "SHIFT_CTRL_CURSOR_UP";
    case Key::SHIFT_CTRL_CURSOR_DOWN: return "SHIFT_CTRL_CURSOR_DOWN";
    case Key::SHIFT_CTRL_CURSOR_RIGHT: return "SHIFT_CTRL_CURSOR_RIGHT";
    case Key::SHIFT_CTRL_CURSOR_LEFT: return "SHIFT_CTRL_CURSOR_LEFT";
    case Key::SHIFT_CTRL_PAGE_UP: return "SHIFT_CTRL_PAGE_UP";
    case Key::SHIFT_CTRL_PAGE_DOWN: return "SHIFT_CTRL_PAGE_DOWN";
    case Key::SHIFT_CTRL_HOME: return "SHIFT_CTRL_HOME";
    case Key::SHIFT_CTRL_END: return "SHIFT_CTRL_END";

    case Key::CTRL_SPACE: return "CTRL_SPACE";
    case Key::CTRL_A: return "CTRL_A";
    case Key::CTRL_B: return "CTRL_B";
    case Key::CTRL_C: return "CTRL_C";
    case Key::CTRL_D: return "CTRL_D";
    case Key::CTRL_E: return "CTRL_E";
    case Key::CTRL_F: return "CTRL_F";
    case Key::CTRL_G: return "CTRL_G";
    case Key::CTRL_J: return "CTRL_J";
    case Key::CTRL_K: return "CTRL_K";
    case Key::CTRL_L: return "CTRL_L";
    case Key::CTRL_M: return "CTRL_M";
    case Key::CTRL_N: return "CTRL_N";
    case Key::CTRL_O: return "CTRL_O";
    case Key::CTRL_P: return "CTRL_P";
    case Key::CTRL_Q: return "CTRL_Q";
    case Key::CTRL_R: return "CTRL_R";
    case Key::CTRL_S: return "CTRL_S";
    case Key::CTRL_T: return "CTRL_T";
    case Key::CTRL_U: return "CTRL_U";
    case Key::CTRL_V: return "CTRL_V";
    case Key::CTRL_W: return "CTRL_W";
    case Key::CTRL_X: return "CTRL_X";
    case Key::CTRL_Y: return "CTRL_Y";
    case Key::CTRL_Z: return "CTRL_Z";

    case Key::NEW_WINDOW_SIZE: return "@NEW_WINDOW_SIZE";
    case Key::MOUSE_CLICK: return "MOUSE_CLICK";
    case Key::MOUSE_RELEASE: return "MOUSE_RELEASE";
  }
  return "UNKNOWN";
}

// Join a vector of strings with a delimiter.
static std::string join(const std::vector<std::string>& parts, const char* delim) {
  std::string result;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i > 0) result += delim;
    result += parts[i];
  }
  return result;
}

// Main test harness: reads length-prefixed chunks from stdin, outputs events.
int main() {
  std::ifstream in("/dev/stdin", std::ios::binary);
  if (!in) return 1;

  std::string input((std::istreambuf_iterator<char>(in)), {});
  size_t offset = 0;

  while (offset + 4 <= input.size()) {
    uint32_t length = (uint8_t)input[offset] |
                     ((uint8_t)input[offset+1] << 8) |
                     ((uint8_t)input[offset+2] << 16) |
                     ((uint8_t)input[offset+3] << 24);
    offset += 4;

    if (offset + length > input.size()) break;

    const auto* data = reinterpret_cast<const uint8_t*>(input.data() + offset);
    offset += length;

    KeyScanner scanner;
    std::vector<std::string> events;

    auto keys = scanner.feed(data, length);
    for (const auto& evt : keys) {
      if (evt.kind == KeyEvent::Kind::Symbolic) {
        events.push_back(key_to_string(evt.symbolic_key));
      } else if (evt.is_printable()) {
        events.push_back("CHAR:" + std::to_string(evt.character));
      }
    }

    printf("%s\n", (events.empty() ? "NONE" : join(events, ",")).c_str());
  }
  
  return 0;
}


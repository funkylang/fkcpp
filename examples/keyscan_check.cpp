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
    case KC::ESCAPE:
      return "ESCAPE";
    case KC::RETURN:
      return "RETURN";
    case KC::BACKSPACE:
      return "BACKSPACE";
    case KC::TABULATOR:
      return "TABULATOR";

    case KC::CURSOR_UP:
      return "CURSOR_UP";
    case KC::CURSOR_DOWN:
      return "CURSOR_DOWN";
    case KC::CURSOR_RIGHT:
      return "CURSOR_RIGHT";
    case KC::CURSOR_LEFT:
      return "CURSOR_LEFT";

    case KC::HOME:
      return "HOME";
    case KC::END:
      return "END";
    case KC::PAGE_UP:
      return "PAGE_UP";
    case KC::PAGE_DOWN:
      return "PAGE_DOWN";
    case KC::INSERT:
      return "INSERT";
    case KC::DELETE:
      return "DELETE";

    case KC::F1:
      return "F1";
    case KC::F2:
      return "F2";
    case KC::F3:
      return "F3";
    case KC::F4:
      return "F4";
    case KC::F5:
      return "F5";
    case KC::F6:
      return "F6";
    case KC::F7:
      return "F7";
    case KC::F8:
      return "F8";
    case KC::F9:
      return "F9";
    case KC::F10:
      return "F10";
    case KC::F11:
      return "F11";
    case KC::F12:
      return "F12";

    case KC::SHIFT_TABULATOR:
      return "SHIFT_TABULATOR";
    case KC::SHIFT_CURSOR_UP:
      return "SHIFT_CURSOR_UP";
    case KC::SHIFT_CURSOR_DOWN:
      return "SHIFT_CURSOR_DOWN";
    case KC::SHIFT_CURSOR_RIGHT:
      return "SHIFT_CURSOR_RIGHT";
    case KC::SHIFT_CURSOR_LEFT:
      return "SHIFT_CURSOR_LEFT";
    case KC::SHIFT_HOME:
      return "SHIFT_HOME";
    case KC::SHIFT_END:
      return "SHIFT_END";
    case KC::SHIFT_PAGE_UP:
      return "SHIFT_PAGE_UP";
    case KC::SHIFT_PAGE_DOWN:
      return "SHIFT_PAGE_DOWN";
    case KC::SHIFT_INSERT:
      return "SHIFT_INSERT";
    case KC::SHIFT_DELETE:
      return "SHIFT_DELETE";
    case KC::SHIFT_F1:
      return "SHIFT_F1";
    case KC::SHIFT_F2:
      return "SHIFT_F2";
    case KC::SHIFT_F3:
      return "SHIFT_F3";
    case KC::SHIFT_F4:
      return "SHIFT_F4";
    case KC::SHIFT_F5:
      return "SHIFT_F5";
    case KC::SHIFT_F6:
      return "SHIFT_F6";
    case KC::SHIFT_F7:
      return "SHIFT_F7";
    case KC::SHIFT_F8:
      return "SHIFT_F8";
    case KC::SHIFT_F9:
      return "SHIFT_F9";
    case KC::SHIFT_F10:
      return "SHIFT_F10";
    case KC::SHIFT_F11:
      return "SHIFT_F11";
    case KC::SHIFT_F12:
      return "SHIFT_F12";

    case KC::ALT_SPACE:
      return "ALT_SPACE";
    case KC::ALT_RETURN:
      return "ALT_RETURN";
    case KC::ALT_BACKSPACE:
      return "ALT_BACKSPACE";
    case KC::ALT_CURSOR_UP:
      return "ALT_CURSOR_UP";
    case KC::ALT_CURSOR_DOWN:
      return "ALT_CURSOR_DOWN";
    case KC::ALT_CURSOR_RIGHT:
      return "ALT_CURSOR_RIGHT";
    case KC::ALT_CURSOR_LEFT:
      return "ALT_CURSOR_LEFT";
    case KC::ALT_HOME:
      return "ALT_HOME";
    case KC::ALT_END:
      return "ALT_END";
    case KC::ALT_PAGE_UP:
      return "ALT_PAGE_UP";
    case KC::ALT_PAGE_DOWN:
      return "ALT_PAGE_DOWN";
    case KC::ALT_INSERT:
      return "ALT_INSERT";
    case KC::ALT_DELETE:
      return "ALT_DELETE";
    case KC::ALT_A:
      return "ALT_A";
    case KC::ALT_B:
      return "ALT_B";
    case KC::ALT_C:
      return "ALT_C";
    case KC::ALT_D:
      return "ALT_D";
    case KC::ALT_E:
      return "ALT_E";
    case KC::ALT_F:
      return "ALT_F";
    case KC::ALT_G:
      return "ALT_G";
    case KC::ALT_H:
      return "ALT_H";
    case KC::ALT_I:
      return "ALT_I";
    case KC::ALT_J:
      return "ALT_J";
    case KC::ALT_K:
      return "ALT_K";
    case KC::ALT_L:
      return "ALT_L";
    case KC::ALT_M:
      return "ALT_M";
    case KC::ALT_N:
      return "ALT_N";
    case KC::ALT_O:
      return "ALT_O";
    case KC::ALT_P:
      return "ALT_P";
    case KC::ALT_Q:
      return "ALT_Q";
    case KC::ALT_R:
      return "ALT_R";
    case KC::ALT_S:
      return "ALT_S";
    case KC::ALT_T:
      return "ALT_T";
    case KC::ALT_U:
      return "ALT_U";
    case KC::ALT_V:
      return "ALT_V";
    case KC::ALT_W:
      return "ALT_W";
    case KC::ALT_X:
      return "ALT_X";
    case KC::ALT_Y:
      return "ALT_Y";
    case KC::ALT_Z:
      return "ALT_Z";
    case KC::ALT_F1:
      return "ALT_F1";
    case KC::ALT_F2:
      return "ALT_F2";
    case KC::ALT_F3:
      return "ALT_F3";
    case KC::ALT_F4:
      return "ALT_F4";
    case KC::ALT_F5:
      return "ALT_F5";
    case KC::ALT_F6:
      return "ALT_F6";
    case KC::ALT_F7:
      return "ALT_F7";
    case KC::ALT_F8:
      return "ALT_F8";
    case KC::ALT_F9:
      return "ALT_F9";
    case KC::ALT_F10:
      return "ALT_F10";
    case KC::ALT_F11:
      return "ALT_F11";
    case KC::ALT_F12:
      return "ALT_F12";

    case KC::CTRL_CURSOR_UP:
      return "CTRL_CURSOR_UP";
    case KC::CTRL_CURSOR_DOWN:
      return "CTRL_CURSOR_DOWN";
    case KC::CTRL_CURSOR_RIGHT:
      return "CTRL_CURSOR_RIGHT";
    case KC::CTRL_CURSOR_LEFT:
      return "CTRL_CURSOR_LEFT";
    case KC::CTRL_HOME:
      return "CTRL_HOME";
    case KC::CTRL_END:
      return "CTRL_END";
    case KC::CTRL_PAGE_UP:
      return "CTRL_PAGE_UP";
    case KC::CTRL_PAGE_DOWN:
      return "CTRL_PAGE_DOWN";
    case KC::CTRL_BACKSPACE:
      return "CTRL_BACKSPACE";
    case KC::CTRL_INSERT:
      return "CTRL_INSERT";
    case KC::CTRL_DELETE:
      return "CTRL_DELETE";
    case KC::CTRL_F1:
      return "CTRL_F1";
    case KC::CTRL_F2:
      return "CTRL_F2";
    case KC::CTRL_F3:
      return "CTRL_F3";
    case KC::CTRL_F4:
      return "CTRL_F4";
    case KC::CTRL_F5:
      return "CTRL_F5";
    case KC::CTRL_F6:
      return "CTRL_F6";
    case KC::CTRL_F7:
      return "CTRL_F7";
    case KC::CTRL_F8:
      return "CTRL_F8";
    case KC::CTRL_F9:
      return "CTRL_F9";
    case KC::CTRL_F10:
      return "CTRL_F10";
    case KC::CTRL_F11:
      return "CTRL_F11";
    case KC::CTRL_F12:
      return "CTRL_F12";

    case KC::CTRL_ALT_HOME:
      return "CTRL_ALT_HOME";
    case KC::CTRL_ALT_END:
      return "CTRL_ALT_END";
    case KC::CTRL_ALT_A:
      return "CTRL_ALT_A";
    case KC::CTRL_ALT_B:
      return "CTRL_ALT_B";
    case KC::CTRL_ALT_C:
      return "CTRL_ALT_C";
    case KC::CTRL_ALT_D:
      return "CTRL_ALT_D";
    case KC::CTRL_ALT_E:
      return "CTRL_ALT_E";
    case KC::CTRL_ALT_F:
      return "CTRL_ALT_F";
    case KC::CTRL_ALT_G:
      return "CTRL_ALT_G";
    case KC::CTRL_ALT_H:
      return "CTRL_ALT_H";
    case KC::CTRL_ALT_I:
      return "CTRL_ALT_I";
    case KC::CTRL_ALT_J:
      return "CTRL_ALT_J";
    case KC::CTRL_ALT_K:
      return "CTRL_ALT_K";
    case KC::CTRL_ALT_L:
      return "CTRL_ALT_L";
    case KC::CTRL_ALT_M:
      return "CTRL_ALT_M";
    case KC::CTRL_ALT_N:
      return "CTRL_ALT_N";
    case KC::CTRL_ALT_O:
      return "CTRL_ALT_O";
    case KC::CTRL_ALT_P:
      return "CTRL_ALT_P";
    case KC::CTRL_ALT_Q:
      return "CTRL_ALT_Q";
    case KC::CTRL_ALT_R:
      return "CTRL_ALT_R";
    case KC::CTRL_ALT_S:
      return "CTRL_ALT_S";
    case KC::CTRL_ALT_T:
      return "CTRL_ALT_T";
    case KC::CTRL_ALT_U:
      return "CTRL_ALT_U";
    case KC::CTRL_ALT_V:
      return "CTRL_ALT_V";
    case KC::CTRL_ALT_W:
      return "CTRL_ALT_W";
    case KC::CTRL_ALT_X:
      return "CTRL_ALT_X";
    case KC::CTRL_ALT_Y:
      return "CTRL_ALT_Y";
    case KC::CTRL_ALT_Z:
      return "CTRL_ALT_Z";

    case KC::SHIFT_CTRL_CURSOR_UP:
      return "SHIFT_CTRL_CURSOR_UP";
    case KC::SHIFT_CTRL_CURSOR_DOWN:
      return "SHIFT_CTRL_CURSOR_DOWN";
    case KC::SHIFT_CTRL_CURSOR_RIGHT:
      return "SHIFT_CTRL_CURSOR_RIGHT";
    case KC::SHIFT_CTRL_CURSOR_LEFT:
      return "SHIFT_CTRL_CURSOR_LEFT";
    case KC::SHIFT_CTRL_PAGE_UP:
      return "SHIFT_CTRL_PAGE_UP";
    case KC::SHIFT_CTRL_PAGE_DOWN:
      return "SHIFT_CTRL_PAGE_DOWN";
    case KC::SHIFT_CTRL_HOME:
      return "SHIFT_CTRL_HOME";
    case KC::SHIFT_CTRL_END:
      return "SHIFT_CTRL_END";

    case KC::CTRL_SPACE:
      return "CTRL_SPACE";
    case KC::CTRL_A:
      return "CTRL_A";
    case KC::CTRL_B:
      return "CTRL_B";
    case KC::CTRL_C:
      return "CTRL_C";
    case KC::CTRL_D:
      return "CTRL_D";
    case KC::CTRL_E:
      return "CTRL_E";
    case KC::CTRL_F:
      return "CTRL_F";
    case KC::CTRL_G:
      return "CTRL_G";
    case KC::CTRL_J:
      return "CTRL_J";
    case KC::CTRL_K:
      return "CTRL_K";
    case KC::CTRL_L:
      return "CTRL_L";
    case KC::CTRL_M:
      return "CTRL_M";
    case KC::CTRL_N:
      return "CTRL_N";
    case KC::CTRL_O:
      return "CTRL_O";
    case KC::CTRL_P:
      return "CTRL_P";
    case KC::CTRL_Q:
      return "CTRL_Q";
    case KC::CTRL_R:
      return "CTRL_R";
    case KC::CTRL_S:
      return "CTRL_S";
    case KC::CTRL_T:
      return "CTRL_T";
    case KC::CTRL_U:
      return "CTRL_U";
    case KC::CTRL_V:
      return "CTRL_V";
    case KC::CTRL_W:
      return "CTRL_W";
    case KC::CTRL_X:
      return "CTRL_X";
    case KC::CTRL_Y:
      return "CTRL_Y";
    case KC::CTRL_Z:
      return "CTRL_Z";

    case KC::NEW_WINDOW_SIZE:
      return "@NEW_WINDOW_SIZE";
    case KC::MOUSE_CLICK:
      return "MOUSE_CLICK";
    case KC::MOUSE_RELEASE:
      return "MOUSE_RELEASE";
  }
  return "UNKNOWN";
}

// Join a vector of strings with a delimiter.
static std::string join(const std::vector<std::string>& parts,
                        const char* delim) {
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
    uint32_t length =
        (uint8_t)input[offset] | ((uint8_t)input[offset + 1] << 8) |
        ((uint8_t)input[offset + 2] << 16) | ((uint8_t)input[offset + 3] << 24);
    offset += 4;

    if (offset + length > input.size()) break;

    const auto* data = reinterpret_cast<const uint8_t*>(input.data() + offset);
    offset += length;

    std::vector<std::string> events;

    // Pure chunk parser directly (the library's KeyScanner is internal).
    auto keys = extract_keys(data, length);
    for (const auto& evt : keys) {
      if (evt.is_symbolic()) {
        events.push_back(key_to_string(evt.code));
      } else if (evt.is_printable()) {
        events.push_back("CHAR:" + std::to_string(evt.code));
      }
    }

    printf("%s\n", (events.empty() ? "NONE" : join(events, ",")).c_str());
  }

  return 0;
}

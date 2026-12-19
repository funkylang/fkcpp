// Differential test: read key operations from stdin, apply to editor, emit
// state after each step for Python-side comparison with pyterm's reference.
//
// Protocol (one op per line on stdin):
//   W <width>                set_max_width
//   C <codepoint_hex>        insert_char
//   N                        insert_newline (RETURN)
//   B                        backspace (delete_left)
//   D                        delete_right
//   L                        cursor_left
//   R                        cursor_right
//   U                        cursor_up
//   K                        cursor_down
//   H                        HOME
//   E                        END
//   CB                       ctrl-backspace (delete_to_line_start)
//   CD                       ctrl-delete (delete_to_line_end)
//   CK                       ctrl-k (delete_line)
//   S                        set_text <u32text as \xXXXX escapes> (on next
//   line)
//
// After each op, emit:
//   STEP <n>
//   TEXT <escaped_u32string>
//   CURSOR <x> <y>
//   LINE <escaped> <0|1 continuation>
//   ...
//   END

#include "fkcpp/editor.hpp"
#include "fkcpp/keys.hpp"
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <cstdio>

using namespace fkcpp::term;

// Feed one key event to the editor — handle_key takes a pointer (the event
// system's dispatch shape), so scripted operations need a named object.
static void press(WordWrapEditor& editor, const KeyEvent& key) {
  editor.handle_key(&key);
}

static std::string esc(const std::u32string& s) {
  std::string out;
  for (char32_t c : s) {
    if (c >= 0x20 && c <= 0x7E && c != '\\') {
      if (c == ' ')
        out += "_";  // space marker for readability in TEXT/CURSOR lines
      else
        out += (char)c;
    } else {
      char buf[16];
      std::snprintf(buf, sizeof(buf), "\\x%04X", (unsigned int)c);
      out += buf;
    }
  }
  return out;
}

static std::u32string unesc(const std::string& s) {
  std::u32string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 5 < s.size() && s[i + 1] == 'x') {
      char hex[5] = {s[i + 2], s[i + 3], s[i + 4], s[i + 5], 0};
      out += std::strtol(hex, nullptr, 16);
      i += 5;
    } else if (s[i] == '_') {
      out += U' ';
    } else {
      out += s[i];
    }
  }
  return out;
}

int main(int argc, char** argv) {
  int width = 40;
  if (argc > 1) width = std::atoi(argv[1]);
  WordWrapEditor editor(width);

  std::string line;
  int step = 0;
  while (std::getline(std::cin, line)) {
    if (line.empty()) continue;
    char op = line[0];
    std::string arg = (line.size() > 2) ? line.substr(2) : "";

    switch (op) {
      case 'W':
        editor.set_max_width(std::atoi(arg.c_str()));
        break;
      case 'C':
        press(editor,
              KeyEvent((char32_t)std::strtol(arg.c_str(), nullptr, 16)));
        break;
      case 'N':
        press(editor, KeyEvent(KC::RETURN));
        break;
      case 'B':
        press(editor, KeyEvent(KC::BACKSPACE));
        break;
      case 'D':
        press(editor, KeyEvent(KC::DELETE));
        break;
      case 'L':
        press(editor, KeyEvent(KC::CURSOR_LEFT));
        break;
      case 'R':
        press(editor, KeyEvent(KC::CURSOR_RIGHT));
        break;
      case 'U':
        press(editor, KeyEvent(KC::CURSOR_UP));
        break;
      case 'K':
        press(editor, KeyEvent(KC::CURSOR_DOWN));
        break;
      case 'H':
        press(editor, KeyEvent(KC::HOME));
        break;
      case 'E':
        press(editor, KeyEvent(KC::END));
        break;
      case 'S': {
        std::string next_line;
        if (std::getline(std::cin, next_line)) {
          editor.set_text(unesc(next_line));
        }
        break;
      }
      case 'X': {  // ctrl bindings by second char
        char b = line[1];
        switch (b) {
          case 'B':
            press(editor, KeyEvent(KC::CTRL_BACKSPACE));
            break;
          case 'D':
            press(editor, KeyEvent(KC::CTRL_DELETE));
            break;
          case 'K':
            press(editor, KeyEvent(KC::CTRL_K));
            break;
        }
        break;
      }
      default:
        continue;
    }

    step++;
    std::printf("STEP %d\n", step);
    std::printf("TEXT %s\n", esc(editor.text()).c_str());
    std::printf("CURSOR %d %d\n", editor.cursor_column, editor.cursor_line);
    const auto& lines = editor.lines();
    for (size_t i = 0; i < lines.size(); ++i) {
      std::printf("LINE %s %d\n", esc(lines[i].text).c_str(),
                  (int)lines[i].is_continuation_line);
    }
    std::printf("END\n");
    std::fflush(stdout);
  }
  return 0;
}

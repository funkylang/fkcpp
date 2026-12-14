// Minimal interactive editor: type characters, backspace, ESC to quit.
// Exercises fkcpp-io (raw mode, events) and fkcpp-term (KeyScanner, cursor).
#include <fkcpp/io_object.hpp>
#include <fkcpp/keys.hpp>
#include <fkcpp/terminal.hpp>
#include <fkcpp/unicode.hpp>
#include <string>
#include <cstdlib> // EXIT_SUCCESS, EXIT_FAILURE

using namespace fkcpp;

int main() {
  // Create terminal explicitly and register with io
  term::Terminal screen;
  screen.register_with_io();
  if (!screen.enter_raw_mode()) {
    // Not a terminal; nothing to test.
    io::exit(EXIT_FAILURE);
  }
  io::start_reading(0);   // stdin

  term::KeyScanner scanner;
  std::u32string text;
  int cursor_col = 0;     // visual column (cells) of the cursor

  auto render_frame = [&]() -> std::string {
    std::string out;
    out += "\x1b[2J\x1b[H";   // clear screen, cursor home
    out += "Ctrl+Q to quit. Type below:\n";

    // Line 3: the text.
    out += "\x1b[3;1H";
    for (char32_t cp : text) {
      std::string utf8;
      unicode::encode(utf8, cp);
      out += utf8;
    }
    out += "\x1b[K";   // clear rest of line

    // Native cursor position.
    out += "\x1b[3;" + std::to_string(cursor_col + 1) + "H";
    out += "\x1b[?25h";   // show cursor
    return out;
  };

  io::write(render_frame());
  io::get_events(0.05);   // flush initial frame

  bool running = true;
  while (running) {
    auto events = io::get_events(0.1);
    for (const auto& ev : events) {
      if (ev.type != io::EventType::READ || ev.fd != 0) continue;

      const uint8_t* data = reinterpret_cast<const uint8_t*>(ev.data.data());
      auto keys = scanner.feed(data, ev.data.size());
      bool changed = false;

      for (const auto& key : keys) {
        if (key.kind == term::KeyEvent::Kind::Symbolic) {
          if (key.symbolic_key == term::Key::CTRL_Q ||
              key.symbolic_key == term::Key::ESCAPE) {
            running = false;
            break;
          }
          if (key.symbolic_key == term::Key::BACKSPACE ||
              key.symbolic_key == term::Key::CTRL_BACKSPACE) {
            if (!text.empty()) {
              int w = unicode::char_width(text.back());
              text.pop_back();
              cursor_col = std::max(0, cursor_col - w);
            }
            changed = true;
          }
        } else if (key.is_printable()) {
          text.push_back(key.character);
          cursor_col += unicode::char_width(key.character);
          changed = true;
        }
      }

      if (changed && running) {
        io::write(render_frame());
      }
    }
  }

  screen.exit_raw_mode();
  io::exit(EXIT_SUCCESS);
}

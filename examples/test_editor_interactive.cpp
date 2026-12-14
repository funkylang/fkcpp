// Interactive test editor built on fkcpp's Terminal + EditWindow widgets.
//
// The screen and the editable region are both widgets: Terminal owns device
// state; EditWindow owns its document, word wrap, cursor,
// and does flicker-free per-row re-rendering. No manual escape sequences.
//
// Key bindings (handled inside WordWrapEditor via handle_key):
//   Letters / numbers / punctuation - Insert character
//   Backspace                       - Delete character to left
//   RETURN                          - Insert newline
//   Arrow keys                      - Move cursor
//
// Exit with Ctrl+Q or ESC.
#include <fkcpp/edit_window.hpp>
#include <fkcpp/io_object.hpp>
#include <fkcpp/keys.hpp>
#include <fkcpp/terminal.hpp>
#include <fkcpp/unicode.hpp>

#include <string>
#include <cstdlib> // EXIT_SUCCESS, EXIT_FAILURE

using namespace fkcpp;

// Encode a code-point string to UTF-8 for stdout.
static std::string to_utf8(const std::u32string& text) {
  std::string out;
  for (char32_t cp : text) {
    unicode::encode(out, cp);
  }
  return out;
}

int main() {
  // Terminal owns raw mode and restores the shell via io resource cleanup.
  term::Terminal screen;
  screen.register_with_io();
  if (!screen.enter_raw_mode()) {
    io::log("Cannot enter raw mode");
    io::exit(EXIT_FAILURE);
  }

  io::start_reading(posix::stdin_fd);   // stdin

  // Editable band grows downward from row 2; row 1 holds the title.
  term::EditWindow editor(&screen, screen.height(),
                          screen.height() - 1,
                          term::EditWindow::GrowDirection::Down);

  term::KeyScanner scanner;

  // Initial frame: title, then an empty editor ready for input.
  screen.clear_screen();
  screen.put("fkcpp editor — Ctrl+Q or ESC to quit", 1, 1);
  editor.render();
  editor.focus();   // show the native cursor in the edit area

  bool running = true;

  // Register handler for stdin events using type_id switch (TEDI pattern)
  io::register_handler(posix::stdin_fd, [&](const io::event& ev) {
    switch (ev.type_id) {
      case io::read_event_type_id: {
        const auto* read = static_cast<const io::read_event*>(&ev);
        if (read->fd != posix::stdin_fd) break;

        const uint8_t* data = reinterpret_cast<const uint8_t*>(read->data.data());
        for (const auto& key : scanner.feed(data, read->data.size())) {
          if (key.kind == term::KeyEvent::Kind::Symbolic) {
            if (key.symbolic_key == term::Key::ESCAPE ||
                key.symbolic_key == term::Key::CTRL_Q) {
              running = false;
              break;
            }
          }
          editor.handle_key(key);   // re-renders on change
        }
        break;
      }
      default:
        break;  // Ignore other event types
    }
  });

  // Simple main loop - just handle events (TEDI pattern)
  while (running) {
    io::handle_events();
  }

  editor.blur();   // hide the cursor before printing to stdout

  std::string result = to_utf8(editor.text());
  io::write("\n=== Editor closed ===\n");
  io::write("Final text: " + result);
  io::write("\nCharacters: ");
  io::write(std::to_string(editor.text().size()));
  io::write("\n");

  // Flush remaining output before exit
  io::get_events(0.1);

  io::exit(EXIT_SUCCESS);
}

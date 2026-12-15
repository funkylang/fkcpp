// Interactive test editor built on fkcpp's Terminal + EditWindow widgets.
//
// The screen and the editable region are both widgets: Terminal owns device
// state; EditWindow owns its document, word wrap, cursor,
// and does flicker-free per-row re-rendering. No manual escape sequences.
//
// Key input follows the Funky handler pattern: Terminal::enable_key_scanning()
// registers a library-level READ transform that decodes bytes into key_events;
// this application only ever sees key_events - no raw-byte parsing here.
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

  // Library-level key decoding: the Terminal registers a read_event
  // transform that returns key_events (Funky pattern). The application
  // handler below only ever sees key_events - no raw bytes here.
  screen.enable_key_scanning();

  // Editable band grows downward from row 2; row 1 holds the title.
  term::EditWindow editor(&screen, screen.height(),
                          screen.height() - 1,
                          term::EditWindow::GrowDirection::Down);

  // Initial frame: title, then an empty editor ready for input.
  screen.clear_screen();
  screen.put("fkcpp editor - Ctrl+Q or ESC to quit", 1, 1);
  editor.render();
  editor.focus();   // show the native cursor in the edit area

  bool running = true;

  // The application handler: type-filtered to key_event - no dynamic_cast,
  // no raw-byte parsing (TEDI + Funky patterns).
  io::register_handler(posix::stdin_fd, io::key_event_type_id,
      [&editor, &running](const io::event& ev) -> std::vector<std::unique_ptr<io::event>> {
    switch (ev.type_id) {
      case io::key_event_type_id: {
        const auto* ke = static_cast<const io::key_event*>(&ev);
        if (ke->key.kind == term::KeyEvent::Kind::Symbolic) {
          if (ke->key.symbolic_key == term::Key::ESCAPE ||
              ke->key.symbolic_key == term::Key::CTRL_Q) {
            running = false;
          }
        }
        editor.handle_key(ke->key);   // re-renders on change
        break;
      }
      default:
        break;
    }
    return {};  // no fresh events to re-dispatch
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

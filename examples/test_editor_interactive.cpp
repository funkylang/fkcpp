// Interactive test editor built on fkcpp's Terminal + EditWindow widgets.
//
// Key bindings (handled inside WordWrapEditor via handle_key):
//   Letters / numbers / punctuation - Insert character
//   Backspace                       - Delete character to left
//   RETURN                          - Insert newline
//   Arrow keys                      - Move cursor
//
// Exit with Ctrl+Q or ESC.
#include <fkcpp/downcast.hpp>
#include <fkcpp/edit_window.hpp>
#include <fkcpp/io_object.hpp>
#include <fkcpp/terminal.hpp>
#include <fkcpp/unicode.hpp>

#include <string>
#include <cstdlib>  // EXIT_SUCCESS, EXIT_FAILURE

using namespace fkcpp;

int main() {
  // Create IoObject instance (convention: named "io")
  io::IoObject io;

  // Create Terminal using factory (queries size safely)
  term::Terminal::Options opts;
  opts.enable_key_scanning = true;

  auto terminal = term::Terminal::create_auto(io, opts);
  if (!terminal) {
    return EXIT_FAILURE;  // Failed to query terminal size
  }

  terminal->initialize();

  term::EditWindow editor(terminal.get(), terminal->height(),
                          terminal->height() - 1,
                          term::EditWindow::GrowDirection::Down);

  terminal->clear();
  terminal->draw_text(0, 0, U"fkcpp editor - Ctrl+Q or ESC to quit");
  editor.render();
  editor.focus();
  terminal->render();

  bool running = true;

  while (running) {
    auto events = io.get_events();
    io.handle_events(events);   // runs registered transforms in place:
                                // read_events → key_events; survivors remain

    for (auto& event : events) {
      switch (event->type_id) {
      case io::key_event_type_id: {
        const term::KeyEvent* ke = downcast<term::KeyEvent>(event);
        if (ke->code == term::KC::ESCAPE || ke->code == term::KC::CTRL_Q) {
          running = false;
        }
        editor.handle_key(ke);
        break;
      }
      default:
        break;
      }
    }
  }

  editor.blur();

  std::string result = unicode::encode(editor.text());
  io.write("\n=== Editor closed ===\n");
  io.write("Final text: " + result);
  io.write("\nCharacters: ");
  io.write(std::to_string(editor.text().size()));
  io.write("\n");

  io.get_events();

  terminal->finalize();
  return EXIT_SUCCESS;
}

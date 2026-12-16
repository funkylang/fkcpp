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

// Encode a code-point string to UTF-8 for stdout.
static std::string to_utf8(const std::u32string& text) {
  std::string out;
  for (char32_t cp : text) {
    unicode::encode(out, cp);
  }
  return out;
}

int main() {
  // Create IoObject instance (convention: named "io")
  io::IoObject io;

  // Create Terminal using factory (queries size safely)
  term::Terminal::Options opts;
  opts.enable_key_scanning = true;
  
  auto screen = term::Terminal::create_auto(io, opts);
  if (!screen) {
    return EXIT_FAILURE;  // Failed to query terminal size
  }
  
  screen->initialize();

  term::EditWindow editor(screen.get(), screen->height(), screen->height() - 1,
                          term::EditWindow::GrowDirection::Down);

  screen->clear();
  screen->draw_text(0, 0, U"fkcpp editor - Ctrl+Q or ESC to quit");
  editor.render();
  editor.focus();
  screen->render();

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

  std::string result = to_utf8(editor.text());
  io.write("\n=== Editor closed ===\n");
  io.write("Final text: " + result);
  io.write("\nCharacters: ");
  io.write(std::to_string(editor.text().size()));
  io.write("\n");

  io.get_events();

  screen->finalize();
  return EXIT_SUCCESS;
}

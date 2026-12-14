// Simple interactive editor demo using Terminal + EditWindow widgets
#include <fkcpp/terminal.hpp>
#include <fkcpp/edit_window.hpp>
#include <fkcpp/io_object.hpp>
#include <fkcpp/keys.hpp>
#include <cstdlib> // EXIT_SUCCESS, EXIT_FAILURE

using namespace fkcpp;

int main() {
  // Terminal device (explicitly created and registered with io).
  term::Terminal screen;
  screen.register_with_io();

  if (!screen.enter_raw_mode()) {
    io::log("Cannot enter raw mode");
    io::exit(EXIT_FAILURE);
  }

  // Start reading from stdin
  io::start_reading(posix::stdin_fd);

  // Create editor widget (grows up from bottom, max 20 rows tall)
  term::EditWindow editor(&screen, screen.height() - 1, 20,
                          term::EditWindow::GrowDirection::Up);

  // Parse key input
  term::KeyScanner scanner;

  bool running = true;

  // Initial setup: show title and start rendering editor
  screen.clear_screen();
  screen.put("fkcpp Test Editor", 1, 1);
  editor.render();
  editor.focus();  // Show cursor

  // Main event loop
  while (running) {
    auto events = io::get_events(0.1);

    for (const auto& event : events) {
      const auto* read = dynamic_cast<const io::read_event*>(event.get());
      if (!read || read->fd != posix::stdin_fd) continue;

      const uint8_t* data = reinterpret_cast<const uint8_t*>(read->data.data());
      auto keys = scanner.feed(data, read->data.size());

      for (const auto& key : keys) {
        // Check for exit key (Ctrl+Q = 0x11)
        if (key.kind == term::KeyEvent::Kind::Symbolic &&
            key.symbolic_key == term::Key::CTRL_Q) {
          running = false;
          break;
        }

        // Send other keys to editor
        editor.handle_key(key);
      }
    }
  }

  // Cleanup
  editor.blur();  // Hide cursor

  std::cout << "\nText: " << std::endl;
  for (char32_t cp : editor.text()) {
    std::cout << static_cast<char>(cp);
  }
  std::cout << std::endl;

  return 0;
}

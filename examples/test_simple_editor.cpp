// Minimal interactive editor: type characters, backspace, ESC to quit.
// Exercises fkcpp-io (IoObject) and fkcpp-term (Canvas-based Terminal).
#include <fkcpp/io_object.hpp>
#include <fkcpp/terminal.hpp>
#include <cstdlib>  // EXIT_SUCCESS, EXIT_FAILURE

int main() {
  // Create IoObject instance (convention: named "io")
  fkcpp::io::IoObject io;

  // Create Terminal using factory (queries size safely)
  fkcpp::term::Terminal::Options opts;
  opts.enable_key_scanning = true;
  
  auto terminal = fkcpp::term::Terminal::create_auto(io, opts);
  if (!terminal) {
    return EXIT_FAILURE;  // Failed to query terminal size
  }
  
  terminal->initialize();

  std::u32string text;
  int cursor_col = 0;

  // Draw initial frame
  terminal->clear();
  terminal->draw_text(0, 0, U"Ctrl+Q to quit. Type below:");
  terminal->set_cursor(cursor_col, 2);
  terminal->render();

  bool running = true;
  while (running) {
    auto events = io.get_events();
    io.handle_events(events);   // runs registered transforms in place:
                                // read_events → key_events; survivors remain
    
    for (const auto& ev : events) {
      if (ev->type_id == fkcpp::io::key_event_type_id) {
        const auto* ke = static_cast<const fkcpp::term::KeyEvent*>(ev.get());
        
        if (ke->is_symbolic()) {
          if (ke->code == fkcpp::term::KC::CTRL_Q || 
              ke->code == fkcpp::term::KC::ESCAPE) {
            running = false;
            break;
          }
          if (ke->code == fkcpp::term::KC::BACKSPACE ||
              ke->code == fkcpp::term::KC::CTRL_BACKSPACE) {
            if (!text.empty()) {
              text.pop_back();
              cursor_col = std::max(0, cursor_col - 1);
            }
          }
        } else if (ke->is_printable()) {
          text.push_back(ke->code);
          cursor_col++;
        }
        
        // Redraw with updated text
        terminal->clear();
        terminal->draw_text(0, 0, U"Ctrl+Q to quit. Type below:");
        terminal->draw_text(0, 2, text);
        terminal->set_cursor(cursor_col, 2);
        terminal->render();
      }
    }
  }

  terminal->finalize();
  return EXIT_SUCCESS;
}

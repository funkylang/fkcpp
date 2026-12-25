// Minimal TEDI-shaped editor: the canonical usage template for fkcpp's
// Terminal + EditWindow on top of an app-owned io-object.
//
// The application is in full control of io and NEVER leaves the event
// loop: exit is REQUESTED via io.exit(); get_events() terminates the
// process from inside once all queued content has drained and the
// terminal has been finalized through the resource registry. Key
// handling registers the library-exported complete handler (create_key_events)
// on the input fd — the app stays in control, the work stays library-side;
// the Terminal never reads input itself.
//
// Exit with ESC or Ctrl+Q.
#include <fkcpp/downcast.hpp>
#include <fkcpp/edit_window.hpp>
#include <fkcpp/io_object.hpp>
#include <fkcpp/key_scan.hpp>
#include <fkcpp/terminal.hpp>

#include <cstdlib>
#include <string>

using namespace fkcpp;

int main() {
  io::IoObject io;
  // Log levels are application-specific (settled 2026-12-25): this example
  // uses 1 for its initialize-failure report; logging is silent until a
  // level is enabled, so the report needs the opt-in.
  io.enable_logging(1);

  // initialize: size query, raw mode, setup escapes via direct io, and
  // registration with io as a resource (registered => fully initialized).
  term::Terminal terminal;
  try {
    terminal.initialize(io);
  } catch (const std::exception &error) {
    io.log(std::string("minimal_editor: ") + error.what());
    return EXIT_FAILURE;
  }

  // Key wiring: one visible registration of the library-exported complete
  // handler (Funky pattern: events.fky create_terminal_events + one call);
  // io's dispatch re-delivers the produced key_events.
  io.start_reading(terminal.input_fd);
  io.register_handler(terminal.input_fd, io::read_event_type,
                      &term::create_key_events);

  term::EditWindow editor(&terminal, terminal.height, terminal.height - 1,
                          term::EditWindow::GrowDirection::DOWN);

  // Content emission is the app's job: update() returns the escape diff
  // (empty = nothing changed); the app writes it through its own io-object.
  auto flush = [&]() {
    std::string output = terminal.update();
    if (!output.empty()) {
      io.write(output);
    }
  };

  editor.render();  // initial paint into the Canvas (pure desired state)
  editor.focus();
  flush();

  for (;;) {
    try {
      auto events = io.get_events();  // may terminate the process from inside
      io.handle_events(events);       // runs the read->key transform in place

      for (auto &event : events) {
        if (event->type != io::key_event_type) {
          continue;
        }
        const term::KeyEvent *key_event = downcast<term::KeyEvent>(event);
        if (key_event->code == term::KC::ESCAPE ||
            key_event->code == term::KC::CTRL_Q) {
          io.exit(EXIT_SUCCESS);  // request only: the loop keeps pumping
        } else {
          editor.handle_key(
              key_event);  // paints the Canvas (pure desired state)
        }
      }

      // Emit whatever the key handling painted (TEDI pattern).
      flush();
    } catch (const std::exception &e) {
      // Funky exit_on_error pattern (io_events.fky:946): the loop is NOT
      // left — request orderly termination with the error text and keep
      // pumping; attempt_exit delivers what is queued, finalizes the
      // resources, and terminates from inside get_events.
      io.exit(EXIT_FAILURE, e.what());
    }
  }
}
// Interactive test editor built on fkcpp's Terminal + EditWindow widgets.
//
// Usage pattern per the exit protocol: the
// application owns io and NEVER leaves the event loop — exit is REQUESTED via
// io.exit(), and get_events() terminates the process once all queued content
// has drained and the terminal has been finalized through the resource
// registry. Key handling registers the library-exported complete handler
// (create_key_events) on the input fd — the app stays in CONTROL, the
// parsing WORK stays library-side (as refined
// 2026-12-19; Funky parity: events.fky create_terminal_events).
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
#include <fkcpp/key_scan.hpp>
#include <fkcpp/terminal.hpp>
#include <fkcpp/unicode.hpp>

#include <string>
#include <cstdlib>  // EXIT_SUCCESS, EXIT_FAILURE

using namespace fkcpp;

int main() {
  // Create IoObject instance (convention: named "io") — the app owns io.
  io::IoObject io;
  // Log levels are application-specific (settled 2026-12-25): this example
  // uses 1 for its initialize-failure report; logging is silent until a
  // level is enabled, so the report needs the opt-in.
  io.enable_logging(1);

  // Terminal: pure state until initialize. initialize
  // queries the size, enters raw mode, writes the setup escapes via direct
  // io, and registers itself with io as a resource (transient reference —
  // never stored). Throws on any failure.
  term::Terminal terminal;
  try {
    terminal.initialize(io);
  } catch (const std::exception &error) {
    io.log(std::string("editor failed to initialize: ") + error.what());
    return EXIT_FAILURE;
  }

  // Key wiring: one visible registration of the library-exported complete
  // handler — nothing app-side to construct, own, or keep alive. The io
  // dispatch re-delivers the produced key_events (TEDI pattern).
  io.start_reading(terminal.input_fd);
  io.register_handler(terminal.input_fd, io::read_event_type,
                      &term::create_key_events);

  term::EditWindow editor(&terminal, terminal.height, terminal.height - 1,
                          term::EditWindow::GrowDirection::DOWN);

  // Content emission is the APP's job: update() returns the
  // diff string — empty when nothing changed — and the app writes it through
  // its own io-object (queued, never direct).
  auto flush = [&]() {
    std::string output = terminal.update();
    if (!output.empty()) {
      io.write(output);
    }
  };

  terminal.draw_text(0, 0, U"fkcpp editor - Ctrl+Q or ESC to quit");
  editor.render();  // paints Canvas rows only (pure desired state)
  editor.focus();
  flush();

  // The event loop is NEVER left: exit is requested through
  // io, and get_events() terminates the process from inside once the queues
  // drained and the terminal finalized as a resource.
  for (;;) {
    try {
      auto events = io.get_events();  // may terminate the process from inside
      io.handle_events(events);       // runs the read->key transform in place

      for (auto &event : events) {
        switch (event->type) {
          case io::key_event_type: {
            const term::KeyEvent *key_event = downcast<term::KeyEvent>(event);
            if (key_event->code == term::KC::ESCAPE ||
                key_event->code == term::KC::CTRL_Q) {
              // Exit sequence: hide the cursor and emit it, queue the summary
              // through io (drained BEFORE finalization),
              // then request exit. The loop keeps pumping; termination happens
              // inside a later get_events().
              editor.blur();
              flush();  // emit the cursor-hide diff BEFORE queueing the summary
              std::string result = unicode::encode(editor.text());
              io.write("\n=== Editor closed ===\n");
              io.write("Final text: " + result);
              io.write("\nCharacters: ");
              io.write(std::to_string(editor.text().size()));
              io.write("\n");
              io.exit(EXIT_SUCCESS);
            } else {
              editor.handle_key(
                  key_event);  // exit keys are consumed by the app above
            }
            break;
          }
        }
      }

      // Once per pass: emit whatever the key handling painted (TEDI pattern).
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
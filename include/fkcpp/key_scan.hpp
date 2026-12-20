// key_scan — the terminal's READ→keys handler (Funky pattern).
//
// The library exports the COMPLETE handler: create_key_events() transforms
// raw read bytes into key_events and RETURNS them; the io dispatch loop
// re-dispatches the fresh events to the handlers registered for that event
// type. An application registers this one named function on its input fd —
// the registration stays visible in app code while all parsing work stays
// library-side:
//
//   io.register_handler(fd, io::read_event_type, &term::create_key_events);
//
// (Funky counterpart: terminal/events.fky exports $std::create_terminal_events;
// apps bind it with `register_handlers &io STDIN_FILENO READ = ...`.)
//
// STATELESS BY DESIGN: the handler is a pure function of each read chunk —
// no scanner object, no per-fd state, no lifetime contract (Michael's ruling
// 2026-12-19; Funky extract_keys parity). Escape sequences split across two
// reads are dropped rather than held — the same accepted class as UTF-8
// splits at chunk boundaries; terminals reliably send a key's bytes in one
// write, so this does not occur in practice.
#pragma once

#include <memory>
#include <vector>

#include <fkcpp/io_object.hpp>  // event types + file_descriptor
#include <fkcpp/keys.hpp>       // extract_input_events, KeyEvent, MouseEvent

namespace fkcpp::term {

// The library-exported complete READ→keys handler. Signature matches
// io::EventHandler exactly — register it directly as a function pointer;
// there is nothing app-side to construct, own, or keep alive.
inline std::vector<std::unique_ptr<io::event>> create_key_events(
    const io::event &received_event) {
  std::vector<std::unique_ptr<io::event>> out;

  if (received_event.type == io::read_event_type) {
    const auto *read = static_cast<const io::read_event *>(&received_event);
    if (!read->fd.valid()) return out;
    // extract_input_events is the pure MIXED chunk parser (keys.hpp): keys
    // and mouse events from one scan, in stream order — every read parses
    // independently, nothing is carried between chunks. (read->data is a
    // string; the parser takes bytes — same cast shape the old scan_keys
    // used.)
    for (auto &parsed_event : extract_input_events(
             reinterpret_cast<const uint8_t *>(read->data.data()),
             read->data.size())) {
      if (parsed_event->type == io::mouse_event_type) {
        const auto *mouse = static_cast<const MouseEvent *>(parsed_event.get());
        // Funky's event-layer promotion (events.fky:50-57): the wheel
        // becomes CURSOR_UP / CURSOR_DOWN so plain editors scroll with the
        // wheel without ever seeing a mouse event. Clicks, releases and
        // the middle/right buttons pass through as MouseEvents.
        if (mouse->button == mouse_button::wheel_up) {
          out.push_back(std::make_unique<KeyEvent>(KC::CURSOR_UP));
          continue;
        }
        if (mouse->button == mouse_button::wheel_down) {
          out.push_back(std::make_unique<KeyEvent>(KC::CURSOR_DOWN));
          continue;
        }
      }
      out.push_back(std::move(parsed_event));
    }
  }
  return out;
}

}  // namespace fkcpp::term
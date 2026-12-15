// key_scan — the terminal's READ→keys transform (Funky pattern).
//
// A library-level handler that turns raw read bytes into key_events and
// RETURNS them; the io dispatch loop re-dispatches the fresh events to the
// handlers registered for that event type. The application registers a
// key_event handler and never sees or parses raw bytes — the scanner's
// buffering of escape sequences split across read chunks lives here, in the
// library (same discipline as protocol-level READ handlers in
// io_events.fky: reassembly state is kept by the layer that owns it).
#pragma once

#include <memory>
#include <vector>

#include <fkcpp/io_object.hpp>  // event types + file_descriptor
#include <fkcpp/keys.hpp>       // KeyScanner, KeyEvent

namespace fkcpp::term {

// The transform handler: feed raw read events, get KeyEvent back.
// Registered on the input fd for read_event; the returned KeyEvents are
// re-dispatched by io::handle_events to handlers registered for that event
// type.
inline std::vector<std::unique_ptr<io::event>> scan_keys(KeyScanner &scanner,
                                                         const io::event &ev) {
  std::vector<std::unique_ptr<io::event>> out;

  switch (ev.type_id) {
    case io::read_event_type_id: {
      const auto *read = static_cast<const io::read_event *>(&ev);
      if (!read->fd.valid()) break;
      // KeyScanner now returns KeyEvent directly (which derives from
      // io::event), so we just move them into the output vector.
      auto keys =
          scanner.feed(reinterpret_cast<const uint8_t *>(read->data.data()),
                       read->data.size());
      for (auto &key : keys) {
        out.push_back(std::make_unique<KeyEvent>(std::move(key)));
      }
      break;
    }
    default:
      break;
  }
  return out;
}

}  // namespace fkcpp::term

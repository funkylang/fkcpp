#pragma once

#include <string>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>

#include <fkcpp/canvas.hpp>  // Canvas base class (single-buffer drawing surface)
#include <fkcpp/io_object.hpp>  // io::IoObject + io::resource (transient initialize arg)
#include <fkcpp/posix.hpp>  // terminal_attributes, file_descriptor

namespace fkcpp::term {

using fkcpp::posix::file_descriptor;      // typed descriptor in the class below
using fkcpp::posix::terminal_attributes;  // raw-mode device state

// Terminal dimensions — only constructible with valid (positive) values.
// This makes it impossible to accidentally create a Terminal with invalid size.
struct TerminalSize {
  int width;
  int height;

  TerminalSize(int w, int h) : width(w), height(h) {
    if (w <= 0 || h <= 0) {
      throw std::invalid_argument("Terminal dimensions must be positive");
    }
  }
};

// Query terminal size from a file descriptor. Returns nullopt on failure.
std::optional<TerminalSize> query_terminal_size(const file_descriptor& fd);

// Mouse reporting modes (Funky parity: DISABLED/CLICKS/DRAG/MOVE —
// constants upper case, Michael's ruling 2026-12-23).
// CLICKS = press and release only; DRAG adds motion-with-button pressed;
// MOVE adds all motion. The reporting sequences decoded by the input parser
// (MouseEvent) are the same family these modes switch on.
enum class mouse_reporting_mode { DISABLED, CLICKS, DRAG, MOVE };

// Terminal: canvas-based terminal model + device-state management.
//
// Design doc §12-13 (fkcpp-terminal-design.md): the application is in full
// control of io — the Terminal holds NO io-object reference. Content flows
// through pure state (draw on the Canvas; update() returns the diff as a
// string the app writes through io), while device transitions happen in
// initialize()/finalize(): raw mode via posix termios, setup/teardown escapes
// via DIRECT io (immediate posix writes) on the fds given at initialize. The
// terminal registers itself with io as a resource so the exit protocol
// finalizes it (design doc §13).
//
// Usage pattern (design doc §12.2):
//   io::IoObject io;              // app owns io — event loop + content writes
//   term::Terminal terminal;      // pure state: no size, no buffers yet
//   terminal.initialize(io);      // self size-query, raw mode, setup escapes;
//   throws
//   ... draw on the Canvas; io.write(terminal.update()); ...
//   terminal.finalize();          // restore the physical terminal; object
//   survives
class Terminal : public Canvas, public io::resource {
 public:
  // Default construction: no size, no buffers, no fds — pure state only.
  Terminal() = default;

  // RAII safety net for early-return/unwinding paths: finalizes the device
  // if still initialized. On the normal exit path the process terminates via
  // attempt_exit (design doc §13) and this may never run — "no tragedy".
  ~Terminal();

  // Non-copyable, non-movable (owns terminal state)
  Terminal(const Terminal&) = delete;
  Terminal& operator=(const Terminal&) = delete;
  Terminal(Terminal&&) = delete;
  Terminal& operator=(Terminal&&) = delete;

  // Initialize the terminal (design doc §12.2): store the fds, register
  // with io as a resource (transient reference — never stored), query the
  // size via posix on input_fd, allocate the canvas + tracking buffers,
  // enter raw mode (saving the original termios), and write the setup
  // escapes via direct io. Throws on any failure. Idempotent: a second
  // call is a no-op. Implies a FULLY CLEAN desired state afterwards
  // ("the initialize call should imply clear" — ruling 2026-12-19): cells
  // empty, drawing colours and cursor position at defaults, cursor visible
  // — even when re-initializing a previously used Terminal. No explicit
  // clear() needed in applications.
  void initialize(io::IoObject& io,
                  const file_descriptor& new_input_fd = posix::stdin_fd,
                  const file_descriptor& new_output_fd = posix::stdout_fd);

  // Restore the physical terminal: termios (posix) + teardown escapes
  // (direct io). The object SURVIVES and may be initialized again.
  // Idempotent. Does NOT unregister from io — io owns registry removal
  // (design doc §13); finalize is called at most once per initialize by
  // the exit protocol, and the ~Terminal net re-runs it harmlessly only
  // when never finalized through io.
  void finalize() override;

  // Update: diff the Canvas desired state against the current_buffer
  // tracking and RETURN the escape stream as a string. Pure state — the
  // content path touches no io; the app writes the returned string through
  // its own io-object (queued, never direct — design doc §12). An empty
  // string means nothing changed: skip the write.
  std::string update();

  // Cursor visibility (desired state; update() emits the change).
  void show_cursor();
  void hide_cursor();

  // Is the input device attached to a terminal?
  bool is_input_terminal() const;

  // The fds given at initialize (invalid before the first initialize) —
  // public data (naming doctrine 2026-12-19: no accessor/member pairs).
  file_descriptor input_fd;  // set by initialize(); invalid until then
  file_descriptor output_fd;

  // Mouse reporting mode — device configuration, public data like the fds
  // above. initialize() enables the configured mode via a direct-io escape;
  // finalize() disables it symmetrically. SET IT BEFORE initialize: a
  // mid-session change has no effect until the next initialize (Funky
  // parity: mouse_reporting is read at the terminal transitions,
  // terminal.fky:841-866). Default: disabled — applications that want the
  // wheel as cursor keys or clicks set their mode up front.
  mouse_reporting_mode mouse_reporting = mouse_reporting_mode::DISABLED;

 private:
  // Two-buffer rendering: current_buffer tracks what's actually on screen.
  // update() compares this against the Canvas base (desired state) and
  // returns only the differences as escape sequences.
  std::vector<Cell> current_buffer;
  bool buffer_initialized = false;

  // Hardware cursor/colour tracking across updates — the C++ equivalent of
  // what Funky's current_buffer stores (cursor_x_of, cursor_y_of,
  // draw_colour_of, clear_colour_of, cursor_is_visible_of). update() resumes
  // from these and commits its final state back at the end ($finish /
  // update_current_buffer, terminal.fky:1277-1317).
  int hw_cursor_column = -1;  // -1 = undefined (Funky is_undefined)
  int hw_cursor_row = -1;
  uint32_t hw_draw_colour = 0xFFFFFFFF;  // INVALID_COLOUR sentinel
  uint32_t hw_clear_colour = 0xFFFFFFFF;
  // Text-attribute mask last emitted (design doc fkcpp-wm B.1). -1 =
  // undefined: initialize's SGR reset means nothing is known set, so the
  // first emission sends on-codes only — Funky's INVALID_COLOUR branch
  // (terminal.fky:1131-1145).
  int hw_text_attributes = -1;
  bool hw_cursor_visible = true;             // visibility as last emitted
  std::optional<uint32_t> hw_cursor_colour;  // nullopt = default (Funky
                                             // cursor_colour.is_undefined)

  // Desired cursor visibility (Funky: cursor_is_visible_of(terminal)).
  // show_cursor()/hide_cursor() set this; update() emits the change.
  bool cursor_visible = true;

  // Raw-mode device state (restored on finalization).
  terminal_attributes saved_termios{};
  bool owns_device_state = false;
  bool raw_mode_active = false;
  bool initialized = false;

  // Direct io channel (design doc §13.2): immediate posix write on
  // output_fd. Used ONLY by initialize/finalize for device-transition
  // escapes — content output is queued through the app's io-object and
  // never touches this path.
  void write_direct(const std::string& data);

  // Raw mode: enter saves the original attributes and throws on failure;
  // exit restores them best-effort. Device state, not content — no escape
  // emission here (that belongs to initialize/finalize's direct io).
  void enter_raw_mode();
  void exit_raw_mode();

  // Initialize current_buffer to match canvas dimensions.
  void init_current_buffer() noexcept {
    const auto size = static_cast<std::size_t>(width) * height;
    // Sentinel: impossible character forces full redraw on first render.
    const Cell sentinel{static_cast<char32_t>(0xFFFFFFFFu), 0, 0};
    current_buffer.assign(size, sentinel);
    buffer_initialized = true;
  }

  // Reset the hardware tracking to "unknown" — called by initialize() after
  // its setup escapes (\x1b[2J\x1b[H\x1b[0m + cursor show) put the device
  // into exactly this state: default colours/attributes, cursor visible.
  // Without it, a RE-initialized Terminal would skip emitting colours and
  // attributes that happen to match the previous session's tracking while
  // the physical terminal shows defaults (the clean-slate contract, design
  // doc fkcpp-wm §B.1).
  void reset_hardware_tracking() noexcept {
    hw_cursor_column = -1;  // -1 = undefined (forces absolute positioning)
    hw_cursor_row = -1;
    hw_draw_colour = 0xFFFFFFFF;  // INVALID_COLOUR sentinel
    hw_clear_colour = 0xFFFFFFFF;
    hw_text_attributes = -1;   // undefined: first emission sends on-codes only
    hw_cursor_visible = true;  // \x1b[?25h was just written
    hw_cursor_colour.reset();  // device cursor colour is at its default
  }
};

// ============================================================================
// Free helper functions (not lazy singletons - just convenience wrappers).
// ============================================================================

// Is the standard input a terminal?
bool is_tty();

// Get terminal size from the standard input (with COLUMNS/LINES fallbacks).
void get_terminal_size(int& width_out, int& height_out);

}  // namespace fkcpp::term

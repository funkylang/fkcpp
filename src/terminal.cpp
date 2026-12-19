//
//  fkcpp::term::Terminal — canvas-based terminal model + device-state
//  management (design doc §12-13).
//
//  The application is in full control of io: the Terminal holds no io-object
//  reference. Content flows through pure state (Canvas + render diff); device
//  transitions (raw mode, setup/teardown escapes) happen in initialize() /
//  finalize() via posix and direct io on the fds given at initialize.
//

#include <fkcpp/terminal.hpp>
#include <fkcpp/unicode.hpp>  // char_width, encode (Funky emit_character port)

#include <algorithm>  // std::copy (row commit, Funky update_current_buffer)
#include <cstdlib>  // getenv, atoi
#include <iomanip>  // std::setw/setfill (OSC 12 cursor colour hex format)

namespace fkcpp::term {

using fkcpp::posix::file_descriptor;
using fkcpp::posix::posix_error;

namespace {

// Resolve device geometry: TIOCGWINSZ first, then COLUMNS/LINES, then 80x24.
void resolve_size(const file_descriptor &fd, int &width_out, int &height_out) {
  int width = 0;
  int height = 0;
  try {
    posix::get_terminal_size(fd, &width, &height);
  } catch (const posix_error &) {
    // fall through to environment fallback
  }
  if (width > 0 && height > 0) {
    width_out = width;
    height_out = height;
    return;
  }

  const char *env_columns = ::getenv("COLUMNS");
  const char *env_lines = ::getenv("LINES");
  width_out = 80;
  height_out = 24;
  if (env_columns && env_lines) {
    int parsed_width = std::atoi(env_columns);
    int parsed_height = std::atoi(env_lines);
    if (parsed_width > 0 && parsed_height > 0) {
      width_out = parsed_width;
      height_out = parsed_height;
    }
  }
}

}  // namespace

std::optional<TerminalSize> query_terminal_size(const file_descriptor& fd) {
  int width = 0, height = 0;
  resolve_size(fd, width, height);

  if (width <= 0 || height <= 0) {
    return std::nullopt;
  }

  return TerminalSize{width, height};
}

// ============================================================================
// Terminal (canvas model + device-state management; design doc §12-13)
// ============================================================================

Terminal::~Terminal() {
  // RAII safety net for early-return/unwinding paths. On the normal exit
  // path the process terminates via attempt_exit (design doc §13) and this
  // destructor may never run — finalize is idempotent, so the overlap is
  // harmless either way.
  finalize();
}

void Terminal::initialize(io::IoObject& io, const file_descriptor& new_input_fd,
                          const file_descriptor& new_output_fd) {
  if (initialized) {
    return;  // idempotent
  }

  // Store the device fds up front — every step below can throw, and a
  // throw must leave the object cleanly destructible.
  input_fd = new_input_fd;
  output_fd = new_output_fd;

  // Query the size ourselves (posix ioctl on the input fd, environment
  // fallbacks — Funky's initialize_terminal does the same: terminal.fky:849).
  auto size = query_terminal_size(new_input_fd);
  if (!size.has_value()) {
    throw std::runtime_error("initialize: cannot determine terminal size");
  }

  // Allocate canvas + tracking buffers for the queried size.
  resize(size->width, size->height);
  init_current_buffer();

  // Clean-slate contract (Michael's ruling 2026-12-19: "the initialize call
  // should imply clear"): cells are empty via resize/init_buffer; reset the
  // drawing settings too so a RE-initialized Terminal never leaks colours or
  // cursor state from a previous session. Applications never need an
  // explicit clear() after initialize.
  reset_settings();
  show_cursor();

  // Enter raw mode — throws when stdin is not a terminal (all errors are
  // exceptions, design doc §12 ruling 6).
  enter_raw_mode();

  // Setup escapes via DIRECT io (design doc §13.2): immediate posix writes,
  // never the app's queued channel. Start from a known state: clear screen,
  // home cursor, reset colors — previous programs (or crashes) may have left
  // the terminal in an arbitrary state. Then store the cursor position and
  // show it for input indication (Funky initialize_terminal: [33s + ?25h).
  write_direct("\x1b[2J\x1b[H\x1b[0m");
  write_direct("\x1b[33s");
  write_direct("\x1b[?25h");

  // Register LAST: the transient io reference is used only for this call and
  // never stored (no object holds an io reference; design doc §12 ruling 1).
  // Doing it after every throwing step guarantees "registered ⇒ fully
  // initialized" — a failure above leaves us out of the registry, so neither
  // attempt_exit nor ~IoObject can ever reach a half-built terminal. The
  // exit protocol finalizes us through the resource registry (§13).
  io.register_resource(this);

  initialized = true;
}

void Terminal::finalize() {
  if (!initialized) {
    // Not fully initialized — but raw mode may still be active when a later
    // initialize step threw after enter_raw_mode succeeded; restore it
    // anyway (idempotent no-op otherwise). Teardown escapes are skipped:
    // with a failed initialize the screen state is not ours to restore.
    exit_raw_mode();
    return;
  }

  // Teardown escapes via DIRECT io, restoring the appearance for a clean
  // hand-back to the shell (Funky finalize, terminal.fky:946-964: restore
  // cursor, default colours, reset CURSOR COLOUR via OSC 112, switch cursor
  // on).
  write_direct("\x1b[r");        // DECSTR - Reset Scroll Region
  write_direct("\x1b[0m");       // SGR Reset
  write_direct("\x1b]112\x07");  // OSC 112 - reset cursor colour to default
  write_direct("\x1b[u");        // DECRC - Restore Cursor Position
  write_direct("\x1b[?25h");     // Show cursor

  // Restore the physical terminal state (termios via posix — never io).
  exit_raw_mode();

  initialized = false;
}

void Terminal::write_direct(const std::string& data) {
  // Immediate posix write on output_fd — the DIRECT channel (design doc
  // §13.2). Used ONLY by initialize/finalize for device-transition escapes;
  // content flows through the app's queued channel (update() returns the
  // diff string, the app writes it via its io-object).
  try {
    posix::write(output_fd, data);
  } catch (const posix_error&) {
    throw std::runtime_error(
            std::string("Terminal direct write failed: ") + data);
  }
}

std::string Terminal::update() {
  // Initialize current_buffer on first update (sentinel forces full redraw)
  if (!buffer_initialized) {
    init_current_buffer();
  }

  std::ostringstream output;

  // Faithful port of Funky's terminal.fky $std_types::terminal/update
  // (lines 972-1328). State that Funky keeps in current_buffer (cursor
  // position, colours, cursor visibility) is tracked here across renders:
  // the hardware cursor is wherever the last render left it.

  int current_column = hw_cursor_column;    // -1 = undefined (Funky: is_undefined)
  int current_row = hw_cursor_row;
  uint32_t current_draw_colour = hw_draw_colour;   // INVALID_COLOUR sentinel
  uint32_t current_clear_colour = hw_clear_colour;

  // Funky move_to (terminal.fky:1054-1119): relative arrows when one
  // coordinate is unchanged; absolute H only when both change. Relative
  // moves of exactly 1 omit the parameter (csi('B') not csi(1 'B')).
  //
  // CLAMPING (device semantics): real terminals clamp out-of-range CUP
  // coordinates to the screen edge (DEC standard). Applications may hand
  // us a desired cursor column past the right edge (pyterm's EditWindow
  // passes the raw visual column for lines overflowing the width —
  // edit_window.py:171); the device puts the cursor on the last column.
  // Tracking must mirror that, or every subsequent relative move is
  // computed from a phantom position and writes land at wrong cells.
  auto move_to = [&](int column, int row) {
                   column = std::clamp(column, 0, width - 1);
                   row = std::clamp(row, 0, height - 1);
                   if (current_row != row) {
                     if (current_column != column) {
                       // Both coordinates changed: absolute positioning
                       output << "\x1b[" << (row + 1) << ";" << (column + 1) << "H";
                       current_row = row;
                       current_column = column;
                     } else if (row > current_row) {
                       int delta = row - current_row;
                       current_row = row;
                       output << "\x1b[" << (delta >
                                             1 ? std::to_string(delta) : "") <<
                         "B";
                     } else {
                       int delta = current_row - row;
                       current_row = row;
                       output << "\x1b[" << (delta >
                                             1 ? std::to_string(delta) : "") <<
                         "A";
                     }
                   } else if (current_column != column) {
                     if (column > current_column) {
                       int delta = column - current_column;
                       current_column = column;
                       output << "\x1b[" << (delta >
                                             1 ? std::to_string(delta) : "") <<
                         "C";
                     } else {
                       int delta = current_column - column;
                       current_column = column;
                       output << "\x1b[" << (delta >
                                             1 ? std::to_string(delta) : "") <<
                         "D";
                     }
                   }
                 };

  // Funky use_draw_colour (terminal.fky:1121-1192): emit SGR only when the
  // colour actually changed. (Text attributes — bold/italic/underline/
  // strikethrough packed into the top 8 bits in Funky — are not modelled
  // by Cell yet.)
  auto use_draw_colour = [&](uint32_t color) {
                           if (color == current_draw_colour) return;
                           current_draw_colour = color;
                           output << "\x1b[38;2;"
                                  << ((color >> 16) & 0xFF) << ";"
                                  << ((color >> 8) & 0xFF) << ";"
                                  << (color & 0xFF) << "m";
                         };

  // Funky use_clear_colour (terminal.fky:1194-1205)
  auto use_clear_colour = [&](uint32_t color) {
                            if (color == current_clear_colour) return;
                            current_clear_colour = color;
                            output << "\x1b[48;2;"
                                   << ((color >> 16) & 0xFF) << ";"
                                   << ((color >> 8) & 0xFF) << ";"
                                   << (color & 0xFF) << "m";
                          };

  // Funky emit_character (terminal.fky:1259-1275): width-aware; a wide
  // character at the last column is emitted as a space (the terminal has
  // no reliable autowrap there); past the right edge the cursor tracking
  // goes undefined because we cannot predict where the terminal wrapped to.
  auto emit_character = [&](char32_t code_point) {
                          int code_point_width = unicode::char_width(code_point);
                          if (code_point_width == 2 && current_column == width - 1) {
                            output << ' ';
                            current_column = width; // advances past the edge -> undefined below
                          } else {
                            std::string encoded;
                            unicode::encode(encoded, code_point);
                            output << encoded;
                            current_column += code_point_width;
                          }
                          if (current_column >= width) {
                            // No autowrap assumption (Funky comment: "there seems to be *no*
                            // autowrap to the start of the next line!") — tracking is undefined
                            // until the next explicit move.
                            current_column = -1;
                            current_row = -1;
                          }
                        };

  // Main update loop (terminal.fky:988-1024): per row, find the last
  // non-empty column; changed cells beyond it are cleared with CSI K
  // instead of writing trailing spaces (Rule 2).
  for (int row = 0; row < height; ++row) {
    const std::size_t row_base = static_cast<std::size_t>(row) * width;

    // find_last_non_empty_column (terminal.fky:1319-1327): trailing cells
    // that are spaces count as empty (Funky additionally requires the row's
    // trailing clear colour; our Cell carries no per-row trailing colour, so
    // the character check is the adaptation — a cleared region with a
    // non-default bg is still visually identical because the CSI K branch
    // below clears WITH that cell's bg colour).
    int last_column = -1;
    for (int column = width - 1; column >= 0; --column) {
      if (!cells[row_base + column].is_empty()) {
        last_column = column;
        break;
      }
    }

    for (int column = 0; column < width; ++column) {
      const std::size_t cell_index = row_base + column;
      const Cell& new_cell = cells[cell_index];           // desired state (Canvas base)
      const Cell& cur_cell = current_buffer[cell_index];  // actual state on screen

      // Skip if unchanged
      if (new_cell == cur_cell) {
        continue;
      }

      if (column > last_column) {
        // Funky: clear to end of line instead of emitting trailing spaces
        move_to(last_column + 1, row);
        use_clear_colour(new_cell.bg_color);
        output << "\x1b[K";
        break;  // rest of the row is handled by the clear
      }

      // Move cursor to this position
      move_to(column, row);

      // Emit colors if changed
      use_draw_colour(new_cell.fg_color);
      use_clear_colour(new_cell.bg_color);

      // Emit character (UTF-8 encoded, width-aware)
      emit_character(new_cell.character);
    }

    // Funky update_current_buffer (terminal.fky:1306-1312): the whole new
    // row replaces the current row — including cells cleared via CSI K,
    // which are NOT emitted individually but ARE now on screen as empty.
    std::copy(cells.begin() + row_base, cells.begin() + row_base + width,
              current_buffer.begin() + row_base);
  }

  // Funky set_cursor_colour (terminal.fky:1236-1248): OSC 12 with
  // "#RRGGBB" (2 hex digits per channel); emitted only when it differs
  // from the cursor colour currently set on the terminal.
  auto set_cursor_colour = [&](uint32_t color) {
                             if (hw_cursor_colour.has_value() &&
                                 *hw_cursor_colour == color) return;
                             hw_cursor_colour = color;
                             output << "\x1b]12;#" << std::hex <<
                               std::setfill('0') << std::uppercase
                                    << std::setw(2) << ((color >> 16) & 0xFF) <<
                               std::setw(2)
                                    << ((color >> 8) & 0xFF) << std::setw(2) <<
                               (color & 0xFF) << "\x07"
                                    << std::dec << std::setfill(' ');
                           };

  // Funky auto_cursor_colour (terminal.fky:1250-1257): OSC 112 resets the
  // cursor colour to the terminal default; only needed once after a manual
  // set_cursor_colour (Funky tracks cursor_colour.is_undefined).
  auto auto_cursor_colour = [&]() {
                              if (!hw_cursor_colour.has_value()) return;
                              hw_cursor_colour.reset();
                              output << "\x1b]112\x07";
                            };

  // Funky $finish (terminal.fky:1277-1317): move the hardware cursor to
  // the DESIRED position (set by the application via set_cursor), set the
  // cursor colour for the cell under it, then emit visibility change only
  // if it differs from what is on screen.
  if (cursor_visible) {
    move_to(cursor_column, cursor_row);

    // Funky cursor-colour logic (terminal.fky:1283-1290): over an EMPTY
    // cell use the cell's draw colour (OSC 12) so the block stays visible;
    // over a character cell reset to the terminal default (OSC 112).
    if (cursor_column >= 0 && cursor_column < width && cursor_row >= 0 &&
        cursor_row < height) {
      const Cell& under = cells[static_cast<std::size_t>(cursor_row) * width +
                                 cursor_column];
      if (under.is_empty()) {
        set_cursor_colour(under.fg_color);
      } else {
        auto_cursor_colour();
      }
    }

    if (cursor_visible != hw_cursor_visible) {
      output << "\x1b[?25h";
      hw_cursor_visible = cursor_visible;
    }
  } else if (cursor_visible != hw_cursor_visible) {
    output << "\x1b[?25l";
    hw_cursor_visible = cursor_visible;
  }

  // Commit tracking state: this is where the hardware cursor/colours now are.
  hw_cursor_column = current_column;
  hw_cursor_row = current_row;
  hw_draw_colour = current_draw_colour;
  hw_clear_colour = current_clear_colour;

  return output.str();
}

bool Terminal::is_input_terminal() const {
  return posix::is_terminal(input_fd);
}

void Terminal::enter_raw_mode() {
  if (raw_mode_active) {
    return;  // Already in raw mode.
  }
  if (!is_input_terminal()) {
    throw std::runtime_error(
            "Terminal::enter_raw_mode: input is not a terminal");
  }

  terminal_attributes current = posix::terminal_attributes::get(input_fd);

  // Save the original so finalization can restore it.
  if (!owns_device_state) {
    saved_termios = current;
    owns_device_state = true;
  }

  // Raw mode: no CR->LF translation, no echo, no flow control.
  current.use_canonical_mode(false);
  current.echo_characters(false);
  current.map_cr_to_lf_on_input(false);
  current.enable_xon_xoff_for_output(false);
  current.minimum_characters_for_canonical_read(1);
  current.timeout_for_reads(0.0);

  try {
    current.set(input_fd);
  } catch (const posix_error &e) {
    throw std::runtime_error(std::string("Terminal::enter_raw_mode: "
                                         "tcsetattr failed: ") +
                             e.what());
  }

  raw_mode_active = true;
}

void Terminal::exit_raw_mode() {
  if (!raw_mode_active) {
    return;
  }
  raw_mode_active = false;

  // Restore the saved device state — best effort: this runs from finalize /
  // ~Terminal where throwing is not an option, and a failed restore leaves
  // the shell to reset the terminal itself. The teardown ESCAPES are written
  // by finalize() via direct io, not here: this function is pure device
  // state (termios), no content.
  if (owns_device_state) {
    try {
      saved_termios.set(input_fd);
    } catch (const posix_error &) {
      // Best effort — see comment above.
    }
  }
  owns_device_state = false;
}

// Funky style: visibility is desired state; render() emits the change
// (cursor_is_visible_of(terminal) vs current_buffer — terminal.fky:1292-1304).
void Terminal::show_cursor() { cursor_visible = true; }

void Terminal::hide_cursor() { cursor_visible = false; }

// ============================================================================
// Free helper functions (not lazy singletons - just convenience wrappers)
// ============================================================================

bool is_tty() { return posix::is_terminal(posix::stdin_fd); }

void get_terminal_size(int &width_out, int &height_out) {
  // Use stdin as the default terminal device
  resolve_size(posix::stdin_fd, width_out, height_out);
}

}  // namespace fkcpp::term

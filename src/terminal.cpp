//
//  fkcpp::term::Terminal — Canvas-based terminal with raw mode and key scanning.
//
//  Terminal inherits from Canvas for double-buffered rendering. It manages
//  raw mode state and key scanning, but does NOT perform I/O directly.
//  Applications must call render() to flush changes via io::IoObject.
//

#include <fkcpp/key_scan.hpp>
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
// Terminal (Canvas-based with raw mode and key scanning)
// ============================================================================

Terminal::Terminal(io::IoObject& io, TerminalSize size, const Options& opts)
  : Canvas(size.width, size.height), io_(io), opts_(opts) {
  // Canvas is now guaranteed to have valid dimensions
}

std::unique_ptr<Terminal> Terminal::create_auto(io::IoObject& io,
                                                const Options& opts) {
  auto size = query_terminal_size(opts.input_fd);
  if (!size.has_value()) {
    return nullptr;  // Failed to query terminal size
  }

  return std::make_unique<Terminal>(io, *size, opts);
}

Terminal::~Terminal() {
  // Destructor does NOT perform I/O — finalize() must be called explicitly.
  // If finalize() wasn't called, we can't do much here anyway.
}

void Terminal::initialize() {
  if (initialized_) return;

  // Enter raw mode — fail explicitly if not a TTY
  if (!enter_raw_mode()) {
    throw std::runtime_error(
            "Failed to enter raw mode (stdin is not a terminal?)");
  }

  // Start from a known state: clear screen, home cursor, reset colors.
  // Previous programs (or crashes) may have left the terminal in an
  // arbitrary state; this guarantees deterministic rendering.
  io_.write("\x1b[2J\x1b[H\x1b[0m");

  // Show cursor for input indication
  io_.write("\x1b[?25h");

  // Set up key scanning if requested
  if (opts_.enable_key_scanning) {
    // Start reading the input descriptor so read_events flow at all.
    io_.start_reading(opts_.input_fd);

    // Library-level READ transform: this handler is filtered to read_event
    // on our input fd, feeds the bytes through the scanner, and RETURNS
    // key_events — the dispatch loop re-delivers them to whatever handler
    // the application registered for key_event.
    io_.register_handler(
      opts_.input_fd, io::read_event_type_id,
      [this](const io::event &ev) {
        return scan_keys(key_scanner_, ev);
      });
    key_scanning_enabled_ = true;
  }

  initialized_ = true;
}

void Terminal::finalize() {
  if (!initialized_) return;

  // Restore terminal state
  exit_raw_mode();

  initialized_ = false;
}

void Terminal::render() {
  // Initialize current_buffer on first render (sentinel forces full redraw)
  if (!buffer_initialized_) {
    init_current_buffer();
  }

  std::ostringstream output;

  // Faithful port of Funky's terminal.fky $std_types::terminal/update
  // (lines 972-1328). State that Funky keeps in current_buffer (cursor
  // position, colours, cursor visibility) is tracked here across renders:
  // the hardware cursor is wherever the last render left it.

  int current_x = hw_cursor_x_;    // -1 = undefined (Funky: is_undefined)
  int current_y = hw_cursor_y_;
  uint32_t current_draw_colour = hw_draw_colour_;   // INVALID_COLOUR sentinel
  uint32_t current_clear_colour = hw_clear_colour_;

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
  auto move_to = [&](int x, int y) {
                   x = std::clamp(x, 0, width_ - 1);
                   y = std::clamp(y, 0, height_ - 1);
                   if (current_y != y) {
                     if (current_x != x) {
                       // Both coordinates changed: absolute positioning
                       output << "\x1b[" << (y + 1) << ";" << (x + 1) << "H";
                       current_y = y;
                       current_x = x;
                     } else if (y > current_y) {
                       int delta = y - current_y;
                       current_y = y;
                       output << "\x1b[" << (delta >
                                             1 ? std::to_string(delta) : "") <<
                         "B";
                     } else {
                       int delta = current_y - y;
                       current_y = y;
                       output << "\x1b[" << (delta >
                                             1 ? std::to_string(delta) : "") <<
                         "A";
                     }
                   } else if (current_x != x) {
                     if (x > current_x) {
                       int delta = x - current_x;
                       current_x = x;
                       output << "\x1b[" << (delta >
                                             1 ? std::to_string(delta) : "") <<
                         "C";
                     } else {
                       int delta = current_x - x;
                       current_x = x;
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
  auto emit_character = [&](char32_t chr) {
                          int chr_width = unicode::char_width(chr);
                          if (chr_width == 2 && current_x == width_ - 1) {
                            output << ' ';
                            current_x = width_; // advances past the edge -> undefined below
                          } else {
                            std::string encoded;
                            unicode::encode(encoded, chr);
                            output << encoded;
                            current_x += chr_width;
                          }
                          if (current_x >= width_) {
                            // No autowrap assumption (Funky comment: "there seems to be *no*
                            // autowrap to the start of the next line!") — tracking is undefined
                            // until the next explicit move.
                            current_x = -1;
                            current_y = -1;
                          }
                        };

  // Main update loop (terminal.fky:988-1024): per row, find the last
  // non-empty column; changed cells beyond it are cleared with CSI K
  // instead of writing trailing spaces (Rule 2).
  for (int y = 0; y < height_; ++y) {
    const std::size_t row_base = static_cast<std::size_t>(y) * width_;

    // find_last_non_empty_column (terminal.fky:1319-1327): trailing cells
    // that are spaces count as empty (Funky additionally requires the row's
    // trailing clear colour; our Cell carries no per-row trailing colour, so
    // the character check is the adaptation — a cleared region with a
    // non-default bg is still visually identical because the CSI K branch
    // below clears WITH that cell's bg colour).
    int last_column = -1;
    for (int x = width_ - 1; x >= 0; --x) {
      if (!cells_[row_base + x].is_empty()) {
        last_column = x;
        break;
      }
    }

    for (int x = 0; x < width_; ++x) {
      const std::size_t idx = row_base + x;
      const Cell& new_cell = cells_[idx];           // desired state (Canvas base)
      const Cell& cur_cell = current_buffer_[idx];  // actual state on screen

      // Skip if unchanged
      if (new_cell == cur_cell) {
        continue;
      }

      if (x > last_column) {
        // Funky: clear to end of line instead of emitting trailing spaces
        move_to(last_column + 1, y);
        use_clear_colour(new_cell.bg_color);
        output << "\x1b[K";
        break;  // rest of the row is handled by the clear
      }

      // Move cursor to this position
      move_to(x, y);

      // Emit colors if changed
      use_draw_colour(new_cell.fg_color);
      use_clear_colour(new_cell.bg_color);

      // Emit character (UTF-8 encoded, width-aware)
      emit_character(new_cell.character);
    }

    // Funky update_current_buffer (terminal.fky:1306-1312): the whole new
    // row replaces the current row — including cells cleared via CSI K,
    // which are NOT emitted individually but ARE now on screen as empty.
    std::copy(cells_.begin() + row_base, cells_.begin() + row_base + width_,
              current_buffer_.begin() + row_base);
  }

  // Funky set_cursor_colour (terminal.fky:1236-1248): OSC 12 with
  // "#RRGGBB" (2 hex digits per channel); emitted only when it differs
  // from the cursor colour currently set on the terminal.
  auto set_cursor_colour = [&](uint32_t color) {
                             if (hw_cursor_colour_.has_value() &&
                                 *hw_cursor_colour_ == color) return;
                             hw_cursor_colour_ = color;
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
                              if (!hw_cursor_colour_.has_value()) return;
                              hw_cursor_colour_.reset();
                              output << "\x1b]112\x07";
                            };

  // Funky $finish (terminal.fky:1277-1317): move the hardware cursor to
  // the DESIRED position (set by the application via set_cursor), set the
  // cursor colour for the cell under it, then emit visibility change only
  // if it differs from what is on screen.
  if (cursor_visible_) {
    move_to(cursor_x_, cursor_y_);

    // Funky cursor-colour logic (terminal.fky:1283-1290): over an EMPTY
    // cell use the cell's draw colour (OSC 12) so the block stays visible;
    // over a character cell reset to the terminal default (OSC 112).
    if (cursor_x_ >= 0 && cursor_x_ < width_ && cursor_y_ >= 0 &&
        cursor_y_ < height_) {
      const Cell& under = cells_[static_cast<std::size_t>(cursor_y_) * width_ +
                                 cursor_x_];
      if (under.is_empty()) {
        set_cursor_colour(under.fg_color);
      } else {
        auto_cursor_colour();
      }
    }

    if (cursor_visible_ != hw_cursor_visible_) {
      output << "\x1b[?25h";
      hw_cursor_visible_ = cursor_visible_;
    }
  } else if (cursor_visible_ != hw_cursor_visible_) {
    output << "\x1b[?25l";
    hw_cursor_visible_ = cursor_visible_;
  }

  // Commit tracking state: this is where the hardware cursor/colours now are.
  hw_cursor_x_ = current_x;
  hw_cursor_y_ = current_y;
  hw_draw_colour_ = current_draw_colour;
  hw_clear_colour_ = current_clear_colour;

  std::string out = output.str();
  if (!out.empty()) {
    io_.write(out);
  }
}

bool Terminal::is_input_terminal() const {
  return posix::is_terminal(opts_.input_fd);
}

bool Terminal::enter_raw_mode() {
  if (raw_mode_active_) {
    return true;  // Already in raw mode.
  }
  if (!is_input_terminal()) {
    return false;
  }

  try {
    terminal_attributes current =
      posix::terminal_attributes::get(opts_.input_fd);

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

    current.set(opts_.input_fd);
  } catch (const posix_error &) {
    return false;
  }

  raw_mode_active_ = true;
  // Save cursor position so we can restore it on exit.
  io_.write("\x1b[33s");  // DECSC - Save Cursor Position
  return true;
}

void Terminal::exit_raw_mode() {
  if (!raw_mode_active_) {
    return;
  }
  raw_mode_active_ = false;

  // Restore the saved device state (best effort).
  if (owns_device_state) {
    try {
      saved_termios.set(opts_.input_fd);
    } catch (const posix_error &) {
      // Best effort: still emit the visual restore sequences.
    }
  }
  owns_device_state = false;

  // Restore terminal appearance for a clean hand-back to the shell.
  // (Funky finalize, terminal.fky:950-955: restore cursor, default screen,
  // colours, reset CURSOR COLOUR via OSC 112, switch cursor on.)
  io_.write("\x1b[r");     // DECSTR - Reset Scroll Region
  io_.write("\x1b[0m");    // SGR Reset
  io_.write("\x1b]112\x07");  // OSC 112 - reset cursor colour to default
  io_.write("\x1b[u");     // DECRC - Restore Cursor Position
  io_.write("\x1b[?25h");  // Show cursor
}

// Funky style: visibility is desired state; render() emits the change
// (cursor_is_visible_of(terminal) vs current_buffer — terminal.fky:1292-1304).
void Terminal::show_cursor() { cursor_visible_ = true; }

void Terminal::hide_cursor() { cursor_visible_ = false; }

// ============================================================================
// Free helper functions (not lazy singletons - just convenience wrappers)
// ============================================================================

bool is_tty() { return posix::is_terminal(posix::stdin_fd); }

void get_terminal_size(int &width_out, int &height_out) {
  // Use stdin as the default terminal device
  resolve_size(posix::stdin_fd, width_out, height_out);
}

}  // namespace fkcpp::term

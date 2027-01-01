//
//  Tests for fkcpp::term rendering and input decoding — text attributes
//  (Cell state, Canvas drawing-state API, Terminal::update() toggle-pair
//  SGR emission) and mouse decoding (the
//  mixed chunk parser + the handler's wheel promotion). update() and the
//  parsers are PURE (no io, no PTY): a resized Terminal with drawn cells, or
//  recorded wire bytes, are the whole fixtures; hardware tracking resumes
//  across updates exactly as it does in an application loop. The exception:
//  test_failed_initialize_restores_termios — device-state restoration on a
//  failed initialize NEEDS a real PTY to observe (the exit protocol's
//  ::exit path never unwinds, so ~Terminal cannot compensate there).
//

#include <fkcpp/io_object.hpp>  // IoObject (the failed-initialize fixture)
#include <fkcpp/key_scan.hpp>   // create_key_events (wheel promotion)
#include <fkcpp/keys.hpp>       // KC, MouseEvent, extract_input_events
#include <fkcpp/posix.hpp>      // terminal_attributes, file_descriptor
#include <fkcpp/terminal.hpp>

#include <fcntl.h>   // O_RDWR, O_RDONLY (the PTY fixture)
#include <pty.h>     // posix_openpt/grantpt/unlockpt/ptsname
#include <unistd.h>  // open/close

#include <exception>
#include <iostream>
#include <string>

using fkcpp::term::text_attribute;

namespace {

int failures = 0;

void check(bool condition, const char *what) {
  if (condition) {
    std::cout << "ok   " << what << "\n";
  } else {
    std::cout << "FAIL " << what << "\n";
    ++failures;
  }
}

bool contains(const std::string &haystack, const std::string &needle) {
  return haystack.find(needle) != std::string::npos;
}

// ---------------------------------------------------------------------------
// Canvas side: the drawing-state API and cell-level attribute state.
void test_canvas_drawing_state() {
  fkcpp::term::Canvas canvas(10, 2);

  const uint16_t bold_italic =
      static_cast<uint16_t>(text_attribute::BOLD | text_attribute::ITALIC);
  canvas.set_text_attributes(text_attribute::BOLD | text_attribute::ITALIC);
  canvas.draw_text(0, 0, U"Hi");
  check(canvas.get_cell(0, 0).text_attributes == bold_italic &&
            canvas.get_cell(1, 0).text_attributes == bold_italic,
        "drawn cells carry the current attribute drawing state");
  check(canvas.get_cell(5, 0).text_attributes == 0, "undrawn cells stay plain");

  canvas.add_text_attributes(text_attribute::UNDERLINE);
  canvas.draw_text(0, 1, U"U");
  check(canvas.get_cell(0, 1).text_attributes ==
            (bold_italic | static_cast<uint16_t>(text_attribute::UNDERLINE)),
        "add_text_attributes ORs into the mask");

  canvas.clear_text_attributes();
  canvas.draw_text(1, 1, U"C");
  check(canvas.get_cell(1, 1).text_attributes == 0,
        "clear_text_attributes resets the mask");

  // Attribute-only differences participate in the cell equality that
  // Terminal::update() diffs on.
  fkcpp::term::Cell plain_cell(U'A', 0x000000, 0xFFFFFF);
  fkcpp::term::Cell styled_cell = plain_cell;
  styled_cell.text_attributes = static_cast<uint16_t>(text_attribute::BOLD);
  check(!(plain_cell == styled_cell),
        "operator== distinguishes an attribute-only difference");
}

// ---------------------------------------------------------------------------
// Emission side: toggle pairs across updates (Funky terminal.fky:1131-1190).
void test_attribute_emission_toggle_pairs() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 2);

  // First emission: tracking is undefined (a fresh Terminal starts with the
  // sentinels initialize() would set), so only the on-codes go out — and
  // colours come first, attribute codes after (Funky's order).
  terminal.set_text_attributes(text_attribute::BOLD | text_attribute::ITALIC);
  terminal.draw_text(0, 0, U"AB");
  const std::string first = terminal.update();
  check(contains(first, "\x1b[1m") && contains(first, "\x1b[3m"),
        "first emission sends on-codes for the set attributes");
  const auto colour_position = first.find("\x1b[38;2;");
  const auto bold_position = first.find("\x1b[1m");
  check(colour_position != std::string::npos &&
            bold_position != std::string::npos &&
            colour_position < bold_position,
        "colours are emitted before attribute codes (Funky order)");

  // Nothing changed: no output at all.
  check(terminal.update().empty(), "unchanged canvas emits nothing");

  // Addition: only the new attribute's on-code — never a blanket reset
  // (the colour-inversion lesson).
  terminal.set_text_attributes(text_attribute::BOLD | text_attribute::ITALIC |
                               text_attribute::UNDERLINE);
  terminal.draw_text(0, 0, U"AB");
  const std::string added = terminal.update();
  check(contains(added, "\x1b[4m") && !contains(added, "\x1b[0m"),
        "addition emits only the new attribute's on-code");

  // Removal: the off-codes of every cleared attribute (22/23/24).
  terminal.clear_text_attributes();
  terminal.draw_text(0, 0, U"AB");
  const std::string removed = terminal.update();
  check(contains(removed, "\x1b[22m") && contains(removed, "\x1b[23m") &&
            contains(removed, "\x1b[24m"),
        "removal emits the off-codes for cleared attributes");
}

// ---------------------------------------------------------------------------
// Reverse swaps fg/bg at emission time — cells keep semantic colours.
void test_reverse_swaps_colours() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 2);

  terminal.set_fg_color(fkcpp::term::RED);   // 0xFF0000
  terminal.set_bg_color(fkcpp::term::BLUE);  // 0x0000FF
  terminal.set_text_attributes(text_attribute::REVERSE);
  terminal.draw_text(0, 0, U"R");
  const std::string output = terminal.update();

  check(contains(output, "\x1b[38;2;0;0;255m"),
        "reverse emits the background colour as the draw colour");
  check(contains(output, "\x1b[48;2;255;0;0m"),
        "reverse emits the foreground colour as the clear colour");
  check(contains(output, "\x1b[7m"), "reverse emits its on-code");

  // Removing reverse restores the semantic order.
  terminal.clear_text_attributes();
  terminal.draw_text(0, 0, U"R");
  const std::string restored = terminal.update();
  check(contains(restored, "\x1b[27m"), "clearing reverse emits its off-code");
  check(contains(restored, "\x1b[38;2;255;0;0m") &&
            contains(restored, "\x1b[48;2;0;0;255m"),
        "the swap is undone: semantic colours are re-emitted");
}

// ---------------------------------------------------------------------------
// The trailing clear (CSI K) must respect MIXED backgrounds — Funky's
// find_last_non_empty_column counts a trailing space as empty only when it
// shares the row's LAST cell's clear colour (terminal.fky:1319-1327). The
// character-only adaptation wiped a scrollbar strip (track/knob bgs) after
// scheme-coloured content with one white-bg CSI K — the scrollbar defect
// caught on a real screen ("disturbed" display, scrollbars overwritten).
// Fixture: one row = text + white-bg empties, then a VERY_LIGHT_GREY-bg
// strip; the pin is byte-level (mutation-verified: it fails under the old
// character-only rule, passes with the restored one).
void test_trailing_clear_respects_mixed_backgrounds() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 1);

  // Row 0: "AB" at columns 0-1, white-bg empties through column 13, then
  // the strip: grey-bg empties at columns 14-19 (the row's LAST cell
  // defines Funky's trailing-colour reference).
  terminal.set_fg_color(fkcpp::term::BLACK);
  terminal.set_bg_color(fkcpp::term::WHITE);
  terminal.draw_text(0, 0, U"AB");
  terminal.clear_region(2, 0, 12, 1);
  terminal.set_bg_color(fkcpp::term::VERY_LIGHT_GREY);
  terminal.clear_region(14, 0, 6, 1);

  const std::string output = terminal.update();

  // Funky's rule puts last_column at 13 (the first trailing cell whose bg
  // differs from the row's last cell), so the CSI K clears ONLY the strip
  // — and runs in the STRIP's colour, never the content white.
  check(contains(output, "\x1b[48;2;224;224;224m\x1b[K"),
        "the trailing clear runs in the row's last-cell background "
        "(Funky's colour rule)");
  check(!contains(output, "\x1b[48;2;255;255;255m\x1b[K"),
        "no content-bg trailing clear over a mixed-background row — the "
        "strip keeps its colours");

  // The diff model holds: an unchanged canvas emits nothing.
  check(terminal.update().empty(),
        "the second pass emits nothing (diff model intact)");
}

// ---------------------------------------------------------------------------
// Wide-glyph continuation cells are NOT re-emitted: a width-2 glyph occupies
// its own cell plus the next one on the device, while the canvas keeps one
// cell per code point. When a tinted background makes the continuation cell
// differ from the pristine buffer (the title-row case), the emitter must
// skip it — emitting that space overwrites the glyph's right half, and the
// relative move computed from the canvas column drags every following glyph
// left (the wire showed ＋ CSI-D space space－ collapse).
void test_wide_glyph_continuation_skipped() {
  fkcpp::term::Terminal terminal;
  terminal.resize(20, 1);

  // A title-row-style tint across the row, a fullwidth glyph at column 5,
  // and content at columns 8-9.
  terminal.set_fg_color(fkcpp::term::BLACK);
  terminal.set_bg_color(0x00C0C0);
  terminal.clear_region(0, 0, 20, 1);
  terminal.draw_text(5, 0, std::u32string(1, U'\uff0b'));  // ＋
  terminal.draw_text(8, 0, U"ab");

  const std::string output = terminal.update();

  const auto glyph_at = output.find("\uff0b");
  check(glyph_at != std::string::npos, "the fullwidth glyph emits");
  if (glyph_at == std::string::npos) {
    return;
  }
  const auto text_at = output.find("ab", glyph_at);
  check(text_at != std::string::npos, "the following text emits too");
  if (text_at == std::string::npos) {
    return;
  }
  // The segment between the glyph's bytes and the text: a cursor step-back
  // here means the continuation cell was painted over the glyph's right
  // half (the pre-fix wire showed exactly ＋ CSI-D space ...).
  const std::string segment =
      output.substr(glyph_at + 3, text_at - glyph_at - 3);
  check(segment.find("\x1b[D") == std::string::npos,
        "no cursor step-back between the glyph and the next emission — "
        "the continuation cell is skipped, not painted over");

  // The diff model holds: an unchanged canvas emits nothing.
  check(terminal.update().empty(),
        "the second pass emits nothing (diff model intact)");
}

// ---------------------------------------------------------------------------
// Mouse decoding (B.2): the mixed chunk parser + the handler's wheel
// promotion (Funky events.fky:50-57). Sequences are the wire format the
// reporting modes deliver (`CSI < button;x;y M/m`, 1-based coordinates).
void test_mouse_decoding() {
  using fkcpp::term::extract_input_events;
  using fkcpp::term::mouse_button;

  const auto parse = [](const std::string &bytes) {
    return extract_input_events(reinterpret_cast<const uint8_t *>(bytes.data()),
                                bytes.size());
  };

  // A left press at column 5, row 7.
  auto events = parse("\x1b[<0;5;7M");
  check(events.size() == 1 && events[0]->type == fkcpp::io::mouse_event_type,
        "a mouse report decodes to exactly one mouse event");
  if (events.size() == 1) {
    const auto *mouse =
        static_cast<const fkcpp::term::MouseEvent *>(events[0].get());
    check(mouse->x == 5 && mouse->y == 7,
          "coordinates are the 1-based wire values");
    check(mouse->button == mouse_button::LEFT, "button code 0 is left");
    check(!mouse->released, "'M' final byte means press");
  }

  // 'm' final byte = release.
  events = parse("\x1b[<0;5;7m");
  check(events.size() == 1 &&
            static_cast<const fkcpp::term::MouseEvent *>(events[0].get())
                ->released,
        "'m' final byte decodes as release");

  // Middle (1) and right (2) buttons.
  events = parse("\x1b[<1;2;3M");
  check(events.size() == 1 &&
            static_cast<const fkcpp::term::MouseEvent *>(events[0].get())
                    ->button == mouse_button::MIDDLE,
        "button code 1 is middle");
  events = parse("\x1b[<2;2;3M");
  check(events.size() == 1 &&
            static_cast<const fkcpp::term::MouseEvent *>(events[0].get())
                    ->button == mouse_button::RIGHT,
        "button code 2 is right");

  // Wheel codes 64/65 (Funky convention) decode to wheel buttons.
  events = parse("\x1b[<64;3;2M");
  check(events.size() == 1 &&
            static_cast<const fkcpp::term::MouseEvent *>(events[0].get())
                    ->button == mouse_button::WHEEL_UP,
        "button code 64 is wheel up");
  events = parse("\x1b[<65;3;2M");
  check(events.size() == 1 &&
            static_cast<const fkcpp::term::MouseEvent *>(events[0].get())
                    ->button == mouse_button::WHEEL_DOWN,
        "button code 65 is wheel down");

  // SGR modifier bits ride on the button number (shift=*** alt=8,
  // ctrl=16) and are masked off — raw 9 is alt+middle.
  events = parse("\x1b[<4;1;1M");
  check(events.size() == 1 &&
            static_cast<const fkcpp::term::MouseEvent *>(events[0].get())
                    ->button == mouse_button::LEFT,
        "shift modifier bit is masked (raw 4 decodes left)");
  events = parse("\x1b[<9;1;1M");
  check(events.size() == 1 &&
            static_cast<const fkcpp::term::MouseEvent *>(events[0].get())
                    ->button == mouse_button::MIDDLE,
        "alt modifier bit is masked (raw 9 decodes middle)");

  // Mixed chunk: keys AND mouse in stream order (single-pass parity).
  events = parse("a\x1b[<0;1;2Mb");
  check(events.size() == 3 && events[0]->type == fkcpp::io::key_event_type &&
            events[1]->type == fkcpp::io::mouse_event_type &&
            events[2]->type == fkcpp::io::key_event_type,
        "interleaved input keeps its order");
  if (events.size() == 3) {
    const auto *first =
        static_cast<const fkcpp::term::KeyEvent *>(events[0].get());
    const auto *last =
        static_cast<const fkcpp::term::KeyEvent *>(events[2].get());
    check(first->code == 'a' && last->code == 'b',
          "the surrounding characters still decode");
  }

  // Button numbers that map to nothing (raw 3 is the X10-legacy release
  // code; with SGR reporting enabled it must not arrive) drop the whole
  // sequence — csi_table-miss parity — without disturbing neighbours.
  events = parse("x\x1b[<3;5;5My");
  check(events.size() == 2, "unmappable mouse buttons are dropped whole");
  if (events.size() == 2) {
    const auto *first =
        static_cast<const fkcpp::term::KeyEvent *>(events[0].get());
    check(first->code == 'x', "keys around a dropped report survive");
  }

  // Incomplete report at chunk end: dropped silently (chunk-pure contract).
  events = parse("\x1b[<0;5");
  check(events.empty(), "incomplete mouse reports are dropped");

  // extract_keys stays the key-only view of a mixed chunk.
  const std::string mixed = "\x1b[<0;1;2Mk";
  const auto keys_only = fkcpp::term::extract_keys(
      reinterpret_cast<const uint8_t *>(mixed.data()), mixed.size());
  check(keys_only.size() == 1 && keys_only[0].code == 'k',
        "extract_keys filters mouse events out");
}

// The handler promotes wheel codes to cursor keys (Funky events.fky:50-57)
// and passes clicks through as MouseEvents.
void test_wheel_promotion_in_handler() {
  const auto handle = [](const std::string &bytes) {
    fkcpp::io::read_event read;
    read.fd = fkcpp::posix::STDIN_FD;
    read.data = bytes;
    return fkcpp::term::create_key_events(read);
  };

  auto events = handle("\x1b[<64;3;2M");
  check(events.size() == 1 && events[0]->type == fkcpp::io::key_event_type,
        "wheel up is promoted to a key event");
  if (events.size() == 1) {
    const auto *key =
        static_cast<const fkcpp::term::KeyEvent *>(events[0].get());
    check(key->code == fkcpp::term::KC::CURSOR_UP,
          "wheel up becomes CURSOR_UP");
  }

  events = handle("\x1b[<65;3;2M");
  check(events.size() == 1 &&
            static_cast<const fkcpp::term::KeyEvent *>(events[0].get())->code ==
                fkcpp::term::KC::CURSOR_DOWN,
        "wheel down becomes CURSOR_DOWN");

  events = handle("\x1b[<0;3;2M");
  check(events.size() == 1 && events[0]->type == fkcpp::io::mouse_event_type,
        "a click passes through as a mouse event");
}

// ---------------------------------------------------------------------------
// The ONE device-state test in this file: a failed initialize must leave NO
// termios state behind. The setup escapes go through DIRECT io and can throw
// with raw mode already ACTIVE; initialize restores the saved attributes
// before the exception travels — the exit protocol terminates via ::exit,
// which never unwinds, so ~Terminal's safety net would not run on that path
// (and a plain return must not have to compensate either). Fixture: a real
// PTY slave as input (enter_raw_mode succeeds) and /dev/null opened
// READ-ONLY as output — every setup write fails with EBADF, exactly the
// window after raw mode.

void test_failed_initialize_restores_termios() {
  int master = ::posix_openpt(O_RDWR | O_NOCTTY);
  check(master >= 0, "posix_openpt");
  if (master < 0) {
    return;
  }
  ::grantpt(master);
  ::unlockpt(master);
  int slave = ::open(::ptsname(master), O_RDWR | O_NOCTTY);
  check(slave >= 0, "slave opened");
  if (slave < 0) {
    ::close(master);
    return;
  }

  // An output fd that cannot be written: /dev/null opened read-only —
  // every posix::write against it fails with EBADF.
  int dead_output = ::open("/dev/null", O_RDONLY);
  check(dead_output >= 0, "read-only output fd opened");

  const fkcpp::posix::file_descriptor slave_fd(slave);
  const fkcpp::posix::terminal_attributes before =
      fkcpp::posix::terminal_attributes::get(slave_fd);

  fkcpp::io::IoObject io;
  fkcpp::term::Terminal terminal;
  bool threw = false;
  try {
    terminal.initialize(io, slave_fd,
                        fkcpp::posix::file_descriptor(dead_output));
  } catch (const std::exception &) {
    threw = true;
  }
  check(threw, "initialize throws when a setup write fails");

  const fkcpp::posix::terminal_attributes after =
      fkcpp::posix::terminal_attributes::get(slave_fd);
  check(after.use_canonical_mode() == before.use_canonical_mode(),
        "canonical mode restored after the failed initialize");
  check(after.echo_characters() == before.echo_characters(),
        "echo restored after the failed initialize");

  ::close(dead_output);
  ::close(slave);
  ::close(master);
}

// ---------------------------------------------------------------------------
// The alternate screen on the wire (settled 2026-12-25: less/vim convention,
// ?1049h/?1049l — a deliberate departure from Funky's ?47h transcription).
// initialize() must switch to the private buffer FIRST (?1049h ahead of the
// clear), finalize() must switch back LAST (?1049l after every device
// reset) so the user's shell screen reappears intact. Fixture: a real PTY
// slave as input (enter_raw_mode needs a tty) and a pipe as output capture —
// the setup/teardown escapes are synchronous direct writes, so draining the
// pipe after each call sees exactly what went on the wire.

std::string drain_pipe(int fd) {
  // Non-blocking drain: everything written so far is already buffered.
  const int flags = ::fcntl(fd, F_GETFL, 0);
  ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  std::string out;
  char buf[4096];
  for (;;) {
    const ssize_t n = ::read(fd, buf, sizeof(buf));
    if (n <= 0) {
      break;  // EAGAIN: drained
    }
    out.append(buf, static_cast<std::size_t>(n));
  }
  return out;
}

void test_alternate_screen_wire_sequence() {
  int master = ::posix_openpt(O_RDWR | O_NOCTTY);
  check(master >= 0, "alternate-screen fixture: posix_openpt");
  if (master < 0) {
    return;
  }
  ::grantpt(master);
  ::unlockpt(master);
  int slave = ::open(::ptsname(master), O_RDWR | O_NOCTTY);
  check(slave >= 0, "alternate-screen fixture: slave opened");
  if (slave < 0) {
    ::close(master);
    return;
  }

  int pipe_fds[2];
  check(::pipe(pipe_fds) == 0, "alternate-screen fixture: pipe created");
  if (pipe_fds[0] < 0) {
    ::close(slave);
    ::close(master);
    return;
  }

  const fkcpp::posix::file_descriptor slave_fd(slave);
  const fkcpp::posix::file_descriptor out_fd(pipe_fds[1]);

  fkcpp::io::IoObject io;
  fkcpp::term::Terminal terminal;
  terminal.initialize(io, slave_fd, out_fd);

  const std::string init_output = drain_pipe(pipe_fds[0]);
  check(init_output.rfind("\x1b[?1049h", 0) == 0,
        "initialize switches to the alternate screen FIRST");
  const auto clear_position = init_output.find("\x1b[2J");
  const auto switch_position = init_output.find("\x1b[?1049h");
  check(clear_position != std::string::npos &&
            switch_position != std::string::npos &&
            switch_position < clear_position,
        "the screen switch precedes the clear (the clear hits the private"
        " buffer, never the user's screen)");

  terminal.finalize();
  const std::string fin_output = drain_pipe(pipe_fds[0]);
  check(contains(fin_output, "\x1b[?1049l"),
        "finalize switches back to the user's screen");
  check(fin_output.size() >= 8 &&
            fin_output.compare(fin_output.size() - 8, 8, "\x1b[?1049l") == 0,
        "the switch-back is the LAST sequence on the wire (every device"
        " state was already reset when the shell reappears)");

  ::close(pipe_fds[0]);
  ::close(pipe_fds[1]);
  ::close(slave);
  ::close(master);
}

}  // namespace

void test_ctrl_modifier_sequences() {
  using fkcpp::term::extract_input_events;

  const auto parse_key = [](const std::string &bytes) -> int {
    const auto events = extract_input_events(
        reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size());
    if (events.size() != 1 || events[0]->type != fkcpp::io::key_event_type) {
      return -1;
    }
    return static_cast<const fkcpp::term::KeyEvent *>(events[0].get())->code;
  };

  // The CTRL modifier family — Funky's keys.fky:90-95 and :110-113,
  // transcribed. Without these mappings the WM's jump-to-top/bottom
  // (CTRL_HOME/END) and the ctrl-cursor moves are unreachable from a real
  // terminal: the codes exist and the WM tests synthesize them, but no
  // scanner path produced them.
  check(parse_key("\x1b[1;5H") == fkcpp::term::KC::CTRL_HOME,
        "ctrl+home decodes to CTRL_HOME");
  check(parse_key("\x1b[1;5F") == fkcpp::term::KC::CTRL_END,
        "ctrl+end decodes to CTRL_END");
  check(parse_key("\x1b[1;5A") == fkcpp::term::KC::CTRL_CURSOR_UP &&
            parse_key("\x1b[1;5B") == fkcpp::term::KC::CTRL_CURSOR_DOWN &&
            parse_key("\x1b[1;5C") == fkcpp::term::KC::CTRL_CURSOR_RIGHT &&
            parse_key("\x1b[1;5D") == fkcpp::term::KC::CTRL_CURSOR_LEFT,
        "the ctrl-cursor family decodes");
  check(parse_key("\x1b[1;5P") == fkcpp::term::KC::CTRL_F1 &&
            parse_key("\x1b[1;5S") == fkcpp::term::KC::CTRL_F4,
        "the ctrl-F family decodes");

  // The bare forms keep their plain meanings (no regression).
  check(parse_key("\x1b[H") == fkcpp::term::KC::HOME &&
            parse_key("\x1b[F") == fkcpp::term::KC::END,
        "bare home/end still decode plainly");
}

int main() {
  std::cout << "fkcpp::term rendering and input tests\n";
  test_canvas_drawing_state();
  test_attribute_emission_toggle_pairs();
  test_reverse_swaps_colours();
  test_trailing_clear_respects_mixed_backgrounds();
  test_wide_glyph_continuation_skipped();
  test_mouse_decoding();
  test_ctrl_modifier_sequences();
  test_wheel_promotion_in_handler();
  test_failed_initialize_restores_termios();
  test_alternate_screen_wire_sequence();

  if (failures == 0) {
    std::cout << "\nall terminal tests passed\n";
    return 0;
  }
  std::cout << "\n" << failures << " test(s) FAILED\n";
  return 1;
}
#include <fkcpp/keys.hpp>
#include <fkcpp/unicode.hpp>  // char_width / combining detection

#include <cstdlib>  // atoi for mouse-report field decoding
#include <memory>
#include <optional>
#include <unicode/uchar.h>  // ICU combining detection

namespace fkcpp::term {

namespace {

// Control-character map (0x00..0x1A) matching Python's CTRL_KEYS.
const Key kControlKeys[0x1B] = {
    KC::CTRL_SPACE,      // 0x00
    KC::CTRL_A,          // 0x01
    KC::CTRL_B,          // 0x02
    KC::CTRL_C,          // 0x03
    KC::CTRL_D,          // 0x04
    KC::CTRL_E,          // 0x05
    KC::CTRL_F,          // 0x06
    KC::CTRL_G,          // 0x07
    KC::CTRL_BACKSPACE,  // 0x08
    KC::TABULATOR,       // 0x09
    KC::CTRL_J,          // 0x0A
    KC::CTRL_K,          // 0x0B
    KC::CTRL_L,          // 0x0C
    KC::CTRL_M,          // 0x0D
    KC::CTRL_N,          // 0x0E
    KC::CTRL_O,          // 0x0F
    KC::CTRL_P,          // 0x10
    KC::CTRL_Q,          // 0x11
    KC::CTRL_R,          // 0x12
    KC::CTRL_S,          // 0x13
    KC::CTRL_T,          // 0x14
    KC::CTRL_U,          // 0x15
    KC::CTRL_V,          // 0x16
    KC::CTRL_W,          // 0x17
    KC::CTRL_X,          // 0x18
    KC::CTRL_Y,          // 0x19
    KC::CTRL_Z,          // 0x1A
};

// Simple escape sequences: (sequence-without-ESC -> key), first match wins.
const std::pair<std::string_view, Key> kSimpleEscapeSequences[] = {
    {" ", KC::ALT_SPACE},     {"\r", KC::ALT_RETURN},
    {"\x01", KC::CTRL_ALT_A}, {"\x02", KC::CTRL_ALT_B},
    {"\x03", KC::CTRL_ALT_C}, {"\x04", KC::CTRL_ALT_D},
    {"\x05", KC::CTRL_ALT_E}, {"\x06", KC::CTRL_ALT_F},
    {"\x07", KC::CTRL_ALT_G}, {"\t", KC::CTRL_ALT_I},
    {"\n", KC::CTRL_ALT_J},   {"\x0b", KC::CTRL_ALT_K},
    {"\x0c", KC::CTRL_ALT_L}, {"OA", KC::CURSOR_UP},
    {"OB", KC::CURSOR_DOWN},  {"OC", KC::CURSOR_RIGHT},
    {"OD", KC::CURSOR_LEFT},  {"OF", KC::END},
    {"OH", KC::HOME},         {"OP", KC::F1},
    {"OQ", KC::F2},           {"OR", KC::F3},
    {"OS", KC::F4},           {"a", KC::ALT_A},
    {"b", KC::ALT_B},         {"c", KC::ALT_C},
    {"d", KC::ALT_D},         {"e", KC::ALT_E},
    {"f", KC::ALT_F},         {"g", KC::ALT_G},
    {"h", KC::ALT_H},         {"i", KC::ALT_I},
    {"j", KC::ALT_J},         {"k", KC::ALT_K},
    {"l", KC::ALT_L},         {"m", KC::ALT_M},
    {"n", KC::ALT_N},         {"o", KC::ALT_O},
    {"p", KC::ALT_P},         {"q", KC::ALT_Q},
    {"r", KC::ALT_R},         {"s", KC::ALT_S},
    {"t", KC::ALT_T},         {"u", KC::ALT_U},
    {"v", KC::ALT_V},         {"w", KC::ALT_W},
    {"x", KC::ALT_X},         {"y", KC::ALT_Y},
    {"z", KC::ALT_Z},         {"\x7f", KC::ALT_BACKSPACE},
};

// CSI sequences (body between ESC[ and the final byte -> key).
const std::pair<std::string_view, Key> kCsiSequences[] = {
    {"A", KC::CURSOR_UP},
    {"B", KC::CURSOR_DOWN},
    {"C", KC::CURSOR_RIGHT},
    {"D", KC::CURSOR_LEFT},
    {"F", KC::END},
    {"4~", KC::END},  // for the "screen" utility
    {"H", KC::HOME},
    {"1~", KC::HOME},  // for the "screen" utility
    {"2~", KC::INSERT},
    {"3~", KC::DELETE},
    {"5~", KC::PAGE_UP},
    {"6~", KC::PAGE_DOWN},
    {"15~", KC::F5},
    {"17~", KC::F6},
    {"18~", KC::F7},
    {"19~", KC::F8},
    {"20~", KC::F9},
    {"21~", KC::F10},
    {"23~", KC::F11},
    {"24~", KC::F12},
    {"Z", KC::SHIFT_TABULATOR},
    {"1;2A", KC::SHIFT_CURSOR_UP},
    {"1;2B", KC::SHIFT_CURSOR_DOWN},
    {"1;2C", KC::SHIFT_CURSOR_RIGHT},
    {"1;2D", KC::SHIFT_CURSOR_LEFT},
    {"1;2F", KC::SHIFT_END},
    {"1;2H", KC::SHIFT_HOME},
    // The CTRL modifier family — Funky's keys.fky:90-95 and :110-113,
    // transcribed. Without it the WM's move_top/move_bottom (CTRL_HOME/
    // CTRL_END — jump to text start/end) and the ctrl-cursor moves are
    // unreachable from a real terminal: the codes exist and the unit
    // tests synthesize them, but no scanner path ever produced them.
    // pyterm maps the same sequences (pyterm/keys.py).
    {"1;5A", KC::CTRL_CURSOR_UP},
    {"1;5B", KC::CTRL_CURSOR_DOWN},
    {"1;5C", KC::CTRL_CURSOR_RIGHT},
    {"1;5D", KC::CTRL_CURSOR_LEFT},
    {"1;5F", KC::CTRL_END},
    {"1;5H", KC::CTRL_HOME},
    {"1;5P", KC::CTRL_F1},
    {"1;5Q", KC::CTRL_F2},
    {"1;5R", KC::CTRL_F3},
    {"1;5S", KC::CTRL_F4},
    {"5;2~", KC::SHIFT_PAGE_UP},
    {"6;2~", KC::SHIFT_PAGE_DOWN},
    {"3;2~", KC::SHIFT_DELETE},
    {"1;2P", KC::SHIFT_F1},
    {"1;2Q", KC::SHIFT_F2},
    {"1;2R", KC::SHIFT_F3},
    {"1;2S", KC::SHIFT_F4},
    {"15;2~", KC::SHIFT_F5},
    {"17;2~", KC::SHIFT_F6},
    {"18;2~", KC::SHIFT_F7},
    {"19;2~", KC::SHIFT_F8},
    {"20;2~", KC::SHIFT_F9},
    {"21;2~", KC::SHIFT_F10},
    {"23;2~", KC::SHIFT_F11},
    {"24;2~", KC::SHIFT_F12},
};

bool is_csi_terminator(char ch) {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '~';
}

// Decode the raw SGR/X10 button field to a semantic button. Modifier bits
// (SGR 1006: shift=*** alt=8, ctrl=16) ride on top of the button number
// and are masked off — with 1006 enabled every click can carry them.
// Wheel codes 64/65 follow Funky's convention (events.fky:52-55). Unknown
// numbers yield nullopt: the caller drops the whole sequence, exactly like
// a csi_table miss (Funky add_csi_key semantics).
std::optional<mouse_button> decode_mouse_button(int raw_button) {
  switch (raw_button & ~28) {  // ~28 clears the shift/alt/ctrl bits
    case 0:
      return mouse_button::LEFT;
    case 1:
      return mouse_button::MIDDLE;
    case 2:
      return mouse_button::RIGHT;
    case 64:
      return mouse_button::WHEEL_UP;
    case 65:
      return mouse_button::WHEEL_DOWN;
    default:
      return std::nullopt;
  }
}

// Decode a complete mouse-report body: "<button;x;y" plus the final byte
// 'M' (press/motion) or 'm' (release) — Funky's $add_csi_key '<' branch
// (keys.fky). Coordinates stay 1-based exactly as the wire delivers them;
// applications convert to their own geometry. Malformed bodies yield
// nullptr — dropped whole like any unknown CSI sequence.
std::unique_ptr<MouseEvent> parse_mouse_report(const std::string& body) {
  const char final_byte = body.back();
  if (final_byte != 'M' && final_byte != 'm') {
    return nullptr;
  }

  // Strip the '<' prefix and the final byte; the fields are button;x;y.
  const std::string fields = body.substr(1, body.size() - 2);
  const std::size_t first_separator = fields.find(';');
  if (first_separator == std::string::npos) {
    return nullptr;
  }
  const std::size_t second_separator = fields.find(';', first_separator + 1);
  if (second_separator == std::string::npos) {
    return nullptr;
  }

  // atoi needs NUL-terminated text — the substrings are copies, so their
  // c_str() is safe for the full expressions they live in.
  const int raw_button = std::atoi(fields.substr(0, first_separator).c_str());
  const int column = std::atoi(
      fields.substr(first_separator + 1, second_separator - first_separator - 1)
          .c_str());
  const int row = std::atoi(fields.substr(second_separator + 1).c_str());

  const auto button = decode_mouse_button(raw_button);
  if (!button.has_value()) {
    return nullptr;
  }

  auto mouse_event = std::make_unique<MouseEvent>();
  mouse_event->x = column;
  mouse_event->y = row;
  mouse_event->button = *button;
  mouse_event->released = final_byte == 'm';
  return mouse_event;
}

bool is_combining_code_point(char32_t code_point) {
  UCharCategory category = static_cast<UCharCategory>(u_charType(code_point));
  return category == U_NON_SPACING_MARK ||
         category == U_COMBINING_SPACING_MARK || category == U_ENCLOSING_MARK;
}

// Internal parse engine — the config holder for the pure chunk parser.
// NOT part of the public API: applications use extract_keys() directly or
// register the create_key_events() io handler (key_scan.hpp). There is no
// state across feed() calls by design (Funky keys.fky extract_keys parity;
// Settled 2026-12-19 — scanner state caused the ESCAPE-detection
// failures); backspace_character is configuration, not parse state.
class KeyScanner {
 public:
  explicit KeyScanner(char32_t initial_backspace_character = 0x7F);

  // Parse one raw chunk into MIXED events (keys + mouse), in stream order —
  // Funky's single-pass model (extract_keys yields the tuples; the event
  // layer promotes them). Chunk-pure.
  std::vector<std::unique_ptr<io::event>> scan(const uint8_t* data,
                                               std::size_t length);

  // Key-only view of one chunk (compatibility: the pre-mouse public API).
  std::vector<KeyEvent> feed(const uint8_t* data, std::size_t length);

 private:
  std::optional<KeyEvent> process_regular_char(char32_t code_point);

  // Try to parse an escape sequence starting at pos (which points to ESC).
  // On success sets *consumed to the number of code points the sequence
  // occupies (ESC included) and returns the event. On failure (incomplete
  // or unknown) returns nullopt; the caller then emits ESCAPE and consumes
  // just the ESC (Funky behaviour for a bare ESC).
  std::optional<std::unique_ptr<io::event>> try_parse_escape_sequence(
      const std::u32string& text, std::size_t pos, std::size_t* consumed) const;

  // Try to parse a CSI sequence (ESC [ ... final-byte), INCLUDING mouse
  // reports (`CSI < b;x;y M/m`). Same contract: on success *consumed covers
  // ESC '[' body terminator.
  std::optional<std::unique_ptr<io::event>> try_parse_csi_sequence(
      const std::u32string& text, std::size_t pos, std::size_t* consumed) const;

  // Look up a complete CSI body; returns the key plus window dims for
  // NEW_WINDOW_SIZE.
  Key resolve_csi_sequence(std::string_view seq_body, int* out_width,
                           int* out_height) const;

  char32_t backspace_character;
};

KeyScanner::KeyScanner(char32_t initial_backspace_character)
    : backspace_character(initial_backspace_character) {}

std::vector<std::unique_ptr<io::event>> KeyScanner::scan(const uint8_t* data,
                                                         std::size_t length) {
  // Funky model (keys.fky extract_keys): process the entire input chunk
  // independently — no persistent escape state across calls. If a sequence
  // is incomplete at the end of this chunk it is dropped (terminals reliably
  // send complete escape sequences per read). CRITICAL: every consumed
  // character MUST advance the scan position — an unknown-but-complete
  // sequence is dropped WHOLE (Funky's add_csi_key consumes the range, then
  // pushes only if the table has an entry); a bare ESC becomes ESCAPE.

  // Decode UTF-8 bytes into code points.
  const std::u32string text = fkcpp::unicode::decode(data, length);

  std::vector<std::unique_ptr<io::event>> events;

  std::size_t i = 0;
  while (i < text.size()) {
    char32_t code_point = text[i];

    // Check for escape sequence start
    if (code_point == 0x1B) {
      // Try to parse escape sequence from remaining input
      std::size_t consumed = 1;
      std::optional<std::unique_ptr<io::event>> event =
          try_parse_escape_sequence(text, i, &consumed);
      if (event.has_value()) {
        events.push_back(std::move(*event));
        i += consumed;  // advance past the whole sequence
      } else if (consumed == 1) {
        // Bare ESC or unknown non-CSI follower — Funky emits ESCAPE for the
        // ESC and re-processes the next character as its own input.
        events.push_back(std::make_unique<KeyEvent>(KC::ESCAPE));
        ++i;
      } else {
        // Complete-but-unknown CSI (Funky: csi_table miss pushes nothing)
        // or incomplete at end of chunk (Funky: "i > len -> keys") —
        // dropped silently, whole.
        i += consumed;
      }
      continue;
    }

    // Regular character
    std::optional<KeyEvent> key_event = process_regular_char(code_point);
    if (key_event.has_value()) {
      events.push_back(std::make_unique<KeyEvent>(std::move(*key_event)));
    }
    ++i;
  }

  return events;
}

std::vector<KeyEvent> KeyScanner::feed(const uint8_t* data,
                                       std::size_t length) {
  std::vector<KeyEvent> keys;
  for (auto& event : scan(data, length)) {
    if (event->type == io::key_event_type) {
      keys.push_back(*static_cast<KeyEvent*>(event.get()));
    }
  }
  return keys;
}

std::optional<KeyEvent> KeyScanner::process_regular_char(char32_t code_point) {
  if (code_point == '\r') {
    return KeyEvent(KC::RETURN);
  }
  if (code_point == backspace_character) {
    return KeyEvent(KC::BACKSPACE);
  }
  // Terminals that swap BACKSPACE and CTRL_BACKSPACE.
  if (code_point == 0x7F) {
    return KeyEvent(KC::CTRL_BACKSPACE);
  }
  if (code_point == 0x1B) {
    // Should not reach here — feed() handles ESC before calling this
    return std::nullopt;
  }

  // Control characters 0x00..0x1A map to CTRL_KEYS.
  if (code_point <= 0x1A) {
    return KeyEvent(kControlKeys[code_point]);
  }

  // Skip unprintable and zero-width combining characters.
  if (code_point < ' ') {
    return std::nullopt;
  }
  if (is_combining_code_point(code_point)) {
    return std::nullopt;
  }

  return KeyEvent(code_point);
}

// Try to parse an escape sequence starting at position `pos` (which points to
// ESC). On success sets *consumed (code points, ESC included) and returns the
// key. On nullopt: either incomplete at end of chunk (consumed set to the rest,
// caller drops silently — Funky: "i > len -> keys") or a bare ESC / unknown
// non-CSI sequence (consumed = 1, caller emits ESCAPE and re-processes the
// follower — Funky's escape_sequences mismatch path).
std::optional<std::unique_ptr<io::event>> KeyScanner::try_parse_escape_sequence(
    const std::u32string& text, std::size_t pos, std::size_t* consumed) const {
  // pos points to ESC (0x1B). Look at what follows.
  if (pos + 1 >= text.size()) {
    *consumed = 1;  // bare ESC at end of chunk -> caller emits ESCAPE
    return std::nullopt;
  }

  char32_t next = text[pos + 1];

  // CSI sequence: ESC [ ...
  if (next == '[') {
    return try_parse_csi_sequence(text, pos, consumed);
  }

  // Simple escape sequences: ESC + one or two chars
  std::string seq;
  seq += static_cast<char>(next);

  // Check single-char sequences first
  for (const auto& entry : kSimpleEscapeSequences) {
    if (entry.first.size() == 1 && entry.first[0] == seq[0]) {
      *consumed = 2;  // ESC + char
      return std::make_unique<KeyEvent>(entry.second);
    }
  }

  // Check two-char sequences if available
  if (pos + 2 < text.size()) {
    seq += static_cast<char>(text[pos + 2]);
    for (const auto& entry : kSimpleEscapeSequences) {
      if (entry.first == seq) {
        *consumed = 3;  // ESC + two chars
        return std::make_unique<KeyEvent>(entry.second);
      }
    }
  }

  // Unknown or incomplete simple sequence: caller emits ESCAPE for the ESC
  // and processes the follower as its own input (Funky behaviour).
  *consumed = 1;
  return std::nullopt;
}

// Try to parse a CSI sequence (ESC [ ... final-byte).
// Funky add_csi_key semantics: the sequence is consumed WHOLE once the
// terminator is found — known bodies resolve to a key, unknown bodies are
// dropped silently (no ESCAPE). Incomplete at end of chunk: everything
// remaining is dropped silently.
std::optional<std::unique_ptr<io::event>> KeyScanner::try_parse_csi_sequence(
    const std::u32string& text, std::size_t pos, std::size_t* consumed) const {
  // pos points to ESC, pos+1 should be '['
  if (pos + 2 >= text.size()) {
    *consumed = text.size() - pos;  // incomplete: drop the remainder
    return std::nullopt;
  }

  // Collect characters until we hit a CSI terminator
  std::string body;
  std::size_t i = pos + 2;  // skip ESC and '['

  while (i < text.size()) {
    char32_t ch = text[i];
    body += static_cast<char>(ch);

    if (is_csi_terminator(static_cast<char>(ch))) {
      // Sequence complete — consume through the terminator, whatever the
      // outcome of the table lookup.
      *consumed = i - pos + 1;

      // Mouse report first (Funky's '<' branch in add_csi_key):
      // "<button;x;y" with final byte M (press/motion) or m (release).
      // Malformed bodies fall through to the key path and drop there.
      if (body.starts_with("<")) {
        if (auto mouse_event = parse_mouse_report(body)) {
          return mouse_event;
        }
      }

      int width = 0, height = 0;
      Key key = resolve_csi_sequence(body, &width, &height);

      if (key == KC::NEW_WINDOW_SIZE) {
        auto key_event = std::make_unique<KeyEvent>(KC::NEW_WINDOW_SIZE);
        key_event->window_width = width;
        key_event->window_height = height;
        return key_event;
      }

      if (key != 0) {
        return std::make_unique<KeyEvent>(key);
      }

      // Unknown CSI sequence — dropped silently (Funky: csi_table lookup
      // miss pushes nothing; the range was already consumed).
      return std::nullopt;
    }

    ++i;
  }

  // Ran out of input before terminator — incomplete: drop the remainder.
  *consumed = text.size() - pos;
  return std::nullopt;
}

Key KeyScanner::resolve_csi_sequence(std::string_view seq_body, int* out_width,
                                     int* out_height) const {
  // Window-size report: "8;<height>;<width>t"
  if (seq_body.starts_with("8;") && seq_body.ends_with("t")) {
    std::string_view middle = seq_body.substr(2, seq_body.size() - 3);
    std::size_t sep = middle.find(';');
    if (sep != std::string_view::npos) {
      *out_height = std::atoi(middle.substr(0, sep).data());
      *out_width = std::atoi(middle.substr(sep + 1).data());
      return KC::NEW_WINDOW_SIZE;
    }
  }
  for (const auto& entry : kCsiSequences) {
    if (seq_body == entry.first) {
      return entry.second;
    }
  }
  return 0;  // unknown sequences are dropped silently
}

}  // namespace

std::vector<KeyEvent> extract_keys(const uint8_t* data, std::size_t length,
                                   char32_t backspace_character) {
  KeyScanner scanner(backspace_character);
  return scanner.feed(data, length);
}

std::vector<std::unique_ptr<io::event>> extract_input_events(
    const uint8_t* data, std::size_t length, char32_t backspace_character) {
  KeyScanner scanner(backspace_character);
  return scanner.scan(data, length);
}

}  // namespace fkcpp::term

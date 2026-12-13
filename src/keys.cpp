#include <fkcpp/keys.hpp>
#include <fkcpp/unicode.hpp>   // char_width / combining detection

#include <optional>
#include <unicode/uchar.h>       // ICU combining detection



namespace fkcpp::term {

namespace {

// Control-character map (0x00..0x1A) matching Python's CTRL_KEYS.
const Key kControlKeys[0x1B] = {
    Key::CTRL_SPACE,         // 0x00
    Key::CTRL_A,             // 0x01
    Key::CTRL_B,             // 0x02
    Key::CTRL_C,             // 0x03
    Key::CTRL_D,             // 0x04
    Key::CTRL_E,             // 0x05
    Key::CTRL_F,             // 0x06
    Key::CTRL_G,             // 0x07
    Key::CTRL_BACKSPACE,     // 0x08
    Key::TABULATOR,          // 0x09
    Key::CTRL_J,             // 0x0A
    Key::CTRL_K,             // 0x0B
    Key::CTRL_L,             // 0x0C
    Key::CTRL_M,             // 0x0D
    Key::CTRL_N,             // 0x0E
    Key::CTRL_O,             // 0x0F
    Key::CTRL_P,             // 0x10
    Key::CTRL_Q,             // 0x11
    Key::CTRL_R,             // 0x12
    Key::CTRL_S,             // 0x13
    Key::CTRL_T,             // 0x14
    Key::CTRL_U,             // 0x15
    Key::CTRL_V,             // 0x16
    Key::CTRL_W,             // 0x17
    Key::CTRL_X,             // 0x18
    Key::CTRL_Y,             // 0x19
    Key::CTRL_Z,             // 0x1A
};

// Simple escape sequences: (sequence-without-ESC -> key), first match wins.
const std::pair<std::string_view, Key> kSimpleEscapeSequences[] = {
    {" ",   Key::ALT_SPACE},
    {"\r",  Key::ALT_RETURN},
    {"\x01", Key::CTRL_ALT_A},
    {"\x02", Key::CTRL_ALT_B},
    {"\x03", Key::CTRL_ALT_C},
    {"\x04", Key::CTRL_ALT_D},
    {"\x05", Key::CTRL_ALT_E},
    {"\x06", Key::CTRL_ALT_F},
    {"\x07", Key::CTRL_ALT_G},
    {"\t",   Key::CTRL_ALT_I},
    {"\n",   Key::CTRL_ALT_J},
    {"\x0b", Key::CTRL_ALT_K},
    {"\x0c", Key::CTRL_ALT_L},
    {"OA",   Key::CURSOR_UP},
    {"OB",   Key::CURSOR_DOWN},
    {"OC",   Key::CURSOR_RIGHT},
    {"OD",   Key::CURSOR_LEFT},
    {"OF",   Key::END},
    {"OH",   Key::HOME},
    {"OP",   Key::F1},
    {"OQ",   Key::F2},
    {"OR",   Key::F3},
    {"OS",   Key::F4},
    {"a",    Key::ALT_A},
    {"b",    Key::ALT_B},
    {"c",    Key::ALT_C},
    {"d",    Key::ALT_D},
    {"e",    Key::ALT_E},
    {"f",    Key::ALT_F},
    {"g",    Key::ALT_G},
    {"h",    Key::ALT_H},
    {"i",    Key::ALT_I},
    {"j",    Key::ALT_J},
    {"k",    Key::ALT_K},
    {"l",    Key::ALT_L},
    {"m",    Key::ALT_M},
    {"n",    Key::ALT_N},
    {"o",    Key::ALT_O},
    {"p",    Key::ALT_P},
    {"q",    Key::ALT_Q},
    {"r",    Key::ALT_R},
    {"s",    Key::ALT_S},
    {"t",    Key::ALT_T},
    {"u",    Key::ALT_U},
    {"v",    Key::ALT_V},
    {"w",    Key::ALT_W},
    {"x",    Key::ALT_X},
    {"y",    Key::ALT_Y},
    {"z",    Key::ALT_Z},
    {"\x7f", Key::ALT_BACKSPACE},
};

// CSI sequences (body between ESC[ and the final byte -> key).
const std::pair<std::string_view, Key> kCsiSequences[] = {
    {"A",     Key::CURSOR_UP},
    {"B",     Key::CURSOR_DOWN},
    {"C",     Key::CURSOR_RIGHT},
    {"D",     Key::CURSOR_LEFT},
    {"F",     Key::END},
    {"4~",    Key::END},        // for the "screen" utility
    {"H",     Key::HOME},
    {"1~",    Key::HOME},       // for the "screen" utility
    {"2~",    Key::INSERT},
    {"3~",    Key::DELETE},
    {"5~",    Key::PAGE_UP},
    {"6~",    Key::PAGE_DOWN},
    {"15~",   Key::F5},
    {"17~",   Key::F6},
    {"18~",   Key::F7},
    {"19~",   Key::F8},
    {"20~",   Key::F9},
    {"21~",   Key::F10},
    {"23~",   Key::F11},
    {"24~",   Key::F12},
    {"Z",     Key::SHIFT_TABULATOR},
    {"1;2A",  Key::SHIFT_CURSOR_UP},
    {"1;2B",  Key::SHIFT_CURSOR_DOWN},
    {"1;2C",  Key::SHIFT_CURSOR_RIGHT},
    {"1;2D",  Key::SHIFT_CURSOR_LEFT},
    {"1;2F",  Key::SHIFT_END},
    {"1;2H",  Key::SHIFT_HOME},
    {"5;2~",  Key::SHIFT_PAGE_UP},
    {"6;2~",  Key::SHIFT_PAGE_DOWN},
    {"3;2~",  Key::SHIFT_DELETE},
    {"1;2P",  Key::SHIFT_F1},
    {"1;2Q",  Key::SHIFT_F2},
    {"1;2R",  Key::SHIFT_F3},
    {"1;2S",  Key::SHIFT_F4},
    {"15;2~", Key::SHIFT_F5},
    {"17;2~", Key::SHIFT_F6},
    {"18;2~", Key::SHIFT_F7},
    {"19;2~", Key::SHIFT_F8},
    {"20;2~", Key::SHIFT_F9},
    {"21;2~", Key::SHIFT_F10},
    {"23;2~", Key::SHIFT_F11},
    {"24;2~", Key::SHIFT_F12},
};

bool is_csi_terminator(char ch) {
  return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '~';
}

bool is_combining_code_point(char32_t cp) {
  UCharCategory category = static_cast<UCharCategory>(u_charType(cp));
  return category == U_NON_SPACING_MARK ||
         category == U_COMBINING_SPACING_MARK ||
         category == U_ENCLOSING_MARK;
}

}  // namespace

KeyScanner::KeyScanner(char32_t backspace_character)
    : backspace_character_(backspace_character) {}

std::vector<KeyEvent> KeyScanner::feed(const uint8_t* data, std::size_t length) {
  std::vector<KeyEvent> keys;

  // Decode UTF-8 bytes into code points, processing each.
  const std::u32string text = fkcpp::unicode::decode(data, length);
  for (const char32_t code_point : text) {
    if (expecting_escape_) {
      std::optional<KeyEvent> event = process_esc_char(code_point);
      if (event.has_value()) {
        keys.push_back(std::move(*event));
      }
      continue;
    }

    std::optional<KeyEvent> event = process_regular_char(code_point);
    if (event.has_value()) {
      keys.push_back(std::move(*event));
    }
  }
  return keys;
}

std::optional<KeyEvent> KeyScanner::process_regular_char(char32_t code_point) {
  if (code_point == '\r') {
    return KeyEvent::make_symbolic(Key::RETURN);
  }
  if (code_point == backspace_character_) {
    return KeyEvent::make_symbolic(Key::BACKSPACE);
  }
  // Terminals that swap BACKSPACE and CTRL_BACKSPACE.
  if (code_point == 0x7F) {
    return KeyEvent::make_symbolic(Key::CTRL_BACKSPACE);
  }
  if (code_point == 0x1B) {
    expecting_escape_ = true;
    escape_buffer_.clear();
    in_csi_mode_ = false;
    return std::nullopt;   // no event yet; awaiting continuation
  }

  // Control characters 0x00..0x1A map to CTRL_KEYS.
  if (code_point <= 0x1A) {
    return KeyEvent::make_symbolic(kControlKeys[code_point]);
  }

  // Skip unprintable and zero-width combining characters.
  if (code_point < ' ') {
    return std::nullopt;
  }
  if (is_combining_code_point(code_point)) {
    return std::nullopt;
  }

  return KeyEvent::make_printable(code_point);
}

std::optional<KeyEvent> KeyScanner::process_esc_char(char32_t code_point) {
  escape_buffer_ += static_cast<char>(code_point);

  // CSI mode: ESC [ params final-byte. Once '[' is seen with at least one more
  // character, keep collecting until the terminator byte arrives.
  bool is_csi = in_csi_mode_ ||
                (escape_buffer_.size() >= 2 && escape_buffer_[0] == '[');
  if (is_csi) {
    in_csi_mode_ = true;
    if (is_csi_terminator(escape_buffer_.back())) {
      // Sequence complete: drop the leading '[' and resolve.
      std::string_view body =
          std::string_view(escape_buffer_).substr(1);
      int width = 0, height = 0;
      Key key = resolve_csi_sequence(body, &width, &height);
      if (key == Key::NEW_WINDOW_SIZE) {
        expecting_escape_ = false;   // sequence complete
        return KeyEvent::make_window_size(width, height);
      }
      // Clear state even when the sequence is unknown so we stay in sync.
      escape_buffer_.clear();
      in_csi_mode_ = false;
      expecting_escape_ = false;   // sequence complete
      if (key != Key::NONE) {
        return KeyEvent::make_symbolic(key);
      }
      return std::nullopt;   // unrecognised CSI: drop
    }
    return std::nullopt;   // still collecting parameters
  }

  // Simple sequences (ESC + char(s)): ALT keys, app-mode arrows OA..OS.
  for (const auto& entry : kSimpleEscapeSequences) {
    if (escape_buffer_ == entry.first) {
      escape_buffer_.clear();
      in_csi_mode_ = false;
      expecting_escape_ = false;   // sequence complete
      return KeyEvent::make_symbolic(entry.second);
    }
  }

  // The longest simple pattern is 2 chars; beyond that nothing can match.
  if (escape_buffer_.size() < 2) {
    return std::nullopt;   // may still become e.g. "OA"
  }
  escape_buffer_.clear();
  in_csi_mode_ = false;
  expecting_escape_ = false;   // sequence complete (unrecognised)
  return std::nullopt;   // unrecognised — drop
}

Key KeyScanner::resolve_csi_sequence(std::string_view seq_body,
                                     int* out_width, int* out_height) const {
  // Window-size report: "8;<height>;<width>t"
  if (seq_body.starts_with("8;") && seq_body.ends_with("t")) {
    std::string_view middle = seq_body.substr(2, seq_body.size() - 3);
    std::size_t sep = middle.find(';');
    if (sep != std::string_view::npos) {
      *out_height = std::atoi(middle.substr(0, sep).data());
      *out_width = std::atoi(middle.substr(sep + 1).data());
      return Key::NEW_WINDOW_SIZE;
    }
  }
  for (const auto& entry : kCsiSequences) {
    if (seq_body == entry.first) {
      return entry.second;
    }
  }
  return Key::NONE;   // unknown sequences are dropped silently
}

std::vector<KeyEvent> extract_keys(
    const uint8_t* data, std::size_t length, char32_t backspace_character) {
  KeyScanner scanner(backspace_character);
  return scanner.feed(data, length);
}

}  // namespace fkcpp::term

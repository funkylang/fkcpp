#include <fkcpp/keys.hpp>
#include <fkcpp/unicode.hpp>   // char_width / combining detection

#include <optional>
#include <unicode/uchar.h>       // ICU combining detection



namespace fkcpp::term {

namespace {

// Control-character map (0x00..0x1A) matching Python's CTRL_KEYS.
const Key kControlKeys[0x1B] = {
    KC::CTRL_SPACE,         // 0x00
    KC::CTRL_A,             // 0x01
    KC::CTRL_B,             // 0x02
    KC::CTRL_C,             // 0x03
    KC::CTRL_D,             // 0x04
    KC::CTRL_E,             // 0x05
    KC::CTRL_F,             // 0x06
    KC::CTRL_G,             // 0x07
    KC::CTRL_BACKSPACE,     // 0x08
    KC::TABULATOR,          // 0x09
    KC::CTRL_J,             // 0x0A
    KC::CTRL_K,             // 0x0B
    KC::CTRL_L,             // 0x0C
    KC::CTRL_M,             // 0x0D
    KC::CTRL_N,             // 0x0E
    KC::CTRL_O,             // 0x0F
    KC::CTRL_P,             // 0x10
    KC::CTRL_Q,             // 0x11
    KC::CTRL_R,             // 0x12
    KC::CTRL_S,             // 0x13
    KC::CTRL_T,             // 0x14
    KC::CTRL_U,             // 0x15
    KC::CTRL_V,             // 0x16
    KC::CTRL_W,             // 0x17
    KC::CTRL_X,             // 0x18
    KC::CTRL_Y,             // 0x19
    KC::CTRL_Z,             // 0x1A
};

// Simple escape sequences: (sequence-without-ESC -> key), first match wins.
const std::pair<std::string_view, Key> kSimpleEscapeSequences[] = {
    {" ",   KC::ALT_SPACE},
    {"\r",  KC::ALT_RETURN},
    {"\x01", KC::CTRL_ALT_A},
    {"\x02", KC::CTRL_ALT_B},
    {"\x03", KC::CTRL_ALT_C},
    {"\x04", KC::CTRL_ALT_D},
    {"\x05", KC::CTRL_ALT_E},
    {"\x06", KC::CTRL_ALT_F},
    {"\x07", KC::CTRL_ALT_G},
    {"\t",   KC::CTRL_ALT_I},
    {"\n",   KC::CTRL_ALT_J},
    {"\x0b", KC::CTRL_ALT_K},
    {"\x0c", KC::CTRL_ALT_L},
    {"OA",   KC::CURSOR_UP},
    {"OB",   KC::CURSOR_DOWN},
    {"OC",   KC::CURSOR_RIGHT},
    {"OD",   KC::CURSOR_LEFT},
    {"OF",   KC::END},
    {"OH",   KC::HOME},
    {"OP",   KC::F1},
    {"OQ",   KC::F2},
    {"OR",   KC::F3},
    {"OS",   KC::F4},
    {"a",    KC::ALT_A},
    {"b",    KC::ALT_B},
    {"c",    KC::ALT_C},
    {"d",    KC::ALT_D},
    {"e",    KC::ALT_E},
    {"f",    KC::ALT_F},
    {"g",    KC::ALT_G},
    {"h",    KC::ALT_H},
    {"i",    KC::ALT_I},
    {"j",    KC::ALT_J},
    {"k",    KC::ALT_K},
    {"l",    KC::ALT_L},
    {"m",    KC::ALT_M},
    {"n",    KC::ALT_N},
    {"o",    KC::ALT_O},
    {"p",    KC::ALT_P},
    {"q",    KC::ALT_Q},
    {"r",    KC::ALT_R},
    {"s",    KC::ALT_S},
    {"t",    KC::ALT_T},
    {"u",    KC::ALT_U},
    {"v",    KC::ALT_V},
    {"w",    KC::ALT_W},
    {"x",    KC::ALT_X},
    {"y",    KC::ALT_Y},
    {"z",    KC::ALT_Z},
    {"\x7f", KC::ALT_BACKSPACE},
};

// CSI sequences (body between ESC[ and the final byte -> key).
const std::pair<std::string_view, Key> kCsiSequences[] = {
    {"A",     KC::CURSOR_UP},
    {"B",     KC::CURSOR_DOWN},
    {"C",     KC::CURSOR_RIGHT},
    {"D",     KC::CURSOR_LEFT},
    {"F",     KC::END},
    {"4~",    KC::END},        // for the "screen" utility
    {"H",     KC::HOME},
    {"1~",    KC::HOME},       // for the "screen" utility
    {"2~",    KC::INSERT},
    {"3~",    KC::DELETE},
    {"5~",    KC::PAGE_UP},
    {"6~",    KC::PAGE_DOWN},
    {"15~",   KC::F5},
    {"17~",   KC::F6},
    {"18~",   KC::F7},
    {"19~",   KC::F8},
    {"20~",   KC::F9},
    {"21~",   KC::F10},
    {"23~",   KC::F11},
    {"24~",   KC::F12},
    {"Z",     KC::SHIFT_TABULATOR},
    {"1;2A",  KC::SHIFT_CURSOR_UP},
    {"1;2B",  KC::SHIFT_CURSOR_DOWN},
    {"1;2C",  KC::SHIFT_CURSOR_RIGHT},
    {"1;2D",  KC::SHIFT_CURSOR_LEFT},
    {"1;2F",  KC::SHIFT_END},
    {"1;2H",  KC::SHIFT_HOME},
    {"5;2~",  KC::SHIFT_PAGE_UP},
    {"6;2~",  KC::SHIFT_PAGE_DOWN},
    {"3;2~",  KC::SHIFT_DELETE},
    {"1;2P",  KC::SHIFT_F1},
    {"1;2Q",  KC::SHIFT_F2},
    {"1;2R",  KC::SHIFT_F3},
    {"1;2S",  KC::SHIFT_F4},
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
    return KeyEvent(KC::RETURN);
  }
  if (code_point == backspace_character_) {
    return KeyEvent(KC::BACKSPACE);
  }
  // Terminals that swap BACKSPACE and CTRL_BACKSPACE.
  if (code_point == 0x7F) {
    return KeyEvent(KC::CTRL_BACKSPACE);
  }
  if (code_point == 0x1B) {
    expecting_escape_ = true;
    escape_buffer_.clear();
    in_csi_mode_ = false;
    return std::nullopt;   // no event yet; awaiting continuation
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
      if (key == KC::NEW_WINDOW_SIZE) {
        expecting_escape_ = false;   // sequence complete
        KeyEvent ev(KC::NEW_WINDOW_SIZE);
        ev.window_width = width;
        ev.window_height = height;
        return ev;
      }
      // Clear state even when the sequence is unknown so we stay in sync.
      escape_buffer_.clear();
      in_csi_mode_ = false;
      expecting_escape_ = false;   // sequence complete
      if (key != 0) {
        return KeyEvent(key);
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
      return KeyEvent(entry.second);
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
      return KC::NEW_WINDOW_SIZE;
    }
  }
  for (const auto& entry : kCsiSequences) {
    if (seq_body == entry.first) {
      return entry.second;
    }
  }
  return 0;   // unknown sequences are dropped silently
}

std::vector<KeyEvent> extract_keys(
    const uint8_t* data, std::size_t length, char32_t backspace_character) {
  KeyScanner scanner(backspace_character);
  return scanner.feed(data, length);
}

}  // namespace fkcpp::term

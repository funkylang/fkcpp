// Interactive test editor: minimal WordWrapEditor demo with keyboard input
// and screen rendering using fkcpp's io singleton and KeyScanner.
#include <fkcpp/io_object.hpp>
#include <fkcpp/keys.hpp>
#include <fkcpp/editor.hpp>
#include <fkcpp/unicode.hpp>
#include <iostream>
#include <string>

using namespace fkcpp;

// Helper: encode code points to UTF-8 for output
static std::string to_utf8(const std::u32string& text) {
  std::string result;
  for (char32_t cp : text) {
    unicode::encode(result, cp);
  }
  return result;
}

// Full-screen help text, printed once per frame at the top.
static const char* kInstructions =
    "  Letters/numbers/punctuation - Insert character\n"
    "  Backspace                   - Delete character to left\n"
    "  RETURN                      - Insert newline\n"
    "  Arrow keys                  - Move cursor\n"
    "  Ctrl+Q or ESC               - Exit editor\n";

// The terminal row (1-based) where editor content starts.
static constexpr int kEditorStartRow = 3;

// Render one complete screen state: clear, instructions, editor, native cursor.
static std::string render_frame(const term::WordWrapEditor& editor,
                                int /*term_width*/, int term_height) {
  std::string out;
  out += "\x1b[2J\x1b[H";   // clear screen, cursor home

  // Instructions block.
  out += "\x1b[1;1m";
  out += kInstructions;

  const auto& lines = editor.lines();
  int cur_x = editor.cursor_x();  // visual column (cells, 0-based)
  int cur_y = editor.cursor_y();  // visual line index (0-based)

  // Editor lines: absolute positioning, no trailing spaces.
  for (size_t y = 0; y < lines.size(); ++y) {
    int row = kEditorStartRow + static_cast<int>(y);
    if (row > term_height) break;

    out += "\x1b[" + std::to_string(row) + ";1H";
    for (char32_t cp : lines[y].text) {
      std::string utf8;
      unicode::encode(utf8, cp);
      out += utf8;
    }
    out += "\x1b[K";   // delete to end of line: no trailing garbage
  }

  // Native cursor at the editor's position (convert 0-based → 1-based).
  if (cur_y >= 0 && cur_y < static_cast<int>(lines.size())) {
    int cursor_row = kEditorStartRow + cur_y;
    out += "\x1b[" + std::to_string(cursor_row) + ";" + std::to_string(cur_x + 1) + "H";
  }
  out += "\x1b[?25h";   // show native cursor

  return out;
}

int main() {
  // Query terminal size (TIOCGWINSZ, then COLUMNS/LINES, then 80x24).
  int term_width = 80, term_height = 24;
  fkcpp::io::get_terminal_size(term_width, term_height);

  // The editor uses the full terminal width.
  term::WordWrapEditor editor(term_width);
  term::KeyScanner scanner;

  bool running = true;

  // Enter raw mode for direct keyboard input; register stdin for reading.
  fkcpp::io::enter_raw_mode();
  fkcpp::io::start_reading(0);

  // Initial frame (also flushes queued writes).
  fkcpp::io::write(render_frame(editor, term_width, term_height));
  fkcpp::io::get_events(0.1);

  // Main event loop
  while (running) {
    auto events = fkcpp::io::get_events(0.1);

    for (const auto& event : events) {
      if (event.type == io::EventType::READ && event.fd == 0) {
        // Parse keyboard input
        const uint8_t* data = reinterpret_cast<const uint8_t*>(event.data.c_str());
        auto keys = scanner.feed(data, event.data.size());

        bool changed = false;

        for (const auto& key : keys) {
          if (key.kind == term::KeyEvent::Kind::Symbolic) {
            if (key.symbolic_key == term::Key::ESCAPE ||
                key.symbolic_key == term::Key::CTRL_Q) {
              running = false;
              break;
            }
          }

          // Send to editor
          if (editor.handle_key(key)) {
            changed = true;
          }
        }

        // Re-render a full frame when anything changed.
        if (changed) {
          fkcpp::io::write(render_frame(editor, term_width, term_height));
        }
      } else if (event.type == io::EventType::WINDOW_RESIZED) {
        // Terminal was resized - update dimensions and reflow.
        fkcpp::io::get_terminal_size(term_width, term_height);
        editor.set_max_width(term_width);
        fkcpp::io::write(render_frame(editor, term_width, term_height));
      }
    }
  }

  // Show final text after leaving raw mode.
  fkcpp::io::exit_raw_mode();

  std::string result = to_utf8(editor.text());
  std::cout << "\n=== Editor closed ===\n";
  std::cout << "Final text: " << result << std::endl;
  std::cout << "Characters: " << editor.text().size() << std::endl;

  return 0;
}

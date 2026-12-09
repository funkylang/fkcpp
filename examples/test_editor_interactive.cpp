// Interactive test editor: minimal WordWrapEditor demo with keyboard input
// and screen rendering using fkcpp's io singleton and KeyScanner.
#include <fkcpp/io_object.hpp>
#include <fkcpp/keys.hpp>
#include <fkcpp/editor.hpp>
#include <fkcpp/unicode.hpp>
#include <iostream>
#include <string>
#include <algorithm>

using namespace fkcpp;

// Helper: encode code points to UTF-8 for output
static std::string to_utf8(const std::u32string& text) {
  std::string result;
  for (char32_t cp : text) {
    unicode::encode(result, cp);
  }
  return result;
}

// Helper: render the editor state to a string with cursor highlighting
static std::string render_editor(const term::WordWrapEditor& editor, int /*term_width*/, int term_height) {
  std::string output;
  
  // Move cursor to top-left
  output += "\x1b[H";
  
  const auto& lines = editor.lines();
  int cur_x = editor.cursor_x();
  int cur_y = editor.cursor_y();
  
  for (size_t y = 0; y < lines.size() && y < static_cast<size_t>(term_height); ++y) {
    const auto& line = lines[y];
    
    // Clear the current line first
    output += "\x1b[2K";
    
    std::string text_utf8 = to_utf8(line.text);
    
    if (y == static_cast<size_t>(cur_y)) {
      // This is the cursor line - add cursor indicator
      int char_x = 0;
      
      for (char32_t cp : line.text) {
        int width = unicode::char_width(cp);
        
        // Check if cursor should be before this character
        if (cur_x == char_x) {
          output += "\x1b[7m";  // Reverse video
        }
        
        std::string char_utf8;
        unicode::encode(char_utf8, cp);
        output += char_utf8;
        
        char_x += width;
      }
      
      // If cursor is at end of line, add cursor indicator there
      if (cur_x >= char_x) {
        if (cur_x == char_x) {
          output += "\x1b[7m \x1b[0m";  // Highlight a space at cursor position
        } else {
          output += "\x1b[0m";  // Reset color if it was set
        }
      } else {
        // Reset color if it was set (cursor in middle of line)
        output += "\x1b[0m";
      }
    } else {
      output += text_utf8;
    }
    
    // Move to next line
    if (y + 1 < lines.size()) {
      output += "\r\n";
    }
  }
  
  return output;
}

// Helper: print usage/instructions
static void print_instructions() {
  std::string info = 
    "\n"
    "=== fkcpp Interactive Test Editor ===\n\n"
    "Type text below. Editor wraps at the right margin.\n\n"
    "Keys:\n"
    "  Letters/numbers/punctuation - Insert character\n"
    "  Backspace                   - Delete character to left\n"
    "  DELETE key                  - Delete character to right\n"
    "  RETURN                      - Insert newline\n"
    "  Arrow keys                  - Move cursor\n"
    "  Home/End                    - Jump to line start/end\n"
    "  PageUp/PageDown             - Scroll through text\n"
    "  Ctrl+Q or ESC               - Exit editor\n\n"
    "Watch how text wraps at the right margin!\n";
  
  fkcpp::io::write(info);
}

int main() {
  // Query terminal size
  int term_width = 80, term_height = 24;
  fkcpp::io::get_terminal_size(term_width, term_height);
  
  // Use a narrower width for the editor demo (leave some margin)
  int editor_width = std::min(term_width, 70);
  
  // Initialize editor and scanner
  term::WordWrapEditor editor(editor_width);
  term::KeyScanner scanner;
  
  bool running = true;
  
  // Enter raw mode for direct keyboard input
  fkcpp::io::enter_raw_mode();
  
  // Register stdin for reading
  fkcpp::io::start_reading(0);
  
  // Show instructions
  print_instructions();
  
  // Initial render
  fkcpp::io::write(render_editor(editor, term_width, term_height));
  fkcpp::io::get_events(0.1);  // Flush writes
  
  // Main event loop
  while (running) {
    // Get events with a short timeout
    auto events = fkcpp::io::get_events(0.1);
    
    for (const auto& event : events) {
      if (event.type == io::EventType::READ && event.fd == 0) {
        // Parse keyboard input
        const uint8_t* data = reinterpret_cast<const uint8_t*>(event.data.c_str());
        auto keys = scanner.feed(data, event.data.size());
        
        bool changed = false;
        
        for (const auto& key : keys) {
          // Check for exit conditions first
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
        
        // Re-render if anything changed
        if (changed) {
          fkcpp::io::write(render_editor(editor, term_width, term_height));
        }
      } else if (event.type == io::EventType::WINDOW_RESIZED) {
        // Terminal was resized - update dimensions and reflow
        fkcpp::io::get_terminal_size(term_width, term_height);
        editor.set_max_width(std::min(term_width, 70));
        
        // Re-render with new layout
        fkcpp::io::write(render_editor(editor, term_width, term_height));
      }
    }
  }
  
  // Show final text before exiting
  fkcpp::io::exit_raw_mode();
  
  std::string result = to_utf8(editor.text());
  std::cout << "\n=== Editor closed ===\n";
  std::cout << "Final text: " << result << std::endl;
  std::cout << "Characters: " << editor.text().size() << std::endl;
  
  return 0;
}

#pragma once

#include <string>
#include <unordered_map>

#include <fkcpp/terminal.hpp>
#include <fkcpp/editor.hpp>
#include <fkcpp/keys.hpp>

namespace fkcpp::term {

// EditWindow: a self-contained editable text area widget.
// Manages its own document, rendering, and cursor position.
class EditWindow {
 public:
  // grow_up: band anchored at bottom_row grows upward
  // grow_down: band anchored at top_row grows downward
  enum class GrowDirection { Up, Down };

  EditWindow(Terminal* term, int anchor_row, int max_height,
             GrowDirection grow = GrowDirection::Up);

  // Key handling - returns true if document/cursor changed
  bool handle_key(const KeyEvent& key);

  // Rendering - updates only changed rows (flicker-free)
  void render();

  // Cursor control (shows/hides real terminal cursor)
  void focus();
  void blur();

  // Resize for terminal size change
  void resize();

  // Text access
  std::u32string text() const { return editor_.text(); }
  void set_text(const std::u32string& new_text);

  // Geometry
  int cursor_row() const;   // Screen row (1-based)
  int cursor_col() const;   // Screen column (1-based)

 private:
  Terminal* term_;
  WordWrapEditor editor_;
  int scroll_offset_ = 0;    // Physical row at top of visible band

  // Track what we've rendered for change detection
  std::unordered_map<int, std::u32string> last_rendered_;

  // Band geometry helpers
  int band_first_row(int count) const;
  std::vector<std::pair<int, std::u32string>> layout() const;
  void clamp_scroll();

  int max_height_;
  GrowDirection grow_direction_;
  bool focused_ = false;
};

}  // namespace fkcpp::term

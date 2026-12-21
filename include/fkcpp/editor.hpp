#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace fkcpp::term {

// KeyEvent is a lightweight struct (defined in keys.hpp); forward-declared here
// so the editor API can be used without dragging the full header into every TU.
struct KeyEvent;

// One visual line of a soft-wrapped document.

struct Line {
  std::u32string text;
  bool is_continuation_line = false;

  Line() = default;
  explicit Line(std::u32string text, bool continuation = false)
      : text(std::move(text)), is_continuation_line(continuation) {}
};

// The document is a list of visual lines. A logical paragraph exceeding the
// right margin is wrapped into a head line plus continuation lines. The cursor
// moves in visual coordinates so a wrapped paragraph reads as one stream.
//
// Soft-break model (after Funky's TEDI, indent zero):
//   - A soft break is implicit and equals exactly one space: joining a line
//     with its continuation inserts that one space. When a wrap point falls
//     inside a run of spaces, the leftover spaces stay as leading spaces of
//     the continuation, so to_text() round-trips losslessly.
//   - The cursor is 0-based (cursor_column visual column in cells, cursor_line
//   visual
//     line). cursor_column may sit one cell past the visible text; that
//     trailing position is where soft-break navigation happens.

class WordWrapEditor {
 public:
  explicit WordWrapEditor(int max_width = 80);

  // The full logical content, soft breaks rejoined as single spaces.
  std::u32string text() const;

  // Change the wrap width and reflow every paragraph (on resize). The cursor
  // keeps its logical position: it is relocated by the text before it.
  void set_max_width(int new_max_width);

  // Set new text content; cursor moves to end of text.
  void set_text(const std::u32string& new_text);

  const std::vector<Line>& lines() const { return document_lines; }

  // Cursor position in the document (public data — naming doctrine
  // 2026-12-19: no accessor/member pairs). cursor_column may sit one cell
  // past the visible text; that trailing position is the insertion point.
  int cursor_column = 0;  // visual column (cells, 0-based)
  int cursor_line = 0;    // visual line index (0-based)

  // Line at the given visual index (the cursor line if -1).
  Line visual_line(int line_index = -1) const;

  // Process one key event; returns true when document or cursor changed.
  bool handle_key(const KeyEvent* key);

 private:
  // Cursor movement.
  bool move_right();
  bool move_left();
  bool cursor_up();
  bool cursor_down();

  // Editing.
  bool insert_char(char32_t code_point);
  bool insert_newline();
  bool delete_left();
  bool delete_right();
  bool delete_to_line_start();
  bool delete_to_line_end();
  bool delete_line();

  // Internal helpers (logical-text reconstruction).
  std::u32string paragraph_prefix() const;
  std::u32string paragraph_text(int paragraph_line) const;
  int logical_cursor_offset() const;
  void restore_cursor(int paragraph_line, int target_offset);

  // Line joins: deleting the hard break at a paragraph boundary — called
  // from delete_left/delete_right (standard line-join, pyterm parity
  // word_wrap_editor._join_with_previous / _join_with_next).
  bool join_with_previous(int paragraph_line);
  bool join_with_next(int paragraph_line);

  std::vector<Line> document_lines;
  int max_width = 80;
};

// Pure layout helpers operating on plain Line vectors with no cursor state,
// so they can be tested and reused independently of the editor.

std::u32string to_text(const std::vector<Line>& lines);

// Split text into segments of at most `width` cells (greedy soft wrapping).
std::vector<std::u32string> break_into_lines(const std::u32string& text,
                                             int width);

// Break text into a list of visual Lines.
std::vector<Line> wrap_text(const std::u32string& text, int width);

// Index of the paragraph head for visual line y.
int get_par_y(int y, const std::vector<Line>& lines);

// Last visual index of the paragraph that contains line y.
int find_last_line_of_paragraph(const std::vector<Line>& lines, int y);

// Character index for visual column x within text (clamped to its length).
std::size_t position_in_text(const std::u32string& text, int x);

}  // namespace fkcpp::term

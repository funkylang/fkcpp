#include "fkcpp/editor.hpp"
#include "fkcpp/keys.hpp"
#include <algorithm>
#include <cctype>

#include <fkcpp/unicode.hpp>   // display_width for proper CJK wrapping

namespace fkcpp::term {

// --- Pure layout helpers (standalone, testable) ---

// Join visual lines into logical text: insert one space at soft breaks.
std::u32string to_text(const std::vector<Line>& lines) {
  std::u32string result;
  for (const auto& line : lines) {
    if (!line.is_continuation_line && !result.empty()) {
      result += U'\n';  // Hard break: new paragraph
    }
    if (line.is_continuation_line && !result.empty()) {
      result += U' ';   // Soft break: insert space
    }
    result += line.text;
  }
  return result;
}

// Display width of a text in cells (ICU-backed, via fkcpp::unicode).
namespace {
  int text_display_width(const std::u32string& text) {
    return fkcpp::unicode::display_width(text);
  }
}

// Split text into segments of at most `width` cells using greedy word wrap.
std::vector<std::u32string> break_into_lines(const std::u32string& text, int width) {
  // Greedy soft wrap at run-leading spaces (mirrors pyterm / Rust port).
  // A wrap consumes exactly the one space at the break point; the rest of a
  // run stays as leading spaces of the continuation, so to_text() round-trips.
  std::vector<std::u32string> result;
  if (text.empty()) return result;

  size_t start = 0;          // char index where the current segment begins
  int pos = 0;               // running cell width of the current segment
  int candidate = -1;        // char index of run-leading space pending as cut
  int candidate_pos = 0;     // width up to and including that space

  for (size_t i = 0; i < text.size(); ++i) {
    int w = fkcpp::unicode::char_width(text[i]);
    pos += w;

    // A run-leading space becomes the pending cut point.
    if (text[i] == U' ' && (i == 0 || text[i - 1] != U' ')) {
      candidate = static_cast<int>(i);
      candidate_pos = pos;
      continue;
    }

    if (candidate >= 0 && pos > width) {
      // Soft break at the remembered space; it is consumed.
      size_t cand_idx = static_cast<size_t>(candidate);
      result.push_back(text.substr(start, cand_idx - start));
      start = cand_idx + 1;
      candidate = -1;
      pos -= candidate_pos;   // only text after the break counts now
    }
  }

  result.push_back(text.substr(start));
  return result;
}

// Break text into visual segments of at most `width` cells, soft-wrapping at
// spaces (mirrors pyterm.wrap_text / Rust port semantics).
std::vector<Line> wrap_text(const std::u32string& text, int width) {
  std::vector<Line> lines;

  // Handle empty text case separately to avoid infinite loop
  if (text.empty()) {
    lines.emplace_back(U"", false);
    return lines;
  }

  // Split by hard breaks first
  size_t start = 0;
  while (start < text.size()) {
    size_t newline_pos = text.find(U'\n', start);
    std::u32string paragraph;
    if (newline_pos == std::u32string::npos) {
      paragraph = text.substr(start);
      start = text.size();
    } else {
      paragraph = text.substr(start, newline_pos - start);
      start = newline_pos + 1;
    }

    // Wrap the paragraph
    auto segments = break_into_lines(paragraph, width);
    if (segments.empty()) {
      lines.emplace_back(U"", false);
    } else {
      for (size_t i = 0; i < segments.size(); ++i) {
        bool is_continuation = (i > 0);
        lines.emplace_back(std::move(segments[i]), is_continuation);
      }
    }
  }

  // A trailing newline opens a final empty paragraph ("a\n" keeps its last
  // line so the cursor can sit on it).
  if (!text.empty() && text.back() == U'\n') {
    lines.emplace_back(U"", false);
  }

  return lines;
}

// Get the paragraph head visual line index for a given visual line y.
int get_par_y(int y, const std::vector<Line>& lines) {
  int par_y = y;
  while (par_y > 0 && lines[par_y].is_continuation_line) {
    --par_y;
  }
  return par_y;
}

// Find the last visual line index of the paragraph starting at y.
int find_last_line_of_paragraph(const std::vector<Line>& lines, int y) {
  int last = y;
  while (last + 1 < static_cast<int>(lines.size()) &&
         lines[last + 1].is_continuation_line) {
    ++last;
  }
  return last;
}

// Convert visual column x to character index in the text, clamped to length.
std::size_t position_in_text(const std::u32string& text, int x) {
  if (x <= 0 || text.empty()) return 0;

  int col = 0;   // visual column reached so far
  for (std::size_t i = 0; i < text.size(); ++i) {
    int w = fkcpp::unicode::char_width(text[i]);
    if (col + w > x) {
      return i;   // cursor lands inside this character: snap to its start
    }
    col += w;
  }
  // x at or beyond the total width: cursor after the last character.
  return text.size();
}

// --- WordWrapEditor implementation ---

WordWrapEditor::WordWrapEditor(int max_width) : max_width_(max_width) {
  // Start with one empty line
  lines_.emplace_back(U"", false);
}

std::u32string WordWrapEditor::text() const {
  return to_text(lines_);
}

void WordWrapEditor::set_max_width(int width) {
  if (width <= 0) return;

  // Remember cursor position
  int par_y = get_par_y(cursor_y_, lines_);
  int offset = logical_cursor_offset();

  // Reflow all text with new width
  std::u32string content = text();
  lines_ = wrap_text(content, width);

  // Restore cursor position
  restore_cursor(par_y, offset);
}

void WordWrapEditor::set_text(const std::u32string& new_text) {
  // Wrap the new text and set cursor to end
  lines_ = wrap_text(new_text, max_width_);
  
  if (!lines_.empty()) {
    // Move cursor to end of last line
    const Line& last_line = lines_.back();
    cursor_y_ = static_cast<int>(lines_.size()) - 1;
    cursor_x_ = text_display_width(last_line.text);
  } else {
    cursor_x_ = 0;
    cursor_y_ = 0;
  }
}

Line WordWrapEditor::visual_line(int y) const {
  if (y == -1 || y < 0 || y >= static_cast<int>(lines_.size())) {
    return Line(U"", false);
  }
  return lines_[y];
}

bool WordWrapEditor::handle_key(const KeyEvent& key) {
  // Delegate based on key type
  if (key.kind == KeyEvent::Kind::Symbolic) {
    switch (key.symbolic_key) {
      case Key::CURSOR_RIGHT: return move_right();
      case Key::CURSOR_LEFT: return move_left();
      case Key::CURSOR_UP: return cursor_up();
      case Key::CURSOR_DOWN: return cursor_down();
      case Key::RETURN: return insert_newline();
      case Key::BACKSPACE: return delete_left();
      case Key::DELETE: return delete_right();
      default: break;
    }
  } else if (key.is_printable()) {
    return insert_char(key.character);
  }
  return false;
}

// --- Cursor movement methods ---

bool WordWrapEditor::move_right() {
  int old_x = cursor_x_;
  const Line& current_line = visual_line(cursor_y_);

  // Move one cell right, wrapping to next line if at end
  while (true) {
    ++cursor_x_;

    // If we fit in this line, done
    if (cursor_x_ < static_cast<int>(text_display_width(current_line.text)) + 1) {
      break;
    }

    // Try to move down
    if (cursor_y_ < static_cast<int>(lines_.size()) - 1) {
      cursor_y_++;
      cursor_x_ = 0;  // Move to start of next line
      break;
    } else {
      return false;  // Already at end of document
    }
  }

  return cursor_x_ != old_x || true;  // Always true if we can move
}

bool WordWrapEditor::move_left() {
  int old_x = cursor_x_;

  // Move one cell left, wrapping to previous line if at start
  while (true) {
    --cursor_x_;

    // If we're still on this line and not at negative x, done
    if (cursor_x_ >= 0) {
      break;
    }

    // Try to move up to end of previous line
    if (cursor_y_ > 0) {
      cursor_y_--;
      const Line& prev_line = visual_line(cursor_y_);
      cursor_x_ = text_display_width(prev_line.text) - 1;

      // Clamp to visible width
      int max_x = std::max(0, text_display_width(prev_line.text));
      cursor_x_ = std::min(cursor_x_, max_x);

      if (cursor_x_ >= 0) break;
    } else {
      return false;  // Already at start of document
    }
  }

  return cursor_x_ != old_x || true;
}

bool WordWrapEditor::cursor_up() {
  if (cursor_y_ == 0) return false;

  int old_y = cursor_y_;
  int target_x = cursor_x_;

  // Move up and maintain horizontal position
  do {
    --cursor_y_;
    const Line& line = visual_line(cursor_y_);
    int line_width = text_display_width(line.text);
    cursor_x_ = std::min(target_x, line_width);
  } while (false);

  return cursor_y_ != old_y;
}

bool WordWrapEditor::cursor_down() {
  if (cursor_y_ >= static_cast<int>(lines_.size()) - 1) return false;

  int old_y = cursor_y_;
  int target_x = cursor_x_;

  // Move down and maintain horizontal position
  do {
    ++cursor_y_;
    const Line& line = visual_line(cursor_y_);
    int line_width = text_display_width(line.text);
    cursor_x_ = std::min(target_x, line_width);
  } while (false);

  return cursor_y_ != old_y;
}

// --- Editing methods ---

bool WordWrapEditor::insert_char(char32_t code_point) {
  // Get paragraph info and insert text
  int par_y = get_par_y(cursor_y_, lines_);
  int offset = logical_cursor_offset();

  std::u32string old_text = text();
  old_text.insert(offset, std::u32string(1, code_point));

  // Reflow with new text
  lines_ = wrap_text(old_text, max_width_);
  restore_cursor(par_y, offset + 1);  // Cursor after inserted char

  return true;
}

bool WordWrapEditor::insert_newline() {
  int par_y = get_par_y(cursor_y_, lines_);
  int offset = logical_cursor_offset();

  std::u32string old_text = text();
  old_text.insert(offset, std::u32string(1, U'\n'));

  // Reflow with new text (this will create a hard break)
  lines_ = wrap_text(old_text, max_width_);
  restore_cursor(par_y + 1, 0);  // Cursor at start of next paragraph

  return true;
}

bool WordWrapEditor::delete_left() {
  if (logical_cursor_offset() == 0) return false;  // Nothing to delete

  int par_y = get_par_y(cursor_y_, lines_);
  int offset = logical_cursor_offset();

  std::u32string old_text = text();
  old_text.erase(offset - 1, 1);

  // Reflow with new text
  lines_ = wrap_text(old_text, max_width_);

  // Cursor stays at same position (which is now one less)
  restore_cursor(par_y, offset - 1);

  return true;
}

bool WordWrapEditor::delete_right() {
  int text_size = text().size();
  int offset = logical_cursor_offset();
  if (offset >= text_size) return false;  // Nothing to delete

  int par_y = get_par_y(cursor_y_, lines_);

  std::u32string old_text = text();
  old_text.erase(offset, 1);

  // Reflow with new text
  lines_ = wrap_text(old_text, max_width_);
  restore_cursor(par_y, offset);  // Cursor stays in place

  return true;
}

bool WordWrapEditor::delete_to_line_start() {
  int par_y = get_par_y(cursor_y_, lines_);
  int offset = logical_cursor_offset();
  int line_start_offset = 0;  // TODO: Calculate properly based on visual line start

  if (offset <= line_start_offset) return false;

  std::u32string old_text = text();
  old_text.erase(line_start_offset, offset - line_start_offset);

  lines_ = wrap_text(old_text, max_width_);
  restore_cursor(par_y, line_start_offset);

  return true;
}

bool WordWrapEditor::delete_to_line_end() {
  int par_y = get_par_y(cursor_y_, lines_);
  int offset = logical_cursor_offset();
  int line_end_offset = text().size();  // TODO: Calculate properly based on visual line end

  if (offset >= line_end_offset) return false;

  std::u32string old_text = text();
  old_text.erase(offset, line_end_offset - offset);

  lines_ = wrap_text(old_text, max_width_);
  restore_cursor(par_y, offset);

  return true;
}

bool WordWrapEditor::delete_line() {
  int par_y = get_par_y(cursor_y_, lines_);

  if (lines_.size() <= 1) {
    lines_.clear();
    lines_.emplace_back(std::u32string(U""), false);  // Just one empty line left
    cursor_x_ = cursor_y_ = 0;
    return true;
  }

  // Delete all visual lines from par_y to last_line of the paragraph
  int offset = 0;  // TODO: Calculate proper offset for start of paragraph
  int text_len = static_cast<int>(text().size());
  int delete_len = std::min(text_len, 1);  // Placeholder - needs actual calculation

  std::u32string old_text = text();
  old_text.erase(offset, delete_len);

  lines_ = wrap_text(old_text, max_width_);
  restore_cursor(par_y, offset);

  return true;
}

// --- Internal helpers ---

std::u32string WordWrapEditor::paragraph_prefix() const {
  // Return text from start to beginning of cursor's paragraph
  int par_y = get_par_y(cursor_y_, lines_);

  std::u32string prefix;
  for (int i = 0; i < par_y; ++i) {
    const Line& line = visual_line(i);
    prefix += line.text;
    if (!line.is_continuation_line && i > 0) {
      prefix += U'\n';
    } else if (line.is_continuation_line && i > 0) {
      prefix += U' ';
    }
  }
  return prefix;
}

std::u32string WordWrapEditor::paragraph_text(int par_y) const {
  // Return the text of a specific paragraph by its head line index
  std::u32string para_text;

  int last_line = find_last_line_of_paragraph(lines_, par_y);
  for (int i = par_y; i <= last_line && i < static_cast<int>(lines_.size()); ++i) {
    const Line& line = visual_line(i);
    if (!line.is_continuation_line && !para_text.empty()) {
      para_text += U'\n';
    } else if (line.is_continuation_line && !para_text.empty()) {
      para_text += U' ';
    }
    para_text += line.text;
  }

  return para_text;
}

int WordWrapEditor::logical_cursor_offset() const {
  // Calculate the logical text offset of the cursor position
  int par_y = get_par_y(cursor_y_, lines_);

  std::u32string prefix = paragraph_prefix();
  std::u32string para_text = paragraph_text(par_y);

  int char_offset = static_cast<int>(prefix.size());
  int pos_in_para = static_cast<int>(position_in_text(para_text, cursor_x_));
  char_offset += pos_in_para;

  return char_offset;
}

void WordWrapEditor::restore_cursor(int par_y, int target_offset) {
  // Restore the cursor to a specific logical offset after text changes
  
  // Walk through visual lines until we find where target_offset falls
  int current_offset = 0;

  for (int i = par_y; i < static_cast<int>(lines_.size()); ++i) {
    const Line& line = visual_line(i);

    if (i > par_y && !line.is_continuation_line) {
      break;  // We've moved to the next paragraph
    }

    int line_offset = static_cast<int>(position_in_text(line.text, cursor_x_));

    if (current_offset + line_offset >= target_offset) {
      // Cursor is on this visual line
      cursor_y_ = i;
      cursor_x_ = std::max(0, cursor_x_ - (target_offset - current_offset));
      return;
    }

    current_offset += line_offset;
  }

  // Fallback: place cursor at end of last found line
  cursor_y_ = std::min(par_y, static_cast<int>(lines_.size()) - 1);
  const Line& fallback_line = visual_line(cursor_y_);
  cursor_x_ = std::max(0, text_display_width(fallback_line.text));
}


}  // namespace fkcpp::term

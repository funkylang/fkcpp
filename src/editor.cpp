// Word-wrapping text editor with soft line breaks.
//
// Line-faithful port of the Rust reference (rulib/ruterm/src/editor.rs),
// which was machine-verified behavior-identical to the Python original
// (pyterm/word_wrap_editor.py) on hand-crafted and fuzzed key sequences.
// When this file and the reference disagree, the reference wins.

#include "fkcpp/editor.hpp"
#include "fkcpp/keys.hpp"
#include <algorithm>

#include <fkcpp/unicode.hpp>  // display_width / char_width

namespace fkcpp::term {

namespace {
// Display width of a text in cells (ICU-backed, via fkcpp::unicode).
int display_width(const std::u32string& text) {
  return fkcpp::unicode::display_width(text);
}
}  // namespace

// ---------------------------------------------------------------------------
// // Pure layout functions. These operate on plain line lists with no cursor
// state, so they can be tested and reused independently of the editor.
// ---------------------------------------------------------------------------
// //

// Losslessly rejoin visual lines into logical text (TEDI:
// remove_all_soft_breaks).
std::u32string to_text(const std::vector<Line>& lines) {
  std::vector<std::u32string> parts;
  size_t n = lines.size();
  size_t i = 0;

  while (i < n) {
    std::u32string text = lines[i].text;
    while (i + 1 < n && lines[i + 1].is_continuation_line) {
      text += U' ';
      text += lines[i + 1].text;
      ++i;
    }
    parts.push_back(std::move(text));
    ++i;
  }

  std::u32string result;
  for (size_t k = 0; k < parts.size(); ++k) {
    if (k > 0) result += U'\n';
    result += parts[k];
  }
  return result;
}

// Split text into segments of at most `width` cells.
std::vector<std::u32string> break_into_lines(const std::u32string& text,
                                             int width) {
  std::vector<std::u32string> segments;

  size_t start = 0;       // index where the current segment begins
  int segment_width = 0;  // running width of the current segment
  int candidate = -1;     // run-leading space pending as the cut point
  int candidate_pos = 0;  // width up to and including that space

  for (size_t i = 0; i < text.size(); ++i) {
    int w = fkcpp::unicode::char_width(text[i]);
    segment_width += w;

    // A run-leading space becomes the pending cut point
    if (text[i] == U' ' && (i == 0 || text[i - 1] != U' ')) {
      candidate = static_cast<int>(i);
      candidate_pos = segment_width;
      continue;
    }

    if (candidate >= 0 && segment_width > width) {
      // Soft break at the remembered space; it is consumed.
      size_t cand_idx = static_cast<size_t>(candidate);
      segments.push_back(text.substr(start, cand_idx - start));
      start = cand_idx + 1;
      candidate = -1;
      segment_width -= candidate_pos;  // only text after the break counts now
    }
  }

  segments.push_back(text.substr(start));
  return segments;
}

// Break one paragraph's text into a list of visual lines (no hard breaks in).
std::vector<Line> wrap_text(const std::u32string& text, int width) {
  auto segments = break_into_lines(text, width);
  std::vector<Line> lines;
  lines.reserve(segments.size());
  bool first_segment = true;
  for (auto& segment : segments) {
    lines.emplace_back(std::move(segment), !first_segment);
    first_segment = false;
  }
  return lines;
}

// Index of the paragraph head for a visual line.
int get_paragraph_line(int line, const std::vector<Line>& lines) {
  while (line > 0 && line < static_cast<int>(lines.size()) &&
         lines[line].is_continuation_line) {
    --line;
  }
  return line;
}

// Last visual index of the paragraph that contains a line.
int find_last_line_of_paragraph(const std::vector<Line>& lines, int line) {
  int height = static_cast<int>(lines.size());
  if (height == 0) return -1;

  int paragraph_line = get_paragraph_line(line, lines);
  int last = paragraph_line;
  while (last + 1 < height && lines[last + 1].is_continuation_line) {
    ++last;
  }
  return last;
}

// Character index for the given visual column.
std::size_t position_in_text(const std::u32string& text, int visual_column) {
  int reached = 0;  // visual column reached so far
  for (auto it = text.begin(); it != text.end(); ++it) {
    const int char_width = fkcpp::unicode::char_width(*it);
    if (reached + char_width > visual_column) {
      return static_cast<std::size_t>(it - text.begin());
    }
    reached += char_width;
  }
  return text.size();
}

// ---------------------------------------------------------------------------
// // The editor itself: document plus visual cursor and the key operations an
// input box needs.
// ---------------------------------------------------------------------------
// //

WordWrapEditor::WordWrapEditor(int max_width) : max_width(max_width) {
  // Always starts with one empty line; lines never becomes empty.
  document_lines.emplace_back(U"", false);
}

std::u32string WordWrapEditor::text() const { return to_text(document_lines); }

Line WordWrapEditor::visual_line(int line_index) const {
  // Always valid: document_lines starts with one line and never becomes empty.
  if (line_index < 0) line_index = cursor_line;
  int clamped =
      std::min(line_index, static_cast<int>(document_lines.size()) - 1);
  return document_lines[static_cast<size_t>(clamped)];
}

// Change the wrap width and reflow every paragraph (on resize).
//
// The data model is lossless, so reflowing is a plain re-wrap of each
// paragraph's logical text at the new width. The cursor keeps its
// logical position: it is relocated by the text that preceded it.
void WordWrapEditor::set_max_width(int new_max_width) {
  if (new_max_width <= 0) return;

  // Remember where the cursor sits, logically, before the reflow: how many
  // paragraph heads sit above the cursor's paragraph.
  const int paragraph_line = get_paragraph_line(cursor_line, document_lines);
  const int head_number = static_cast<int>(std::count_if(
      document_lines.begin(), document_lines.begin() + paragraph_line,
      [](const Line& line) { return !line.is_continuation_line; }));
  std::u32string prefix = paragraph_prefix();

  // Reflow every paragraph at the new width.
  max_width = new_max_width;
  std::vector<Line> old_lines(std::move(document_lines));
  document_lines.clear();

  size_t paragraph_start = 0;
  while (paragraph_start < old_lines.size()) {
    const int final_line = find_last_line_of_paragraph(
        old_lines, static_cast<int>(paragraph_start));
    std::u32string logical_text;
    for (size_t line = paragraph_start; line <= static_cast<size_t>(final_line);
         ++line) {
      if (line > paragraph_start) logical_text += U' ';
      logical_text += old_lines[line].text;
    }
    auto rebuilt = wrap_text(logical_text, new_max_width);
    document_lines.insert(document_lines.end(),
                          std::make_move_iterator(rebuilt.begin()),
                          std::make_move_iterator(rebuilt.end()));
    paragraph_start = static_cast<size_t>(final_line) + 1;
  }

  // Find the rebuilt paragraph with the same head number.
  int n = static_cast<int>(document_lines.size());
  int idx = 0;
  int seen_heads = 0;
  while (idx < n) {
    if (document_lines[static_cast<size_t>(idx)].is_continuation_line) {
      ++idx;
      continue;
    }
    if (seen_heads == head_number) break;
    ++idx;  // skip this paragraph's lines
    while (idx < n &&
           document_lines[static_cast<size_t>(idx)].is_continuation_line) {
      ++idx;
    }
    ++seen_heads;
  }
  int par_head = idx;

  // Walk the paragraph cells until the prefix width is covered.
  int target = display_width(prefix);
  idx = par_head;
  while (true) {
    if (idx >= n ||
        (idx > par_head &&
         !document_lines[static_cast<size_t>(idx)].is_continuation_line)) {
      break;  // past this paragraph's lines
    }
    int w = display_width(document_lines[static_cast<size_t>(idx)].text);
    if (target <= w || idx == n - 1) {
      cursor_column = std::min(target, w);
      cursor_line = idx;
      return;
    }
    target -= w + 1;  // the implicit soft-break space follows
    ++idx;
  }

  // Fallback: the paragraph head's start.
  cursor_line = std::min(par_head, n > 0 ? n - 1 : 0);
  cursor_column = 0;
}

void WordWrapEditor::set_text(const std::u32string& new_text) {
  // Split on hard breaks and wrap each paragraph.
  document_lines.clear();
  size_t start = 0;
  while (true) {
    size_t nl = new_text.find(U'\n', start);
    std::u32string paragraph = (nl == std::u32string::npos)
                                   ? new_text.substr(start)
                                   : new_text.substr(start, nl - start);
    auto wrapped = wrap_text(paragraph, max_width);
    document_lines.insert(document_lines.end(),
                          std::make_move_iterator(wrapped.begin()),
                          std::make_move_iterator(wrapped.end()));
    if (nl == std::u32string::npos) break;
    start = nl + 1;
  }
  if (document_lines.empty()) {
    document_lines.emplace_back(U"", false);
  }

  // Move cursor to end of text.
  const Line& last_line = document_lines.back();
  cursor_line = static_cast<int>(document_lines.size()) - 1;
  cursor_column = display_width(last_line.text);
}

// -- cursor movement --------------------------------------------------------

// Advance one cell; past the visible text of a wrapped line the next press
// steps onto the continuation below (soft-break jump).
bool WordWrapEditor::move_right() {
  const Line& current_line = visual_line(cursor_line);
  int text_width = display_width(current_line.text);

  // Pressing again on the soft break jumps down to the continuation.
  if (cursor_column == text_width &&
      cursor_line + 1 < static_cast<int>(document_lines.size())) {
    if (document_lines[static_cast<size_t>(cursor_line + 1)]
            .is_continuation_line) {
      ++cursor_line;
      cursor_column = 0;
      return true;
    }
  }

  // Otherwise the cursor floats one cell further right.
  ++cursor_column;
  return true;
}

// Retreat one cell; the head of a continuation line steps back onto the
// soft break above it.
bool WordWrapEditor::move_left() {
  const Line& current_line = visual_line(cursor_line);

  // The incoming break sits at column `text_width` of the line above;
  // moving left from a continuation head lands there.
  if (current_line.is_continuation_line && cursor_column == 0 &&
      cursor_line > 0) {
    const Line& prev = document_lines[static_cast<size_t>(cursor_line - 1)];
    --cursor_line;
    cursor_column = display_width(prev.text);
    return true;
  }

  // Anywhere else: move one cell left, never before column zero.
  if (cursor_column > 0) {
    --cursor_column;
    return true;
  }
  return false;
}

// Move to the visual line above, keeping a sensible column.
bool WordWrapEditor::cursor_up() {
  if (cursor_line == 0) {
    return false;
  }

  --cursor_line;
  // Python uses len(line.text): the character count.
  int max_x = static_cast<int>(
      document_lines[static_cast<size_t>(cursor_line)].text.size());
  cursor_column = std::min(cursor_column, max_x);
  return true;
}

// Move to the visual line below, keeping a sensible column.
bool WordWrapEditor::cursor_down() {
  if (cursor_line + 1 >= static_cast<int>(document_lines.size())) {
    return false;
  }

  ++cursor_line;
  // Python uses len(line.text): the character count.
  int max_x = static_cast<int>(
      document_lines[static_cast<size_t>(cursor_line)].text.size());
  cursor_column = std::min(cursor_column, max_x);
  return true;
}

// -- key handling -----------------------------------------------------------

// Process one key; returns true when document or cursor changed.
bool WordWrapEditor::handle_key(const KeyEvent* key) {
  if (!key) return false;

  if (key->is_printable()) {
    // A printable single character inserts itself; the scanner never emits
    // control characters as Printable.
    return insert_char(key->code);
  }

  switch (key->code) {
    case KC::RETURN:
      return insert_newline();
    case KC::BACKSPACE:
      return delete_left();
    case KC::DELETE:
    case KC::CTRL_D:
      return delete_right();
    case KC::CTRL_BACKSPACE:
      return delete_to_line_start();
    case KC::CTRL_DELETE:
      return delete_to_line_end();
    case KC::CTRL_K:
      return delete_line();
    case KC::CURSOR_LEFT:
    case KC::SHIFT_CURSOR_LEFT:
      return move_left();
    case KC::CURSOR_RIGHT:
    case KC::SHIFT_CURSOR_RIGHT:
      return move_right();
    case KC::CURSOR_UP:
    case KC::SHIFT_CURSOR_UP:
      return cursor_up();
    case KC::CURSOR_DOWN:
    case KC::SHIFT_CURSOR_DOWN:
      return cursor_down();
    case KC::HOME:
      cursor_column = 0;
      return true;
    case KC::END:
      // Python uses len(line.text): the character count.
      cursor_column = static_cast<int>(visual_line().text.size());
      return true;
    default:
      return false;
  }
}

// -- editing -----------------------------------------------------------------

// Insert a character at the cursor; wrap when the margin is hit.
bool WordWrapEditor::insert_char(char32_t ch) {
  int paragraph_line = get_paragraph_line(cursor_line, document_lines);
  std::u32string joined = paragraph_text(paragraph_line);
  int offset = logical_cursor_offset();

  size_t pos =
      static_cast<size_t>(std::min(offset, static_cast<int>(joined.size())));
  std::u32string new_text = joined.substr(0, pos);
  new_text += ch;
  new_text += joined.substr(pos);

  int final_line = find_last_line_of_paragraph(document_lines, paragraph_line);
  std::vector<Line> rebuilt = wrap_text(new_text, max_width);
  document_lines.erase(document_lines.begin() + paragraph_line,
                       document_lines.begin() + final_line + 1);
  document_lines.insert(document_lines.begin() + paragraph_line,
                        std::make_move_iterator(rebuilt.begin()),
                        std::make_move_iterator(rebuilt.end()));

  // The cursor lands one cell past the inserted character.
  restore_cursor(paragraph_line, offset + fkcpp::unicode::char_width(ch));
  return true;
}

// Split the paragraph at the cursor (TEDI: split_line).
bool WordWrapEditor::insert_newline() {
  const Line& line = visual_line();
  bool below_cont =
      (cursor_line + 1 < static_cast<int>(document_lines.size())) &&
      document_lines[static_cast<size_t>(cursor_line + 1)].is_continuation_line;
  bool on_break = cursor_column == display_width(line.text) && below_cont;

  // On the soft break below: promote the continuation line to a head.
  if (on_break) {
    document_lines[static_cast<size_t>(cursor_line + 1)].is_continuation_line =
        false;
    ++cursor_line;
    cursor_column = 0;
    return true;
  }

  // At the first column of a continuation line: same promotion, since
  // that incoming break is where the split would happen anyway.
  if (line.is_continuation_line && cursor_column == 0) {
    document_lines[static_cast<size_t>(cursor_line)].is_continuation_line =
        false;
    return true;
  }

  // Within the paragraph (or floating past an empty one): split its
  // logical text at the cursor offset. An empty left part yields one
  // empty head, so pressing RETURN on a blank buffer simply grows it.
  int paragraph_line = get_paragraph_line(cursor_line, document_lines);
  int final_line = find_last_line_of_paragraph(document_lines, paragraph_line);
  std::u32string joined = paragraph_text(paragraph_line);
  int offset = logical_cursor_offset();

  int off = std::min(offset, static_cast<int>(joined.size()));
  std::u32string left = joined.substr(0, off);
  std::u32string right = joined.substr(off);

  // Any leading space of the right-hand part is consumed by the break.
  if (!right.empty() && right[0] == U' ') {
    right.erase(0, 1);
  }

  // Python: head_lines = wrap_text(left.rstrip(), ...) — rstrip()
  // removes all trailing whitespace.
  while (!left.empty() && (left.back() == U' ' || left.back() == U'\t' ||
                           left.back() == U'\r')) {
    left.pop_back();
  }
  std::vector<Line> head_lines = wrap_text(left, max_width);
  int head_len = static_cast<int>(head_lines.size());

  std::vector<Line> tail_lines;
  if (right.empty()) {
    tail_lines.emplace_back(U"", false);
  } else {
    // The split keeps the head's first line as the paragraph head;
    // everything below starts a fresh paragraph: only continuations
    // of the TAIL keep the flag, its own head is reset.
    tail_lines = wrap_text(right, max_width);
    bool first_tail_line = true;
    for (auto& tail_line : tail_lines) {
      tail_line.is_continuation_line = !first_tail_line;
      first_tail_line = false;
    }
  }

  std::vector<Line> combined_lines;
  combined_lines.insert(combined_lines.end(),
                        std::make_move_iterator(head_lines.begin()),
                        std::make_move_iterator(head_lines.end()));
  combined_lines.insert(combined_lines.end(),
                        std::make_move_iterator(tail_lines.begin()),
                        std::make_move_iterator(tail_lines.end()));

  document_lines.erase(document_lines.begin() + paragraph_line,
                       document_lines.begin() + final_line + 1);
  document_lines.insert(document_lines.begin() + paragraph_line,
                        std::make_move_iterator(combined_lines.begin()),
                        std::make_move_iterator(combined_lines.end()));

  cursor_line = paragraph_line + head_len;
  cursor_column = 0;
  return true;
}

// Delete the character before the cursor (TEDI: delete_left).
bool WordWrapEditor::delete_left() {
  int paragraph_line = get_paragraph_line(cursor_line, document_lines);
  std::u32string joined = paragraph_text(paragraph_line);
  int offset = logical_cursor_offset();

  if (offset == 0) {
    // First column of a paragraph head: join with the paragraph above
    // (standard line-join). The document's first line has no break above
    // it — that boundary stays a no-op.
    if (paragraph_line == 0) {
      return false;
    }
    return join_with_previous(paragraph_line);
  }

  // Remove char at clamped index (Python/Rust remove_char_at).
  size_t idx = static_cast<size_t>(offset - 1);
  std::u32string new_text = joined;
  if (idx < joined.size()) {
    new_text.erase(idx, 1);
  }

  int final_line = find_last_line_of_paragraph(document_lines, paragraph_line);
  std::vector<Line> rebuilt = wrap_text(new_text, max_width);
  document_lines.erase(document_lines.begin() + paragraph_line,
                       document_lines.begin() + final_line + 1);
  document_lines.insert(document_lines.begin() + paragraph_line,
                        std::make_move_iterator(rebuilt.begin()),
                        std::make_move_iterator(rebuilt.end()));

  restore_cursor(paragraph_line,
                 std::min(offset - 1, static_cast<int>(new_text.size())));
  return true;
}

// Delete the character under the cursor (TEDI: delete_right).
bool WordWrapEditor::delete_right() {
  int paragraph_line = get_paragraph_line(cursor_line, document_lines);
  std::u32string joined = paragraph_text(paragraph_line);
  int offset = logical_cursor_offset();

  if (offset >= static_cast<int>(joined.size())) {
    // Nothing after the cursor in this paragraph; when it floats
    // past the visible text just pull it back one cell. Otherwise the
    // hard break is deleted and the next paragraph joins up — the helper
    // owns the document-end no-op.
    if (offset > display_width(visual_line().text)) {
      --cursor_column;
      return true;
    }
    return join_with_next(paragraph_line);
  }

  std::u32string new_text = joined;
  new_text.erase(static_cast<size_t>(offset), 1);

  int final_line = find_last_line_of_paragraph(document_lines, paragraph_line);
  std::vector<Line> rebuilt = wrap_text(new_text, max_width);
  document_lines.erase(document_lines.begin() + paragraph_line,
                       document_lines.begin() + final_line + 1);
  document_lines.insert(document_lines.begin() + paragraph_line,
                        std::make_move_iterator(rebuilt.begin()),
                        std::make_move_iterator(rebuilt.end()));

  restore_cursor(paragraph_line,
                 std::min(offset, static_cast<int>(new_text.size())));
  return true;
}

// Kill from the start of the current logical line to the cursor.
bool WordWrapEditor::delete_to_line_start() {
  int paragraph_line = get_paragraph_line(cursor_line, document_lines);
  int offset = logical_cursor_offset();
  int final_line = find_last_line_of_paragraph(document_lines, paragraph_line);

  if (offset > 0) {
    // Cut the paragraph's own prefix before the cursor.
    std::u32string joined = paragraph_text(paragraph_line);
    size_t off =
        static_cast<size_t>(std::min(offset, static_cast<int>(joined.size())));
    std::u32string suffix = joined.substr(off);

    std::vector<Line> rebuilt = wrap_text(suffix, max_width);
    document_lines.erase(document_lines.begin() + paragraph_line,
                         document_lines.begin() + final_line + 1);
    document_lines.insert(document_lines.begin() + paragraph_line,
                          std::make_move_iterator(rebuilt.begin()),
                          std::make_move_iterator(rebuilt.end()));
    restore_cursor(paragraph_line, 0);
    return true;
  }

  // On the paragraph's first character: join with the paragraph above.
  if (paragraph_line == 0) {
    return false;
  }
  int prev_y = get_paragraph_line(paragraph_line - 1, document_lines);
  std::u32string combined =
      paragraph_text(prev_y) + paragraph_text(paragraph_line);
  std::vector<Line> rebuilt = wrap_text(combined, max_width);
  document_lines.erase(document_lines.begin() + prev_y,
                       document_lines.begin() + final_line + 1);
  document_lines.insert(document_lines.begin() + prev_y,
                        std::make_move_iterator(rebuilt.begin()),
                        std::make_move_iterator(rebuilt.end()));
  // TEDI parks the cursor at the leftmost character.
  restore_cursor(prev_y, 0);
  return true;
}

// Kill from the cursor to the end of the current logical line.
bool WordWrapEditor::delete_to_line_end() {
  int paragraph_line = get_paragraph_line(cursor_line, document_lines);
  int offset = logical_cursor_offset();
  int final_line = find_last_line_of_paragraph(document_lines, paragraph_line);
  std::u32string joined = paragraph_text(paragraph_line);

  if (offset >= static_cast<int>(joined.size())) {
    // Nothing to the right within this paragraph. When the cursor
    // floats past the visible text, pull it back one cell.
    if (offset > display_width(visual_line().text)) {
      --cursor_column;
      return true;
    }
    return false;
  }

  if (offset == 0) {
    // Kill the entire paragraph; the next line becomes the cursor's.
    document_lines.erase(document_lines.begin() + paragraph_line,
                         document_lines.begin() + final_line + 1);
    if (document_lines.empty()) {
      document_lines.emplace_back(U"", false);
    }
    cursor_line =
        std::min(paragraph_line, static_cast<int>(document_lines.size()) - 1);
    int w =
        display_width(document_lines[static_cast<size_t>(cursor_line)].text);
    cursor_column = std::min(cursor_column, w);
    return true;
  }

  size_t off =
      static_cast<size_t>(std::min(offset, static_cast<int>(joined.size())));
  std::u32string kept = joined.substr(0, off);
  std::vector<Line> rebuilt = wrap_text(kept, max_width);
  document_lines.erase(document_lines.begin() + paragraph_line,
                       document_lines.begin() + final_line + 1);
  document_lines.insert(document_lines.begin() + paragraph_line,
                        std::make_move_iterator(rebuilt.begin()),
                        std::make_move_iterator(rebuilt.end()));
  // The cursor keeps its logical offset; re-resolve it on the cut text.
  restore_cursor(paragraph_line,
                 std::min(offset, static_cast<int>(kept.size())));
  return true;
}

// Remove the whole logical line under the cursor (TEDI: delete_line).
bool WordWrapEditor::delete_line() {
  int paragraph_line = get_paragraph_line(cursor_line, document_lines);
  int final_line = find_last_line_of_paragraph(document_lines, paragraph_line);
  document_lines.erase(document_lines.begin() + paragraph_line,
                       document_lines.begin() + final_line + 1);
  if (document_lines.empty()) {
    document_lines.emplace_back(U"", false);
    cursor_line = 0;
    cursor_column = 0;
    return true;
  }
  // TEDI keeps (x, y): same coordinates, one line up in content.
  cursor_line =
      std::min(paragraph_line, static_cast<int>(document_lines.size()) - 1);
  int w = display_width(document_lines[static_cast<size_t>(cursor_line)].text);
  cursor_column = std::min(cursor_column, w);
  return true;
}

// -- helper methods -----------------------------------------------------------

// Logical text of the paragraph starting at visual index paragraph_line.
std::u32string WordWrapEditor::paragraph_text(int paragraph_line) const {
  int final_line = find_last_line_of_paragraph(document_lines, paragraph_line);
  std::u32string result;

  for (int i = paragraph_line; i <= final_line; ++i) {
    if (i > paragraph_line) {
      result += U' ';  // soft break space
    }
    result += document_lines[static_cast<size_t>(i)].text;
  }

  return result;
}

// Logical text before the cursor within its paragraph (chars, not cells).
std::u32string WordWrapEditor::paragraph_prefix() const {
  int paragraph_line = get_paragraph_line(cursor_line, document_lines);
  std::vector<std::u32string> parts;
  for (int y = paragraph_line; y < cursor_line; ++y) {
    parts.push_back(document_lines[static_cast<size_t>(y)].text);
  }
  const Line& line = visual_line();
  // A floating cursor clamps to the visible text of its line.
  int x = std::min(cursor_column, display_width(line.text));
  size_t char_idx = position_in_text(line.text, x);
  parts.push_back(line.text.substr(0, char_idx));

  std::u32string result;
  for (const auto& part : parts) {
    if (!part.empty()) {
      if (!result.empty()) {
        result += U' ';
      }
      result += part;
    }
  }
  return result;
}

// Offset of the cursor inside its paragraph's joined text.
int WordWrapEditor::logical_cursor_offset() const {
  int paragraph_line = get_paragraph_line(cursor_line, document_lines);
  int offset = 0;
  for (int y = paragraph_line; y <= cursor_line; ++y) {
    int w = display_width(document_lines[static_cast<size_t>(y)].text);
    if (y == cursor_line) {
      offset += std::min(cursor_column, w);
    } else {
      offset += w + 1;  // the implicit soft-break space
    }
  }
  return offset;
}

// Place the cursor at logical `target_offset` (in cells) within the
// paragraph whose head is at visual index paragraph_line.
void WordWrapEditor::restore_cursor(int paragraph_line, int target_offset) {
  int n = static_cast<int>(document_lines.size());
  int y = 0;
  while (true) {
    int idx = paragraph_line + y;
    if (idx >= n) {
      break;
    }
    const Line& line = document_lines[static_cast<size_t>(idx)];
    // The rebuilt paragraph starts at paragraph_line; once we meet another
    // head below it we are outside our paragraph and must stop.
    if (y > 0 && !line.is_continuation_line) {
      break;
    }
    int w = display_width(line.text);
    if (target_offset <= w || idx == n - 1) {
      cursor_column = std::min(target_offset, w);
      cursor_line = idx;
      return;
    }
    target_offset -= w + 1;  // the implicit soft-break space follows
    ++y;
  }
  // The paragraph wrapped away entirely: land on its head.
  cursor_line = (paragraph_line < n) ? paragraph_line : std::max(0, n - 1);
  cursor_column = 0;
}

// Join the paragraph at paragraph_line with the one above (hard break gone).
// Both paragraphs' logical texts concatenate directly — the deleted hard
// break contributes nothing — and the combined text rewraps as one
// paragraph. The cursor lands where the break was: at the join point, the
// end of the former first paragraph's text. (pyterm parity:
// word_wrap_editor._join_with_previous.)
bool WordWrapEditor::join_with_previous(int paragraph_line) {
  int previous_paragraph_line =
      get_paragraph_line(paragraph_line - 1, document_lines);
  int last_y = find_last_line_of_paragraph(document_lines, paragraph_line);
  std::u32string previous_text = paragraph_text(previous_paragraph_line);
  // Captured BEFORE the splice: the cursor lands at the join point.
  const int join_offset = display_width(previous_text);
  std::u32string joined = previous_text + paragraph_text(paragraph_line);
  std::vector<Line> rebuilt = wrap_text(joined, max_width);
  document_lines.erase(document_lines.begin() + previous_paragraph_line,
                       document_lines.begin() + last_y + 1);
  document_lines.insert(document_lines.begin() + previous_paragraph_line,
                        std::make_move_iterator(rebuilt.begin()),
                        std::make_move_iterator(rebuilt.end()));
  restore_cursor(previous_paragraph_line, join_offset);
  return true;
}

// Mirror of join_with_previous: the next paragraph's text moves up,
// rewrapping together with this one. The cursor stays at the end of this
// paragraph's text — exactly where the deleted break was. The document's
// last paragraph has no break below it: a no-op. (pyterm parity:
// word_wrap_editor._join_with_next; its None-slot skipping has no C++
// counterpart — a vector<Line> cannot hold holes.)
bool WordWrapEditor::join_with_next(int paragraph_line) {
  if (paragraph_line + 1 >= static_cast<int>(document_lines.size())) {
    return false;  // last paragraph: no break to delete
  }
  const int next_paragraph_line = paragraph_line + 1;
  int next_last_y =
      find_last_line_of_paragraph(document_lines, next_paragraph_line);
  std::u32string this_text = paragraph_text(paragraph_line);
  // Captured BEFORE the splice: the cursor stays at the join point.
  const int join_offset = display_width(this_text);
  std::u32string joined = this_text + paragraph_text(next_paragraph_line);
  std::vector<Line> rebuilt = wrap_text(joined, max_width);
  document_lines.erase(document_lines.begin() + paragraph_line,
                       document_lines.begin() + next_last_y + 1);
  document_lines.insert(document_lines.begin() + paragraph_line,
                        std::make_move_iterator(rebuilt.begin()),
                        std::make_move_iterator(rebuilt.end()));
  restore_cursor(paragraph_line, join_offset);
  return true;
}

}  // namespace fkcpp::term

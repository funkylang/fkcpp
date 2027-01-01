#include <fkcpp/wm/text_editor.hpp>

#include <algorithm>  // std::clamp (the setter floors)
#include <cstddef>    // std::size_t
#include <string_view>
#include <utility>    // std::move

#include <fkcpp/unicode.hpp>  // encode / decode_next / char_width

namespace fkcpp::wm {

namespace {

// One decoded code point: its value, where the next one starts, and the
// terminal cells it occupies. Invalid leading sequences report U+FFFD
// (decode_next's total semantics) and consume their lead bytes, so
// navigation and rendering never stall on malformed input.
struct decoded_code_point {
  char32_t code_point;
  std::size_t end;
  int cell_width;
};

decoded_code_point decode_at(const std::string& text, std::size_t position) {
  if (position >= text.size()) {
    return {U'\0', position, 0};
  }
  std::size_t after = position;
  const char32_t code_point = unicode::decode_next(
      reinterpret_cast<const uint8_t*>(text.data()), text.size(), &after);
  return {code_point, after, unicode::char_width(code_point)};
}

// The start byte of the code point ENDING at `position`: scan back from
// position-1 over continuation bytes (10xxxxxx), bounded by
// MAX_CODE_POINT_BYTES — stray continuation bytes in malformed input cannot
// run to the document head.
std::size_t previous_code_point_start(const std::string& text,
                                      std::size_t position) {
  if (position == 0) {
    return 0;
  }
  std::size_t start = position - 1;  // the target code point's last byte
  int look_back = unicode::MAX_CODE_POINT_BYTES - 1;
  while (start > 0 && look_back-- > 0 &&
         (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80) {
    --start;
  }
  return start;
}

// The cell column the cursor sits at: the summed cell widths of every code
// point before it. Zero-width combining marks add no cell — the cursor
// lands on the cell of the glyph they join.
int cells_before(const std::string& text, std::size_t position) {
  int cells = 0;
  std::size_t at = 0;
  while (at < position) {
    const decoded_code_point decoded = decode_at(text, at);
    cells += decoded.cell_width;
    at = decoded.end;
  }
  return cells;
}

}  // namespace

void text_editor::set_text(std::string new_text) {
  document = std::move(new_text);
  cursor = std::clamp(cursor, 0, static_cast<int>(document.size()));
}

void text_editor::set_cursor_position(int position) {
  std::size_t clamped = static_cast<std::size_t>(
      std::clamp(position, 0, static_cast<int>(document.size())));
  // Snap onto a code point start: a raw offset inside a multi-byte glyph
  // lands on that glyph's first byte — the cursor always sits ON a code
  // point, the mid-glyph state cannot exist. (The byte at the clamped
  // position is a continuation byte only when it sits inside one.)
  while (clamped > 0 && clamped < document.size() &&
         (static_cast<unsigned char>(document[clamped]) & 0xC0) == 0x80) {
    --clamped;
  }
  cursor = static_cast<int>(clamped);
}

bool text_editor::apply_key(const term::KeyEvent& key) {
  if (key.is_printable()) {
    // A printable code point inserts at the cursor — encoded to UTF-8 so
    // the document stays a valid byte string whatever the source was.
    const std::size_t position = static_cast<std::size_t>(cursor);
    std::string insertion;
    unicode::encode(insertion, static_cast<char32_t>(key.code));
    document.insert(position, insertion);
    cursor = static_cast<int>(position + insertion.size());
    return true;
  }
  switch (key.code) {
    case term::KC::BACKSPACE: {
      if (cursor == 0) {
        return false;  // nothing before the cursor — no-op, not a failure
      }
      const std::size_t start =
          previous_code_point_start(document, static_cast<std::size_t>(cursor));
      document.erase(start, static_cast<std::size_t>(cursor) - start);
      cursor = static_cast<int>(start);
      return true;
    }
    case term::KC::CURSOR_LEFT: {
      if (cursor == 0) {
        return false;
      }
      cursor = static_cast<int>(
          previous_code_point_start(document, static_cast<std::size_t>(cursor)));
      return true;
    }
    case term::KC::CURSOR_RIGHT: {
      const std::size_t position = static_cast<std::size_t>(cursor);
      if (position >= document.size()) {
        return false;
      }
      cursor = static_cast<int>(decode_at(document, position).end);
      return true;
    }
    case term::KC::HOME: {
      if (cursor == 0) {
        return false;
      }
      cursor = 0;
      return true;
    }
    case term::KC::END: {
      const int end = static_cast<int>(document.size());
      if (cursor == end) {
        return false;
      }
      cursor = end;
      return true;
    }
    default:
      // Every control combination — TAB, RETURN, the ctrl/space family —
      // belongs to the app's command layer; the widget stays untouched.
      return false;
  }
}

void text_editor::render(term::Canvas& canvas, int column, int row,
                         int width) const {
  // The visible prefix: code points whose cells fit within `width` — the
  // hard cut of wrap-off mode. A wide glyph that does not fit ends the
  // line; it is never half-drawn.
  std::size_t visible_end = 0;
  int cells_used = 0;
  while (visible_end < document.size()) {
    const decoded_code_point decoded = decode_at(document, visible_end);
    if (cells_used + decoded.cell_width > width) {
      break;
    }
    cells_used += decoded.cell_width;
    visible_end = decoded.end;
  }

  canvas.draw_text(column, row, std::string_view(document.data(), visible_end));

  // A cursor beyond the hard cut is not drawn (the v1 limitation the
  // header documents — the find bar's strings fit).
  const int cursor_cell =
      cells_before(document, static_cast<std::size_t>(cursor));
  if (cursor_cell >= width) {
    return;
  }

  // The cursor cell in reversed colours: save the canvas's drawing state,
  // swap, draw the marked glyph, restore. Two shapes — the code point the
  // cursor sits ON (mid-text; wide glyphs reverse across both their cells),
  // or a space block when it sits at the end of the visible text.
  const uint32_t saved_fg = canvas.drawing_fg_color();
  const uint32_t saved_bg = canvas.drawing_bg_color();
  canvas.set_fg_color(saved_bg);
  canvas.set_bg_color(saved_fg);
  if (static_cast<std::size_t>(cursor) < visible_end) {
    const decoded_code_point at_cursor = decode_at(document, cursor);
    canvas.draw_text(column + cursor_cell, row,
                     std::string_view(document.data() + cursor,
                                      at_cursor.end - cursor));
  } else {
    canvas.draw_text(column + cursor_cell, row, std::string_view(" "));
  }
  canvas.set_fg_color(saved_fg);
  canvas.set_bg_color(saved_bg);
}

}  // namespace fkcpp::wm
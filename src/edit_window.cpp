#include <fkcpp/edit_window.hpp>
#include <fkcpp/unicode.hpp>  // For display_width, char_width

#include <algorithm>  // For std::max, std::min

namespace fkcpp::term {

// Split text into physical screen rows of at most `width` cells (faithful
// port of pyterm's physical_rows, edit_window.py:35-64). Display-only
// projection: an overflowing line is hard-cut so no physical row exceeds
// the terminal; a fitting line passes through as a single row. A single
// glyph wider than the whole row is emitted alone.
std::vector<std::u32string> physical_rows(const std::u32string& text,
                                          int width) {
  if (text.empty() || unicode::display_width(text) <= width) {
    return {text};
  }
  std::vector<std::u32string> rows;
  auto pos = text.begin();
  while (pos != text.end()) {
    auto scan = pos;
    int row_width = 0;
    while (scan != text.end()) {
      const int char_width = unicode::char_width(*scan);
      if (row_width + char_width > width) {
        break;
      }
      row_width += char_width;
      ++scan;
    }
    if (scan == pos) {
      // A single glyph wider than the whole row: emit it alone.
      rows.emplace_back(1, *pos);
      ++pos;
      continue;
    }
    rows.emplace_back(pos, scan);
    pos = scan;
  }
  return rows;
}

// All physical rows of the document, top to bottom (pyterm _physical_doc):
// every visual line hard-split so no row exceeds the terminal width.
std::vector<std::u32string> EditWindow::physical_doc() const {
  const int width = terminal_window->width;
  std::vector<std::u32string> all_rows;
  for (const auto& line : editor_document.lines()) {
    for (auto& row : physical_rows(line.text, width)) {
      all_rows.push_back(std::move(row));
    }
  }
  return all_rows;
}

// Index of the cursor's physical row within the whole document (pyterm
// _cursor_physical_row): walk the lines, counting chunks; on the cursor's
// line find the chunk covering the cursor column — a floating cursor stays
// on its line's last chunk.
int EditWindow::cursor_physical_row() const {
  const int width = terminal_window->width;
  const auto& lines = editor_document.lines();
  int rows_so_far = 0;
  int line_index = 0;
  for (const auto& line : lines) {
    if (line_index > editor_document.cursor_line) {
      break;
    }
    auto chunks = physical_rows(line.text, width);
    if (line_index == editor_document.cursor_line) {
      int column = editor_document.cursor_column;
      for (auto chunk = chunks.begin(); chunk != chunks.end(); ++chunk) {
        const int chunk_width = unicode::display_width(*chunk);
        if (column <= chunk_width) {
          return rows_so_far + static_cast<int>(chunk - chunks.begin());
        }
        column -= chunk_width;
      }
      return rows_so_far + static_cast<int>(chunks.size()) - 1;
    }
    rows_so_far += static_cast<int>(chunks.size());
    ++line_index;
  }
  return std::max(rows_so_far - 1, 0);
}

EditWindow::EditWindow(Terminal* terminal, int anchor_row, int band_max_height,
                       GrowDirection grow)
    : terminal_window(terminal),
      editor_document(terminal->width),
      max_height(band_max_height),
      grow_direction(grow) {
  // Initialize scroll offset to bottom for "up" growth
  if (grow == GrowDirection::UP && anchor_row > 0) {
    // For now, start at 0; clamp_scroll will adjust as needed
  }
}

int EditWindow::band_first_row(int /*count*/) const {
  // Calculate first visible row based on growth direction and anchor
  if (grow_direction == GrowDirection::UP) {
    return terminal_window->height - max_height + 1;
  } else {
    return 2;  // Top for downward growth (below any status bar)
  }
}

void EditWindow::clamp_scroll() {
  // Keep the cursor's PHYSICAL row inside the visible band window
  // (pyterm _clamp_scroll).
  int physical_row_count = static_cast<int>(physical_doc().size());

  if (scroll_offset > std::max(0, physical_row_count - max_height)) {
    scroll_offset = std::max(0, physical_row_count - max_height);
  }

  int cursor_row = cursor_physical_row();
  if (cursor_row < scroll_offset) {
    // Typed/deleted our way back above the window: follow up.
    scroll_offset = cursor_row;
  } else if (cursor_row >= scroll_offset + max_height) {
    // Reached or passed the window's bottom edge: scroll so the cursor
    // row becomes the band's last row.
    scroll_offset = cursor_row - max_height + 1;
  }
}

std::vector<std::pair<int, std::u32string>> EditWindow::layout() const {
  // Current visual state as (row, text) pairs — the visible slice of the
  // document's PHYSICAL-row projection (pyterm layout). Each row is at
  // most `width` cells, so nothing is clipped when drawn.
  auto doc_rows = physical_doc();
  int start_row = std::max(0, scroll_offset);
  int end_row =
      std::min(static_cast<int>(doc_rows.size()), scroll_offset + max_height);

  std::vector<std::pair<int, std::u32string>> rows;
  int first_visible_screen_row = band_first_row(end_row - start_row);

  for (int physical_row = start_row; physical_row < end_row; ++physical_row) {
    rows.emplace_back(first_visible_screen_row + (physical_row - start_row),
                      doc_rows[physical_row]);
  }

  return rows;
}

void EditWindow::render() {
  // Pure Canvas painting: this widget writes desired-state cells and the
  // cursor position ONLY — it never touches io or flushes (design doc §12).
  // The application decides when to emit: terminal.update() produces the
  // diff string and the app writes it through its own io-object.
  auto visible_rows = layout();

  // Clear ONLY this window's band, not the whole surface — app content
  // outside the band (e.g. an app-drawn title row) must survive. The band's
  // FULL extent is cleared, not just the current content rows, so stale text
  // from a previously longer document still disappears when content shrinks.
  // Rows are 1-based screen rows here (band_first_row/layout convention);
  // the Canvas is 0-based. Out-of-band parts of the rectangle skip themselves
  // (clear_region is bounds-checked per cell). Funky needs value-splicing to
  // do this purely functionally; with a mutable C++ buffer it's one call.
  int band_first = band_first_row(static_cast<int>(visible_rows.size())) - 1;
  terminal_window->clear_region(0, band_first, terminal_window->width,
                                max_height);

  // Draw each line using Canvas
  for (const auto& [row, text] : visible_rows) {
    terminal_window->draw_text(0, row - 1, text);  // Canvas is 0-based
  }

  // Update cursor position if it moved. The band/screen convention here is
  // 1-based; the Canvas is 0-based.
  int screen_cursor_row = cursor_row();
  int screen_cursor_column = cursor_col();
  const int canvas_cursor_row = screen_cursor_row - 1;
  const int canvas_cursor_column = screen_cursor_column - 1;
  terminal_window->set_cursor(canvas_cursor_column, canvas_cursor_row);
}

void EditWindow::focus() {
  if (!focused) {
    terminal_window->show_cursor();
    focused = true;
  }
}

void EditWindow::blur() {
  if (focused) {
    terminal_window->hide_cursor();
    focused = false;
  }
}

void EditWindow::resize() {
  // Reflow editor for new terminal width
  editor_document.set_max_width(terminal_window->width);
  clamp_scroll();
  render();
}

bool EditWindow::handle_key(const KeyEvent* key) {
  // Delegate to editor, update scroll if needed, re-render
  bool changed = editor_document.handle_key(key);

  if (changed) {
    clamp_scroll();
    render();
  }

  return changed;
}

int EditWindow::cursor_row() const {
  // (row, col) of the cursor in screen coordinates (pyterm
  // cursor_position): the band's first row for the visible count, plus
  // the cursor's physical row clamped into the band window.
  int count = std::min(static_cast<int>(physical_doc().size()), max_height);
  int first_row = band_first_row(count);
  int band_index = std::max(0, std::min(cursor_physical_row() - scroll_offset,
                                        std::max(count - 1, 0)));
  return first_row + band_index;
}

int EditWindow::cursor_col() const {
  // Faithful to pyterm cursor_position (edit_window.py:171): the RAW
  // visual column + 1. NOTE: for a visual line overflowing the terminal
  // width the hardware cursor therefore addresses a column past the end
  // of the chunk's screen row and the terminal clamps it — pyterm has
  // the same behaviour; a chunk-relative column would be a deliberate
  // divergence and is NOT done here (flagged to Michael).
  return editor_document.cursor_column + 1;
}

void EditWindow::set_text(const std::u32string& new_text) {
  // Set new text and re-render
  editor_document.set_text(new_text);
  clamp_scroll();
  render();
}

}  // namespace fkcpp::term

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
  std::size_t pos = 0;
  const std::size_t n = text.size();
  while (pos < n) {
    int w = 0;
    std::size_t i = pos;
    while (i < n) {
      int cw = unicode::char_width(text[i]);
      if (w + cw > width) {
        break;
      }
      w += cw;
      ++i;
    }
    if (i == pos) {
      // A single glyph wider than the whole row: emit it alone.
      rows.emplace_back(1, text[pos]);
      ++pos;
      continue;
    }
    rows.emplace_back(text.substr(pos, i - pos));
    pos = i;
  }
  return rows;
}

// All physical rows of the document, top to bottom (pyterm _physical_doc):
// every visual line hard-split so no row exceeds the terminal width.
std::vector<std::u32string> EditWindow::physical_doc() const {
  const int width = term_->width();
  std::vector<std::u32string> phys;
  for (const auto& line : editor_.lines()) {
    for (auto& row : physical_rows(line.text, width)) {
      phys.push_back(std::move(row));
    }
  }
  return phys;
}

// Index of the cursor's physical row within the whole document (pyterm
// _cursor_physical_row): walk the lines, counting chunks; on the cursor's
// line find the chunk covering cursor_x — a floating cursor stays on its
// line's last chunk.
int EditWindow::cursor_physical_row() const {
  const int width = term_->width();
  int row = 0;
  const auto& lines = editor_.lines();
  for (int y = 0; y < static_cast<int>(lines.size()); ++y) {
    auto chunks = physical_rows(lines[y].text, width);
    if (y > editor_.cursor_y()) {
      break;
    }
    if (y == editor_.cursor_y()) {
      int x = editor_.cursor_x();
      for (int i = 0; i < static_cast<int>(chunks.size()); ++i) {
        int cw = unicode::display_width(chunks[i]);
        if (x <= cw) {
          return row + i;
        }
        x -= cw;
      }
      return row + static_cast<int>(chunks.size()) - 1;
    }
    row += static_cast<int>(chunks.size());
  }
  return std::max(row - 1, 0);
}

EditWindow::EditWindow(Terminal* term, int anchor_row, int max_height,
                       GrowDirection grow)
  : term_(term),
  editor_(term->width()),
  max_height_(max_height),
  grow_direction_(grow) {
  // Initialize scroll offset to bottom for "up" growth
  if (grow == GrowDirection::Up && anchor_row > 0) {
    // For now, start at 0; clamp_scroll will adjust as needed
  }
}

int EditWindow::band_first_row(int /*count*/) const {
  // Calculate first visible row based on growth direction and anchor
  if (grow_direction_ == GrowDirection::Up) {
    return term_->height() - max_height_ + 1;
  } else {
    return 2;  // Top for downward growth (below any status bar)
  }
}

void EditWindow::clamp_scroll() {
  // Keep the cursor's PHYSICAL row inside the visible band window
  // (pyterm _clamp_scroll).
  int n_phys = static_cast<int>(physical_doc().size());

  if (scroll_offset_ > std::max(0, n_phys - max_height_)) {
    scroll_offset_ = std::max(0, n_phys - max_height_);
  }

  int cursor_row = cursor_physical_row();
  if (cursor_row < scroll_offset_) {
    // Typed/deleted our way back above the window: follow up.
    scroll_offset_ = cursor_row;
  } else if (cursor_row >= scroll_offset_ + max_height_) {
    // Reached or passed the window's bottom edge: scroll so the cursor
    // row becomes the band's last row.
    scroll_offset_ = cursor_row - max_height_ + 1;
  }
}

std::vector<std::pair<int, std::u32string>> EditWindow::layout() const {
  // Current visual state as (row, text) pairs — the visible slice of the
  // document's PHYSICAL-row projection (pyterm layout). Each row is at
  // most `width` cells, so nothing is clipped when drawn.
  auto doc_rows = physical_doc();
  int start_row = std::max(0, scroll_offset_);
  int end_row = std::min(static_cast<int>(doc_rows.size()),
                         scroll_offset_ + max_height_);

  std::vector<std::pair<int, std::u32string>> result;
  int first_visible_screen_row = band_first_row(end_row - start_row);

  for (int i = start_row; i < end_row; ++i) {
    result.emplace_back(first_visible_screen_row + (i - start_row),
                        doc_rows[i]);
  }

  return result;
}

void EditWindow::render() {
  // Pure Canvas painting: this widget writes desired-state cells and the
  // cursor position ONLY — it never touches io or flushes (design doc §12).
  // The application decides when to emit: terminal.update() produces the
  // diff string and the app writes it through its own io-object.
  auto new_layout = layout();

  // Clear ONLY this window's band, not the whole surface — app content
  // outside the band (e.g. an app-drawn title row) must survive. The band's
  // FULL extent is cleared, not just the current content rows, so stale text
  // from a previously longer document still disappears when content shrinks.
  // Rows are 1-based screen rows here (band_first_row/layout convention);
  // the Canvas is 0-based. Out-of-band parts of the rectangle skip themselves
  // (clear_region is bounds-checked per cell). Funky needs value-splicing to
  // do this purely functionally; with a mutable C++ buffer it's one call.
  int band_first = band_first_row(static_cast<int>(new_layout.size())) - 1;
  term_->clear_region(0, band_first, term_->width(), max_height_);

  // Draw each line using Canvas
  for (const auto& [row, text] : new_layout) {
    term_->draw_text(0, row - 1, text);  // Canvas is 0-based
  }

  // Update cursor position if it moved
  int crow = cursor_row();
  int ccol = cursor_col();
  term_->set_cursor(ccol - 1, crow - 1);  // Convert to 0-based
}

void EditWindow::focus() {
  if (!focused_) {
    term_->show_cursor();
    focused_ = true;
  }
}

void EditWindow::blur() {
  if (focused_) {
    term_->hide_cursor();
    focused_ = false;
  }
}

void EditWindow::resize() {
  // Reflow editor for new terminal width
  editor_.set_max_width(term_->width());
  clamp_scroll();
  render();
}

bool EditWindow::handle_key(const KeyEvent* key) {
  // Delegate to editor, update scroll if needed, re-render
  bool changed = editor_.handle_key(key);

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
  int count = std::min(static_cast<int>(physical_doc().size()), max_height_);
  int first_row = band_first_row(count);
  int band_index = std::max(0, std::min(cursor_physical_row() - scroll_offset_,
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
  return editor_.cursor_x() + 1;
}

void EditWindow::set_text(const std::u32string& new_text) {
  // Set new text and re-render
  editor_.set_text(new_text);
  clamp_scroll();
  render();
}

}  // namespace fkcpp::term

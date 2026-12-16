#include <fkcpp/edit_window.hpp>
#include <fkcpp/unicode.hpp>  // For display_width, char_width

#include <algorithm>  // For std::max, std::min

namespace fkcpp::term {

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
  // Keep cursor visible in band window
  int n_phys = static_cast<int>(editor_.lines().size());

  if (scroll_offset_ > std::max(0, n_phys - max_height_)) {
    scroll_offset_ = std::max(0, n_phys - max_height_);
  }

  int cursor_row = editor_.cursor_y();
  if (cursor_row < scroll_offset_) {
    scroll_offset_ = cursor_row;
  } else if (cursor_row >= scroll_offset_ + max_height_) {
    scroll_offset_ = cursor_row - max_height_ + 1;
  }
}

std::vector<std::pair<int, std::u32string>> EditWindow::layout() const {
  // Return visible slice of document as (row, text) pairs
  const auto& doc_lines = editor_.lines();
  int total_rows = static_cast<int>(doc_lines.size());

  // Calculate visible range
  int start_row = std::max(0, scroll_offset_);
  int end_row = std::min(total_rows, scroll_offset_ + max_height_);

  std::vector<std::pair<int, std::u32string>> result;
  int first_visible_screen_row = band_first_row(end_row - start_row);

  for (int i = start_row; i < end_row; ++i) {
    // Get visual line text (already wrapped by editor)
    result.emplace_back(first_visible_screen_row + (i - start_row),
                        doc_lines[i].text);
  }

  return result;
}

void EditWindow::render() {
  // Use Canvas-based rendering instead of manual escape sequences
  auto new_layout = layout();

  // Clear the ENTIRE visible area (not just column 0)
  for (int row = 0; row < term_->height(); ++row) {
    for (int col = 0; col < term_->width(); ++col) {
      term_->clear_cell(col, row);
    }
  }

  // Draw each line using Canvas
  for (const auto& [row, text] : new_layout) {
    term_->draw_text(0, row - 1, text);  // Canvas is 0-based
  }

  // Update cursor position if it moved
  int crow = cursor_row();
  int ccol = cursor_col();
  term_->set_cursor(ccol - 1, crow - 1);  // Convert to 0-based

  // Now flush via Terminal's render (compares canvas vs current_buffer)
  term_->render();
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
  // Calculate screen row for cursor position
  int first_row = band_first_row(max_height_);
  int cursor_physical_row = editor_.cursor_y();

  // Adjust for scroll offset
  int band_index = std::max(0, cursor_physical_row - scroll_offset_);

  return first_row + band_index;
}

int EditWindow::cursor_col() const {
  // Cursor column (1-based)
  return editor_.cursor_x() + 1;
}

void EditWindow::set_text(const std::u32string& new_text) {
  // Set new text and re-render
  editor_.set_text(new_text);
  clamp_scroll();
  render();
}

}  // namespace fkcpp::term

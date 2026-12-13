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
  // Update with minimal writes: only changed rows
  auto new_layout = layout();
  int width = term_->width();
  
  std::unordered_map<int, std::u32string> new_rows;
  for (const auto& [row, text] : new_layout) {
    new_rows[row] = text;
  }

  // Find changed and removed rows
  std::vector<int> changed;
  std::vector<int> removed;
  
  for (const auto& [row, text] : new_layout) {
    auto it = last_rendered_.find(row);
    if (it == last_rendered_.end() || it->second != text) {
      changed.push_back(row);
    }
  }
  
  for (const auto& [row, text] : last_rendered_) {
    if (new_rows.find(row) == new_rows.end()) {
      removed.push_back(row);
    }
  }

  // Check if cursor moved
  int term_cursor_row = term_->cursor_row();
  int term_cursor_col = term_->cursor_col();
  int crow = cursor_row();
  int ccol = cursor_col();
  bool cursor_moved = (term_cursor_row != crow || term_cursor_col != ccol);

  // Early exit if nothing changed
  if (changed.empty() && removed.empty() && !cursor_moved) {
    return;
  }

  // Build output chunks. Read every row's text from new_rows BEFORE it is
  // moved into the cache below: after std::move the source map is emptied,
  // and operator[] would then default-construct blank rows instead of
  // returning the intended text.
  std::string chunks;
  
  for (int row : changed) {
    const auto& text = new_rows.at(row);
    
    // Move cursor to this position
    chunks += "\x1b[" + std::to_string(row) + ";1H";
    
    // Write text with padding to clear old content
    std::string utf8_text;
    for (char32_t cp : text) {
      unicode::encode(utf8_text, cp);
    }
    
    int text_width = unicode::display_width(text);
    int pad_spaces = std::max(0, width - text_width);
    chunks += utf8_text + std::string(pad_spaces, ' ');
  }
  
  for (int row : removed) {
    // Blank rows the band no longer uses
    chunks += "\x1b[" + std::to_string(row) + ";1H";
    chunks += std::string(width, ' ');
  }

  if (cursor_moved) {
    chunks += "\x1b[" + std::to_string(crow) + ";" + std::to_string(ccol) + "H";
  }

  term_->write_raw(chunks);

  // Now that the write is done, hand new_rows to the cache for the next diff.
  last_rendered_ = std::move(new_rows);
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

bool EditWindow::handle_key(const KeyEvent& key) {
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

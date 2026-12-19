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
    bool handle_key(const KeyEvent* key);

    // Rendering - paints the Canvas only (pure desired state, design doc
    // §12); the app emits via Terminal::update() + io.write()
    void render();

    // Cursor control (desired-state flags; update() emits the visibility
    // change — no direct io here)
    void focus();
    void blur();

    // Resize for terminal size change
    void resize();

    // Text access
    std::u32string text() const { return editor_.text(); }
    void set_text(const std::u32string& new_text);

    // Geometry
    int cursor_row() const; // Screen row (1-based)
    int cursor_col() const; // Screen column (1-based)

  private:
    Terminal* term_;
    WordWrapEditor editor_;
    int scroll_offset_ = 0; // Physical row at top of visible band

    // Track what we've rendered for change detection
    std::unordered_map<int, std::u32string> last_rendered_;

    // Band geometry helpers
    int band_first_row(int count) const;
    std::vector<std::pair<int, std::u32string> > layout() const;
    void clamp_scroll();

    // Display projection (pyterm edit_window.py:35-145): the document's
    // visual lines hard-cut into PHYSICAL screen rows of at most the
    // terminal width. Layout, scrolling and cursor mapping index physical
    // rows — the data model itself is never cut. Without this projection a
    // visual line longer than the width (an unbreakable token) is clipped
    // by the canvas and its tail characters are lost on screen.
    std::vector<std::u32string> physical_doc() const;
    int cursor_physical_row() const;

    int max_height_;
    GrowDirection grow_direction_;
    bool focused_ = false;
};

// Split text into physical screen rows of at most `width` cells (faithful
// port of pyterm's physical_rows, edit_window.py:35-64). Display-only
// projection (TEDI leaves mid-word cutting to the renderer): an overflowing
// line is hard-cut so no physical row exceeds the terminal; a fitting line
// passes through as a single row. A single glyph wider than the whole row
// is emitted alone.
std::vector<std::u32string> physical_rows(const std::u32string& text,
                                          int width);

}  // namespace fkcpp::term

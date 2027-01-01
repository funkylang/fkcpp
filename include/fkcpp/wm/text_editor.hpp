#pragma once

#include <string>

#include <fkcpp/canvas.hpp>  // term::Canvas — the drawing surface
#include <fkcpp/keys.hpp>    // term::KeyEvent (code = code point or KC::*)

namespace fkcpp::wm {

// A simple text editor widget — one of the family's shared widgets (the
// slider precedent, settled 2026-12-25: widgets live in fkcpp-wm and draw
// through a Canvas). The first consumer is dview's find bar: a fixed
// one-text-line band (Funky's create_window SIZE = 1, editor.fky:2157 —
// TEDI's find dialog content is an edit line of the same job); dialog edit
// boxes reuse the same widget later.
//
// SCOPE (settled with Michael, 2027-01-01): a SIMPLE editor — the document
// is ONE visual line held as BYTES (std::string), which matches dview's
// line representation and keeps UTF-8 paste/search substring-safe. Word
// wrap is an ATTRIBUTE of the widget (Michael: "word wrap would be an
// attribute of the widget"), not a class distinction — WRAP-OFF is the
// implemented mode; wrap-ON (folding long lines onto continuation rows)
// arrives with the first consumer that needs it (no speculative building).
// The term layer's EditWindow/WordWrapEditor (Terminal-anchored, wrapping,
// band-growing — the minimal_editor line) stays as it is.
//
// Purity: no io, no event loop — the app feeds key events through
// apply_key() and renders when it wants; fkcpp's widget rules hold (the
// slider shares the DRAWING; apps own the flow).
class text_editor {
 public:
  // Wrap attribute — see the class doc. Setting it changes nothing yet
  // (wrap-off is the only implemented mode); it shapes the API so wrap-on
  // arrives as a mode of THIS widget, never a second class.
  bool word_wrap = false;

  // The document text (bytes) and its cursor: a BYTE OFFSET into the text,
  // 0..text().size(), always at a code point boundary — where a new
  // character inserts, and the left edge of the code point the cursor sits
  // on. set_text clamps it; set_cursor_position snaps a raw offset onto
  // its code point.
  const std::string& text() const { return document; }
  void set_text(std::string new_text);
  int cursor_position() const { return cursor; }
  void set_cursor_position(int position);

  // Apply one key event. HANDLES the editing keys only: printable code
  // points insert (UTF-8 encoded at the cursor), BACKSPACE deletes the
  // code point before the cursor, CURSOR_LEFT/CURSOR_RIGHT step code
  // points, HOME/END jump to the line ends. Everything else — every
  // control combination, TAB, RETURN — reports false and leaves the widget
  // untouched: the app's command layer owns those (dview's field mode
  // dispatches its commands FIRST, then feeds the widget the rest).
  // Returns true when the document or the cursor moved.
  bool apply_key(const term::KeyEvent& key);

  // Render the line into `canvas` at (column, row), clipped to `width`
  // cells: the text in the canvas's current drawing colours, the cursor
  // cell in REVERSED colours (the list highlight's swap pattern — a block
  // under the code point the cursor sits on, or under nothing when it sits
  // at the end). Wide characters occupy their cells; the hard cut clips at
  // the width — no wrap (the attribute's off mode). A cursor beyond the
  // clip is not drawn (v1 limitation: the find bar's strings fit; field
  // scrolling of overlong text is not built speculatively).
  void render(term::Canvas& canvas, int column, int row, int width) const;

 private:
  std::string document;
  int cursor = 0;  // byte offset into `document`
};

}  // namespace fkcpp::wm
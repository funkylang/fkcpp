#pragma once

#include <string>
#include <vector>

namespace fkcpp::wm {

// The modal dialog's content (concept §6.8, R4; Funky's dialog_of object —
// a SINGLE slot, not a stack: creating a dialog replaces the open one).
// v1 carries a title plus text lines; when the dialog widget set grows
// (the small extensible set Michael directs, C5c onward), this struct is
// the vessel that grows — widgets join the content, not raw WM fields.
struct Dialog {
  // Drawn centred on the top border row, over the border itself (Funky's
  // commented-out clear line kept: the title overwrites border cells, no
  // gap). An empty title draws nothing.
  std::string title;

  // The content lines — painted in the current colour scheme's text
  // colour on its background colour (TEDI's model), one row each from
  // the box's content origin (Funky's copy at x+3, y+2). Heights count
  // lines: the box is longest-line + 6 columns by line-count + 4 rows.
  std::vector<std::string> lines;
};

}  // namespace fkcpp::wm

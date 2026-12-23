#pragma once

#include <functional>  // dialog_push_button's activation callback
#include <string>
#include <variant>
#include <vector>

namespace fkcpp::wm {

// A radio-choice group — Funky's data_dialog field widget (widgets.fky's
// radio_button inside data_dialog.fky's label + vertical_group build): a
// label row over one row per option. Each OPTION is an individually
// focusable widget in the reference (every radio button carries
// is_focusable); SPACE or a click on the focused option selects it and
// the choice writes IMMEDIATELY (Funky's field write — list boxes behave
// the same; no OK button needed for the value itself).
struct radio_choice_group {
  // Drawn as its own row above the options when non-empty (Funky's
  // label(push(name ':'))); an empty label contributes no row.
  std::string label;

  // One painted row per option, in display order.
  std::vector<std::string> options;

  // The chosen option's index, or -1 for "nothing chosen yet" (Funky's
  // field starts unset). The app sets an initial choice here; the widget
  // machinery overwrites it while the dialog is displayed.
  int selected_option = -1;
};

// A push button in a dialog's content flow (Funky's push_button,
// widgets.fky:227-280): painted as its own centred row " label " (Funky's
// space-text-space padding), each button an individually FOCUSABLE widget
// in the reference. Activation — SPACE while focused, or the button's
// shortcut letter anywhere while the dialog is displayed (Funky's
// get_rectangle_by_key route) — fires on_activate and CLOSES the dialog
// (Funky's DIALOG_CLOSED + key; fkcpp's WM holds no io to emit events
// through, so the callback IS the action — MenuItem::on_activate's
// precedent). An empty on_activate just closes: the About shape.
struct dialog_push_button {
  std::string label;
  // The letter activating this button anywhere (Funky assigns first-letter-
  // lowercased for plain buttons; OKAY/CANCEL take RETURN/ESCAPE instead —
  // in fkcpp ENTER already acts on the focused button, so a confirmation's
  // CANCEL takes ESC via the grab and needs no letter). '\0' = no letter.
  char shortcut = '\0';
  std::function<void()> on_activate;
};

// One content item: a text line, a radio group, or a push-button row.
// Funky's dialog content is a widget tree laid out into rectangles; fkcpp's
// dialogs paint lines, so the tree flattens to this ordered list — widgets
// join the CONTENT, never raw WM fields (the vessel-growth rule from C5b).
using dialog_item = std::variant<std::string, radio_choice_group,
                                 std::vector<dialog_push_button>>;

// The modal dialog's content (concept §6.8, R4; Funky's dialog_of object —
// a SINGLE display slot plus Michael's FIFO queue, 2026-12-21 ruling).
struct Dialog {
  // Drawn centred on the top border row, over the border itself (Funky's
  // commented-out clear line kept: the title overwrites border cells, no
  // gap). An empty title draws nothing.
  std::string title;

  // The ordered content — text lines, radio groups and button rows in
  // display order. Heights count ROWS (a text line is one; a group its
  // label's row when it has one, plus one per option; a button row one):
  // the box is longest line + 6 columns by row count + 4 rows (Funky's
  // layout_dialog).
  std::vector<dialog_item> content;

  // The focused WIDGET's flat index across all focusable widgets in
  // content order — radio options first-come, then button-row buttons in
  // their order (both are individually focusable in Funky); -1 = none.
  // The WM initializes it to the first focusable widget when a dialog
  // displays (Funky: create_dialog focuses the first focusable widget)
  // and moves it with TAB/SHIFT-TAB; apps read it through the manager's
  // displayed_dialog() while one is open. Queued dialogs carry -1 until
  // their turn displays. (The field kept its C5c name when buttons joined
  // the cycle — the index space is widgets, options included.)
  int focused_option = -1;
};

}  // namespace fkcpp::wm

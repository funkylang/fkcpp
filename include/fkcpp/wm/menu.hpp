#pragma once

#include <functional>  // MenuItem's activation callback
#include <string>
#include <vector>

namespace fkcpp::wm {

// One menu entry: the label as shown, and the callback fired on activation
// (may be empty — a label-only entry). The shortcut letter is assigned by
// the WM automatically (Funky's create_menu algorithm: first unique
// word-start letter of the label, else the first unused letter) — apps
// never pick it, so two entries can never collide within a menu.
struct MenuItem {
  std::string label;
  std::function<void()> on_activate;
};

// One entry's assigned shortcut: the lower-case letter and its 0-based
// position in the label (the popup paints that character RED — Funky's
// create_menu records the position with the letter for exactly this).
// letter '\0' = the entry got no shortcut (every label letter was already
// taken within this menu).
struct MenuShortcut {
  char letter = '\0';
  int label_index = -1;
};

// A menu bar entry: title (its first letter is the Alt activation key —
// drawn BOLD RED per Funky's draw_menus) plus items with their assigned
// shortcuts (assignment order, one per item).
struct Menu {
  std::string title;
  std::vector<MenuItem> items;
  std::vector<MenuShortcut> shortcuts;
};

}  // namespace fkcpp::wm

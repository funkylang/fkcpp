#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace fkcpp::wm {

class Window;  // pointer storage only — this header stays independent of
               // the Window class definition (vector<Window*> needs none)

// A rectangle in canvas cell coordinates (0-based, like Window geometry).
struct PaneRect {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;

  // Value equality — footprints and geometry comparisons (the WM's
  // overlay-footprint restoration diffs rects across passes).
  bool operator==(const PaneRect& other) const = default;
};

// The split axis of an internal node: vertical puts the children side by
// side (a vertical divider — columns), horizontal stacks them (rows).
enum class split_direction { VERTICAL, HORIZONTAL };

// Which edge resize_pane drags.
enum class pane_edge { LEFT, RIGHT, TOP, BOTTOM };

// A pane's identity handle — stamped at construction, compared by value.
// Handles stay meaningful across splits and resizes; closing a pane
// invalidates its handle, and resolving a stale handle throws.
class PaneHandle {
 public:
  PaneHandle() = default;  // null handle — never resolves

  uint64_t pane_identity() const { return identity; }

  bool is_null() const { return identity == 0; }

  bool operator==(const PaneHandle& other) const {
    return identity == other.identity;
  }
  bool operator!=(const PaneHandle& other) const {
    return identity != other.identity;
  }

 private:
  friend class PaneTree;
  explicit PaneHandle(uint64_t pane_id) : identity(pane_id) {}

  uint64_t identity = 0;  // 0 = null handle
};

// One node of the tree: either an internal split or a leaf holding windows.
// Internal nodes own their two children exclusively (unique_ptr); leaves
// carry the rectangle the layout pass assigns plus the ordered window bands
// stacked top-to-bottom inside it. Panes never OWN windows — the
// WindowManager does, and a pane's band list holds non-owning references
// scrubbed on close_window (the same governance as Window* handed to apps).
class PaneNode {
 public:
  // Only the owning tree constructs nodes (identity stamped there,
  // io::job / Window pattern). Non-copyable, non-movable.
  PaneNode(const PaneNode&) = delete;
  PaneNode& operator=(const PaneNode&) = delete;
  PaneNode(PaneNode&&) = delete;
  PaneNode& operator=(PaneNode&&) = delete;

  uint64_t pane_identity() const { return identity; }

  bool is_leaf() const { return first_child == nullptr; }

  // Internal-node state.
  split_direction direction = split_direction::VERTICAL;
  std::unique_ptr<PaneNode> first_child;
  std::unique_ptr<PaneNode> second_child;

  // Split ratio for internal nodes: the first child's share of the parent
  // extent along the split axis, in per-mille (500 = equal halves, the
  // default). Shares survive terminal resizes proportionally — absolute
  // cell offsets would skew when the root bounds change (Funky's layout
  // re-derives everything from scratch on update_size; a share is the
  // smallest state that does the same for a tree). The share applies to
  // the extent MINUS the divider gutter when one is carved (see
  // divider_rect): panes divide the space that is not the border.
  int first_child_share_pero_mille = 500;

  // The pane border of an internal node: a 1-cell gutter carved from the
  // parent rectangle along the split axis, belonging to NO pane — window
  // contents structurally cannot cover it (settled 2026-12-31: borders are
  // the bottom-most layer together with window contents; menus and dialog
  // boxes may overdraw them). The WM paints a rule glyph along it during
  // its own pass, after all window bands and before the overlays. Not
  // carved when the extent is too small to spare a cell (has_divider false;
  // children then stay adjacent). Re-derived by every relayout.
  bool has_divider = false;
  PaneRect divider_rect;

  // Leaf-node state: the canvas rectangle assigned by the layout pass, and
  // the windows stacked inside it in stack order (top band first). Bands
  // are non-owning — the WindowManager owns every window and scrubs the
  // lists on close_window.
  PaneRect rectangle;
  std::vector<Window*> window_bands;

 private:
  friend class PaneTree;

  explicit PaneNode(uint64_t node_identity) : identity(node_identity) {}

  uint64_t identity;

  static uint64_t next_identity() {
    static std::atomic<uint64_t> counter(0);
    return ++counter;
  }
};

// The pane tree: owns the root node, hands out stamped handles, and
// performs the structural operations (split/resize/close)
// plus the rectangle derivation every layout pass starts from. Window-band
// LAYOUT inside leaves lives in the WM — this class knows geometry
// and structure, not windows.
//
// Split semantics: splitting a leaf turns IT into the internal node; the
// two halves are fresh children with new identities, and the original
// handle keeps addressing the same screen region — now the container of
// both halves. The bands move to the FIRST child (the split halves the
// pane, not the stack; the WM re-flows bands on its next layout pass).
class PaneTree {
 public:
  // A fresh tree is a single leaf with a zero rectangle until the WM gives
  // it canvas bounds (relayout_rectangles — every terminal size, Funky's
  // update_size parity).
  //
  // unique_ptr(new ...) rather than make_unique: the PaneNode constructor
  // is private (only the owning tree builds nodes), and make_unique's
  // `new` would run inside <memory> where the friendship does not reach —
  // in C terms, this is the malloc whose ownership transfers immediately.
  PaneTree()
      : root(std::unique_ptr<PaneNode>(
            new PaneNode(PaneNode::next_identity()))) {}

  // Non-copyable, non-movable (identity + exclusive ownership).
  PaneTree(const PaneTree&) = delete;
  PaneTree& operator=(const PaneTree&) = delete;
  PaneTree(PaneTree&&) = delete;
  PaneTree& operator=(PaneTree&&) = delete;

  // The root's handle — the initial single-leaf state (Funky's flat stack
  // is this degenerate tree).
  PaneHandle root_handle() const { return PaneHandle(root->pane_identity()); }

  // Derive every rectangle from the root bounds and the stored shares:
  // internal nodes divide their extent by first_child_share_pero_mille
  // along their axis (first child gets the floor share, second the
  // remainder — integer cells always sum exactly to the parent), leaves
  // receive what is left. Called on terminal resize and after every
  // structural change.
  void relayout_rectangles(const PaneRect& root_bounds);

  // Split a leaf into two halves along the axis (equal by default). The
  // leaf becomes an internal node; its bands move to the first child; the
  // handle stays valid (it now addresses the container). Returns the
  // SECOND child's handle — the new region. Splitting an internal pane is
  // an error: the tree grows by dividing leaves only.
  PaneHandle split_pane(const PaneHandle& pane, split_direction direction);

  // The first child's handle — the half that KEEPING a split's original
  // handle does not address (that one addresses the container). Needed to
  // operate on the first half: resize/close/focus routing in the WM.
  PaneHandle first_child_handle(const PaneHandle& pane) const;

  // Drag a leaf's divider by delta cells: positive = the pane GROWS along
  // that edge's axis. Only FACING edges move anything — the first child of
  // a split faces right/bottom, the second left/top (an outer-edge drag
  // has no sibling divider to move: no-op). The share is clamped so both
  // halves keep at least one cell; the root leaf fills the terminal and
  // never resizes. Internal panes have no share of their own in v1 —
  // no-op.
  void resize_pane(const PaneHandle& pane, pane_edge edge, int delta);

  // Close an EMPTY leaf: it is removed and its sibling splices up to cover
  // the whole region (a one-child split never persists); the sibling's
  // handle is returned. Closing an internal node dissolves the split into
  // its first child, which takes over the region — the second half dies
  // with the node, so only close splits whose windows you mean to drop
  // (the WM reabsorbs bands before closing leaves; a leaf with bands
  // throws). Closing the root promotes its first child (internal) or
  // empties the tree (leaf); both return a null handle. A closed node's
  // handle becomes stale — resolution throws.
  PaneHandle close_pane(const PaneHandle& pane);

  // Resolve a handle to its node; throws std::invalid_argument on stale
  // or null handles (the ownership-guard precedent of close_window).
  PaneNode& node_at(const PaneHandle& pane);
  const PaneNode& node_at(const PaneHandle& pane) const;

  // Every leaf in tree order (first child before second — the layout
  // pass's reading order, left-to-right / top-to-bottom).
  void collect_leaves(std::vector<PaneNode*>& out) const;

  // Every carved pane-border gutter in tree order (the same reading
  // order as collect_leaves). Internal nodes too small to spare a cell
  // carry no gutter and contribute nothing. The WM paints a rule glyph
  // along each rect during its own pass — after all window bands, before
  // the menu/status/popup/dialog overlays (settled 2026-12-31: borders
  // are the bottom-most layer together with window contents; menus and
  // dialog boxes may overdraw them, window contents never can).
  void collect_dividers(std::vector<PaneRect>& out) const;

 private:
  // Recursive identity search; nullptr when no node carries it (or the
  // tree is empty).
  PaneNode* find_node(uint64_t identity);
  const PaneNode* find_node(uint64_t identity) const;

  // The parent of a resolved non-root node; nullptr for the root (or an
  // empty tree). The tree stores children, not back-links — structural
  // operations walk from the root.
  PaneNode* find_parent(PaneNode& target);

  std::unique_ptr<PaneNode> root;
};

}  // namespace fkcpp::wm
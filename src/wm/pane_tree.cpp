#include <fkcpp/wm/pane_tree.hpp>

#include <algorithm>  // std::clamp
#include <stdexcept>  // std::invalid_argument

namespace fkcpp::wm {

namespace {

// Minimum extent a split half keeps: one cell. Funky's layout never
// shrinks a window below its title line — the same "one row of identity"
// floor applies to a pane's share.
constexpr int MIN_PANE_EXTENT = 1;

// Clamp a share into per-mille bounds that keep both halves >= MIN_PANE_EXTENT.
int clamp_share(int share_pero_mille, int extent_along_axis) {
  if (extent_along_axis <= 2 * MIN_PANE_EXTENT) {
    return 500;  // too small to matter: equal halves
  }
  const int min_share = static_cast<int>(
      (static_cast<uint64_t>(MIN_PANE_EXTENT) * 1000 + extent_along_axis - 1) /
      extent_along_axis);
  return std::clamp(share_pero_mille, min_share, 1000 - min_share);
}

bool is_horizontal_edge(pane_edge edge) {
  return edge == pane_edge::TOP || edge == pane_edge::BOTTOM;
}

}  // namespace

void PaneTree::relayout_rectangles(const PaneRect& root_bounds) {
  // The root takes the bounds; internal nodes divide their rectangle by
  // the stored share (per-mille of the split axis — first child gets the
  // floor share, second the remainder, so integer cells always sum exactly
  // to the parent); leaves receive what is left.
  struct Pending {
    PaneNode* node;
    PaneRect rect;
  };

  if (root == nullptr) {
    return;  // empty tree (its root leaf was closed): nothing to lay out
  }
  root->rectangle = root_bounds;
  std::vector<Pending> work;
  work.push_back(Pending{root.get(), root_bounds});
  while (!work.empty()) {
    const Pending current = work.back();
    work.pop_back();
    current.node->rectangle = current.rect;
    if (current.node->is_leaf()) {
      continue;
    }
    const PaneRect& rect = current.rect;
    const int first_extent =
        current.node->direction == split_direction::VERTICAL ? rect.width
                                                             : rect.height;
    // The pane border's gutter: one cell along the split axis belonging to
    // NO pane (settled 2026-12-31 — window contents structurally cannot
    // cover a border that lives in no pane's rectangle). Carved only when
    // the extent can spare the cell and both halves still reach
    // MIN_PANE_EXTENT; otherwise the children stay adjacent (a degenerate
    // tiny split keeps working, just without its border). The per-mille
    // share applies to the REMAINING extent — panes divide what is not
    // border.
    const bool carve = first_extent >= 2 * MIN_PANE_EXTENT + 1;
    const int available = carve ? first_extent - 1 : first_extent;
    const int share =
        clamp_share(current.node->first_child_share_pero_mille, available);
    const int first_cells = (available * share) / 1000;

    PaneRect first_rect;
    PaneRect second_rect;
    if (current.node->direction == split_direction::VERTICAL) {
      first_rect = PaneRect{rect.x, rect.y, first_cells, rect.height};
      const int gutter = carve ? 1 : 0;
      second_rect = PaneRect{rect.x + first_cells + gutter, rect.y,
                             rect.width - first_cells - gutter, rect.height};
    } else {
      first_rect = PaneRect{rect.x, rect.y, rect.width, first_cells};
      const int gutter = carve ? 1 : 0;
      second_rect = PaneRect{rect.x, rect.y + first_cells + gutter,
                             rect.width, rect.height - first_cells - gutter};
    }
    current.node->has_divider = carve;
    current.node->divider_rect =
        carve
            ? (current.node->direction == split_direction::VERTICAL
                   ? PaneRect{rect.x + first_cells, rect.y, 1, rect.height}
                   : PaneRect{rect.x, rect.y + first_cells, rect.width, 1})
            : PaneRect{};
    // Push the second child first so the first is processed first (LIFO).
    work.push_back(Pending{current.node->second_child.get(), second_rect});
    work.push_back(Pending{current.node->first_child.get(), first_rect});
  }
}

PaneHandle PaneTree::split_pane(const PaneHandle& pane,
                                split_direction direction) {
  PaneNode& node = node_at(pane);
  if (!node.is_leaf()) {
    throw std::invalid_argument(
        "split_pane: only leaf panes split — the tree grows by dividing "
        "leaves");
  }

  // The leaf becomes the internal node; both halves are fresh children
  // with new identities, so the original handle keeps addressing the same
  // screen region (now the container of both halves). The bands move to
  // the FIRST child: the split halves the pane, not the stack — the WM
  // re-flows bands across both halves on its next layout pass.
  // (unique_ptr(new ...) for the same friendship reason as the tree
  // constructor: make_unique's `new` runs inside <memory>.)
  std::unique_ptr<PaneNode> first(new PaneNode(PaneNode::next_identity()));
  std::unique_ptr<PaneNode> second(new PaneNode(PaneNode::next_identity()));
  first->window_bands = std::move(node.window_bands);

  node.direction = direction;
  node.first_child_share_pero_mille = 500;  // equal halves by default
  node.first_child = std::move(first);
  node.second_child = std::move(second);

  // Re-derive rectangles from the root's current bounds so every node is
  // consistent between layout passes (structural changes re-derive too —
  // cheap, and no rectangle is ever stale).
  relayout_rectangles(root->rectangle);

  return PaneHandle(node.second_child->pane_identity());
}

PaneHandle PaneTree::first_child_handle(const PaneHandle& pane) const {
  const PaneNode& node = node_at(pane);
  if (node.is_leaf()) {
    throw std::invalid_argument(
        "first_child_handle: only internal panes have children");
  }
  return PaneHandle(node.first_child->pane_identity());
}

PaneNode* PaneTree::find_parent(PaneNode& target) {
  // The tree stores children, not back-links — structural operations walk
  // from the root. Trees number in the dozens; the walk is noise.
  if (root == nullptr || root.get() == &target) {
    return nullptr;  // empty tree, or target IS the root
  }
  std::vector<PaneNode*> work;
  work.push_back(root.get());
  while (!work.empty()) {
    PaneNode* current = work.back();
    work.pop_back();
    if (current->first_child.get() == &target ||
        current->second_child.get() == &target) {
      return current;
    }
    if (!current->is_leaf()) {
      work.push_back(current->second_child.get());
      work.push_back(current->first_child.get());
    }
  }
  return nullptr;  // unreachable for a node found in this tree
}

void PaneTree::resize_pane(const PaneHandle& pane, pane_edge edge, int delta) {
  if (delta == 0) {
    return;
  }
  PaneNode& node = node_at(pane);
  if (!node.is_leaf()) {
    return;  // internal panes have no share of their own to move (v1)
  }

  // The split that positions this leaf: its parent. The root leaf fills
  // the terminal — no sibling divider exists, no-op.
  PaneNode* parent = find_parent(node);
  if (parent == nullptr) {
    return;
  }

  // Only FACING edges belong to the sibling divider: the first child of a
  // vertical split faces right (horizontal: bottom), the second faces
  // left (top). The edge must also lie along the parent's split axis — an
  // outer-edge or cross-axis drag has nothing to move against. One
  // visible rule, no-op.
  const bool node_is_first = parent->first_child.get() == &node;
  const bool vertical_parent = parent->direction == split_direction::VERTICAL;
  const bool edge_on_axis =
      vertical_parent ? !is_horizontal_edge(edge) : is_horizontal_edge(edge);
  if (!edge_on_axis) {
    return;
  }
  const bool facing_edge = node_is_first
                               ? (vertical_parent ? edge == pane_edge::RIGHT
                                                  : edge == pane_edge::BOTTOM)
                               : (vertical_parent ? edge == pane_edge::LEFT
                                                  : edge == pane_edge::TOP);
  if (!facing_edge) {
    return;  // outer edge: no divider on that side
  }

  // Cell delta -> per-mille share move, in the direction that GROWS this
  // pane (positive delta = grow): the first child grows when its share
  // rises (+), the second when it falls (-). The share applies to the PANE
  // space — the extent minus the divider gutter when one is carved (the
  // same rule relayout_rectangles uses) — so a cell delta moves whole
  // cells and the border never shifts underneath the drag.
  const int extent =
      vertical_parent ? parent->rectangle.width : parent->rectangle.height;
  const bool carve = extent >= 2 * MIN_PANE_EXTENT + 1;
  const int available = carve ? extent - 1 : extent;
  if (available <= 2 * MIN_PANE_EXTENT) {
    return;  // nothing to redistribute
  }
  const int signed_cells = node_is_first ? delta : -delta;
  const int share_step =
      static_cast<int>(static_cast<int64_t>(signed_cells) * 1000 / available);
  if (share_step == 0) {
    return;  // delta too small to move a per-mille step at this extent
  }
  parent->first_child_share_pero_mille =
      clamp_share(parent->first_child_share_pero_mille + share_step, available);
  relayout_rectangles(root->rectangle);
}

PaneHandle PaneTree::close_pane(const PaneHandle& pane) {
  PaneNode& node = node_at(pane);

  if (node.is_leaf() && !node.window_bands.empty()) {
    throw std::invalid_argument(
        "close_pane: a leaf with windows must be reabsorbed or emptied by "
        "the manager first");
  }

  // Closing the root: an internal root promotes its FIRST child (the
  // promoted subtree keeps both of its own halves; the second half dies
  // with the old root — one-child splits never persist); a leaf root
  // leaves an empty tree (Funky's empty window stack). The promoted child
  // takes over the whole region, so it is returned; the emptied tree has
  // no successor and returns null.
  if (root.get() == &node) {
    if (!node.is_leaf()) {
      // Capture the covered region BEFORE the old root is freed: the
      // promoted child inherits the WHOLE region, not its stale half —
      // same rule as the leaf-close promotion above.
      const PaneRect covered_region = root->rectangle;
      auto old_root = std::move(root);          // scoped: frees with the node
      root = std::move(old_root->first_child);  // promote the first child
      relayout_rectangles(covered_region);
      return PaneHandle(root->pane_identity());
    }
    root.reset();
    return PaneHandle();
  }

  // Non-root node: find its parent and splice it out. The tree then keeps
  // its binary invariant by dissolving the one-child split that remains.
  PaneNode* parent = find_parent(node);
  if (parent == nullptr) {
    throw std::invalid_argument(
        "close_pane: resolved node has no parent — tree state corrupted");
  }

  if (node.is_leaf()) {
    // The leaf dies (empty of bands by the guard above); its sibling
    // survives and must end up covering the whole region.
    const bool node_is_first = parent->first_child.get() == &node;
    PaneNode* survivor =
        node_is_first ? parent->second_child.get() : parent->first_child.get();

    // Splice the survivor UP into the parent's position: the parent
    // itself dissolves (its one remaining child takes its slot). Walk to
    // the grandparent to perform the replacement.
    std::unique_ptr<PaneNode> survivor_out =
        node_is_first ? std::move(parent->second_child)
                      : std::move(parent->first_child);
    if (node_is_first) {
      parent->first_child.reset();  // the closed leaf dies here
    } else {
      parent->second_child.reset();
    }

    PaneNode* grandparent = find_parent(*parent);
    if (grandparent == nullptr) {
      // The parent WAS the root: capture the region it covered BEFORE the
      // promotion frees it — the survivor must inherit the WHOLE region,
      // not its stale half-rectangle (the relayout below re-derives every
      // rectangle from these bounds).
      const PaneRect covered_region = parent->rectangle;
      root = std::move(survivor_out);
      relayout_rectangles(covered_region);
      return PaneHandle(survivor->pane_identity());
    }
    if (grandparent->first_child.get() == parent) {
      grandparent->first_child = std::move(survivor_out);
    } else {
      grandparent->second_child = std::move(survivor_out);
    }
    relayout_rectangles(root->rectangle);
    return PaneHandle(survivor->pane_identity());
  }

  // Internal node: dissolve into its FIRST child — the promoted subtree
  // takes over the closed node's slot and region; the second half dies
  // with the node (the WM means to drop those windows by closing here).
  // The slot move-assignment frees the closed node itself: unique_ptr
  // assignment destroys the pointee it replaces.
  const bool node_is_first = parent->first_child.get() == &node;
  auto promoted = std::move(node.first_child);
  if (node_is_first) {
    parent->first_child = std::move(promoted);
  } else {
    parent->second_child = std::move(promoted);
  }

  relayout_rectangles(root->rectangle);

  PaneNode* promoted_node =
      node_is_first ? parent->first_child.get() : parent->second_child.get();
  return PaneHandle(promoted_node->pane_identity());
}

PaneNode& PaneTree::node_at(const PaneHandle& pane) {
  PaneNode* found = find_node(pane.identity);
  if (found == nullptr) {
    throw std::invalid_argument(
        "pane handle does not resolve — the pane was closed or never "
        "existed");
  }
  return *found;
}

const PaneNode& PaneTree::node_at(const PaneHandle& pane) const {
  const PaneNode* found = find_node(pane.identity);
  if (found == nullptr) {
    throw std::invalid_argument(
        "pane handle does not resolve — the pane was closed or never "
        "existed");
  }
  return *found;
}

void PaneTree::collect_leaves(std::vector<PaneNode*>& out) const {
  // Depth-first, first child before second: the layout pass's reading
  // order (left-to-right, top-to-bottom).
  std::vector<const PaneNode*> work;
  if (root != nullptr) {
    work.push_back(root.get());
  }
  while (!work.empty()) {
    const PaneNode* current = work.back();
    work.pop_back();
    if (current->is_leaf()) {
      out.push_back(const_cast<PaneNode*>(current));
      continue;
    }
    // Push the second child first so the first is visited first (LIFO).
    work.push_back(current->second_child.get());
    work.push_back(current->first_child.get());
  }
}

void PaneTree::collect_dividers(std::vector<PaneRect>& out) const {
  // The same depth-first reading order as collect_leaves; each internal
  // node contributes its carved gutter rect (relayout re-derives it every
  // pass, and a node too small to spare the cell carries none).
  std::vector<const PaneNode*> work;
  if (root != nullptr) {
    work.push_back(root.get());
  }
  while (!work.empty()) {
    const PaneNode* current = work.back();
    work.pop_back();
    if (current->is_leaf()) {
      continue;
    }
    if (current->has_divider) {
      out.push_back(current->divider_rect);
    }
    // Push the second child first so the first is visited first (LIFO).
    work.push_back(current->second_child.get());
    work.push_back(current->first_child.get());
  }
}

PaneNode* PaneTree::find_node(uint64_t identity) {
  return const_cast<PaneNode*>(
      static_cast<const PaneTree*>(this)->find_node(identity));
}

const PaneNode* PaneTree::find_node(uint64_t identity) const {
  if (root == nullptr) {
    return nullptr;
  }
  std::vector<const PaneNode*> work;
  work.push_back(root.get());
  while (!work.empty()) {
    const PaneNode* current = work.back();
    work.pop_back();
    if (current->pane_identity() == identity) {
      return current;
    }
    if (!current->is_leaf()) {
      work.push_back(current->second_child.get());
      work.push_back(current->first_child.get());
    }
  }
  return nullptr;
}

}  // namespace fkcpp::wm
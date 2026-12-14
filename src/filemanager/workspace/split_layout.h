#pragma once

#include "filemanager/workspace/tab_id.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace filemanager {

  inline constexpr std::size_t kMaxPanesPerTab = 4;
  inline constexpr float kMinSplitFraction = 0.2F;
  inline constexpr float kMaxSplitFraction = 0.8F;
  inline constexpr float kDefaultSplitFraction = 0.5F;

  enum class SplitOrientation : std::uint8_t {
    Horizontal,
    Vertical,
  };

  enum class SplitDirection : std::uint8_t {
    Left,
    Right,
    Up,
    Down,
  };

  [[nodiscard]] constexpr SplitOrientation splitOrientationFor(SplitDirection dir) noexcept {
    return (dir == SplitDirection::Left || dir == SplitDirection::Right)
        ? SplitOrientation::Horizontal
        : SplitOrientation::Vertical;
  }

  [[nodiscard]] constexpr bool splitPlacesNewFirst(SplitDirection dir) noexcept {
    return dir == SplitDirection::Left || dir == SplitDirection::Up;
  }

  struct SplitNode {
    [[nodiscard]] bool isLeaf() const noexcept { return paneId != kInvalidTabId; }

    TabId paneId = kInvalidTabId;
    SplitOrientation orientation = SplitOrientation::Horizontal;
    float fraction = kDefaultSplitFraction;
    std::unique_ptr<SplitNode> first;
    std::unique_ptr<SplitNode> second;
  };

  struct LogicalTab {
    TabId id = kInvalidTabId;
    TabId activePaneId = kInvalidTabId;
    std::unique_ptr<SplitNode> root;
  };

  [[nodiscard]] inline std::unique_ptr<SplitNode> makeSplitLeaf(TabId paneId) {
    auto node = std::make_unique<SplitNode>();
    node->paneId = paneId;
    return node;
  }

  [[nodiscard]] inline std::size_t splitPaneCount(const SplitNode* node) noexcept {
    if (node == nullptr)
      return 0;
    if (node->isLeaf())
      return 1;
    return splitPaneCount(node->first.get()) + splitPaneCount(node->second.get());
  }

  inline void collectSplitPanes(const SplitNode* node, std::vector<TabId>& out) {
    if (node == nullptr)
      return;
    if (node->isLeaf()) {
      out.push_back(node->paneId);
      return;
    }
    collectSplitPanes(node->first.get(), out);
    collectSplitPanes(node->second.get(), out);
  }

  [[nodiscard]] inline bool splitContainsPane(const SplitNode* node, TabId paneId) noexcept {
    if (node == nullptr || paneId == kInvalidTabId)
      return false;
    if (node->isLeaf())
      return node->paneId == paneId;
    return splitContainsPane(node->first.get(), paneId)
        || splitContainsPane(node->second.get(), paneId);
  }

  [[nodiscard]] inline TabId firstSplitPane(const SplitNode* node) noexcept {
    if (node == nullptr)
      return kInvalidTabId;
    if (node->isLeaf())
      return node->paneId;
    return firstSplitPane(node->first.get());
  }

  [[nodiscard]] inline TabId lastSplitPane(const SplitNode* node) noexcept {
    if (node == nullptr)
      return kInvalidTabId;
    if (node->isLeaf())
      return node->paneId;
    return lastSplitPane(node->second.get());
  }

  inline bool splitLeafWithSubtreeImpl(
      std::unique_ptr<SplitNode>& node,
      TabId targetPaneId,
      std::unique_ptr<SplitNode>& newSubtree,
      SplitDirection direction
  ) {
    if (!node || !newSubtree || targetPaneId == kInvalidTabId)
      return false;
    if (node->isLeaf()) {
      if (node->paneId != targetPaneId)
        return false;
      auto existingChild = makeSplitLeaf(targetPaneId);
      auto parent = std::make_unique<SplitNode>();
      parent->orientation = splitOrientationFor(direction);
      parent->fraction = kDefaultSplitFraction;
      if (splitPlacesNewFirst(direction)) {
        parent->first = std::move(newSubtree);
        parent->second = std::move(existingChild);
      } else {
        parent->first = std::move(existingChild);
        parent->second = std::move(newSubtree);
      }
      node = std::move(parent);
      return true;
    }
    return splitLeafWithSubtreeImpl(node->first, targetPaneId, newSubtree, direction)
        || splitLeafWithSubtreeImpl(node->second, targetPaneId, newSubtree, direction);
  }

  inline bool splitLeafWithSubtree(
      std::unique_ptr<SplitNode>& node,
      TabId targetPaneId,
      std::unique_ptr<SplitNode> newSubtree,
      SplitDirection direction
  ) {
    return splitLeafWithSubtreeImpl(node, targetPaneId, newSubtree, direction);
  }

  inline bool splitLeafNode(
      std::unique_ptr<SplitNode>& node,
      TabId targetPaneId,
      TabId newPaneId,
      SplitDirection direction
  ) {
    if (newPaneId == kInvalidTabId)
      return false;
    return splitLeafWithSubtree(node, targetPaneId, makeSplitLeaf(newPaneId), direction);
  }

  inline bool splitLeafNode(
      std::unique_ptr<SplitNode>& node,
      TabId targetPaneId,
      TabId newPaneId,
      SplitOrientation orientation
  ) {
    return splitLeafNode(
        node,
        targetPaneId,
        newPaneId,
        orientation == SplitOrientation::Horizontal ? SplitDirection::Right : SplitDirection::Down
    );
  }

  inline bool
  removeSplitLeaf(std::unique_ptr<SplitNode>& node, TabId targetPaneId, TabId& outFallbackPaneId) {
    if (!node || node->isLeaf())
      return false;
    if (node->first && node->first->isLeaf() && node->first->paneId == targetPaneId) {
      outFallbackPaneId = firstSplitPane(node->second.get());
      node = std::move(node->second);
      return true;
    }
    if (node->second && node->second->isLeaf() && node->second->paneId == targetPaneId) {
      outFallbackPaneId = lastSplitPane(node->first.get());
      node = std::move(node->first);
      return true;
    }
    return removeSplitLeaf(node->first, targetPaneId, outFallbackPaneId)
        || removeSplitLeaf(node->second, targetPaneId, outFallbackPaneId);
  }

  [[nodiscard]] inline std::unique_ptr<SplitNode>
  cloneSplitTree(const SplitNode* node, const std::function<TabId(TabId)>& mapLeaf) {
    if (node == nullptr)
      return nullptr;
    if (node->isLeaf())
      return makeSplitLeaf(mapLeaf(node->paneId));
    auto copy = std::make_unique<SplitNode>();
    copy->orientation = node->orientation;
    copy->fraction = node->fraction;
    copy->first = cloneSplitTree(node->first.get(), mapLeaf);
    copy->second = cloneSplitTree(node->second.get(), mapLeaf);
    return copy;
  }

  [[nodiscard]] inline float clampSplitFraction(float fraction) noexcept {
    if (!std::isfinite(fraction))
      return kDefaultSplitFraction;
    return std::clamp(fraction, kMinSplitFraction, kMaxSplitFraction);
  }

  [[nodiscard]] inline bool
  splitTreeContainsNode(const SplitNode* root, const SplitNode* target) noexcept {
    if (root == nullptr || target == nullptr)
      return false;
    if (root == target)
      return true;
    return splitTreeContainsNode(root->first.get(), target)
        || splitTreeContainsNode(root->second.get(), target);
  }

} // namespace filemanager

#include "filemanager/workspace/tab_manager.h"

#include <algorithm>
#include <cassert>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace filemanager {

  TabManager::TabManager(const std::filesystem::path& initialPath, TabViewState initialViewState, Callbacks callbacks)
      : m_callbacks(std::move(callbacks)) {
    const TabId initialId = m_nextTabId++;
    auto tab =
        createPane(initialId, initialPath.empty() ? std::filesystem::current_path() : initialPath, initialViewState);
    tab->active = true;
    tab->session.setActive(true);
    m_activeTabId = initialId;
    m_tabs.push_back(std::move(tab));
    m_logicalTabs.push_back(
        LogicalTab{
            .id = initialId,
            .activePaneId = initialId,
            .root = makeSplitLeaf(initialId),
        }
    );
  }

  TabManager::~TabManager() { shutdownAll(); }

  std::unique_ptr<BrowserTab> TabManager::createPane(
      TabId id, const std::filesystem::path& path, const TabViewState& viewState,
      std::vector<BrowserLocation> backHistory, std::vector<BrowserLocation> forwardHistory
  ) {
    auto tab = std::make_unique<BrowserTab>(
        id, path.empty() ? std::filesystem::current_path() : path, viewState, makeSessionCallbacks(id),
        [this](TabId changedId) {
          if (changedId == m_activeTabId && m_callbacks.onActiveStatusInfoChanged) {
            if (auto* active = findTab(changedId))
              m_callbacks.onActiveStatusInfoChanged(*active);
          }
        }
    );
    tab->active = false;
    tab->session.setActive(false);
    configureTabAdminSession(*tab);
    if (!backHistory.empty() || !forwardHistory.empty())
      tab->session.setHistory(std::move(backHistory), std::move(forwardHistory));
    return tab;
  }

  void TabManager::updateVisibleSessionsActiveState() {
    const auto* activeLogical = activeLogicalTab();
    for (const auto& tab : m_tabs) {
      const bool isFocused = tab->id == m_activeTabId;
      const bool isVisible = activeLogical != nullptr && splitContainsPane(activeLogical->root.get(), tab->id);
      tab->active = isFocused;
      tab->session.setActive(isVisible);
    }
  }

  void TabManager::erasePanesForLogicalTab(const LogicalTab& logicalTab) {
    std::vector<TabId> paneIds;
    collectSplitPanes(logicalTab.root.get(), paneIds);
    for (const TabId paneId : paneIds) {
      const auto it = std::ranges::find_if(m_tabs, [paneId](const auto& t) { return t->id == paneId; });
      if (it != m_tabs.end()) {
        auto doomed = std::move(*it);
        m_tabs.erase(it);
        doomed->shutdown();
      }
    }
  }

  TabId TabManager::openTab(
      BrowserLocation location, const TabViewState& viewState, bool activate, std::optional<std::size_t> insertIndex,
      bool startNavigation, std::vector<BrowserLocation> backHistory, std::vector<BrowserLocation> forwardHistory
  ) {
    const TabId id = m_nextTabId++;
    auto& targetPath = location.path;
    if (isTrashTabPath(targetPath))
      targetPath = "trash:/";
    else if (isRecentTabPath(targetPath))
      targetPath = "recent:/";
    else if (isNetworkTabPath(targetPath))
      targetPath = "network:/";
    else if (!targetPath.empty())
      targetPath = normalizeTabPath(targetPath);

    auto tab = createPane(id, targetPath, viewState, std::move(backHistory), std::move(forwardHistory));
    BrowserTab* tabPtr = tab.get();

    const std::size_t targetIndex = insertIndex ? std::min(*insertIndex, m_logicalTabs.size()) : m_logicalTabs.size();
    auto paneInsertIt = m_tabs.end();
    if (targetIndex < m_logicalTabs.size()) {
      const TabId anchorPaneId = firstSplitPane(m_logicalTabs[targetIndex].root.get());
      const auto foundAnchor =
          std::ranges::find_if(m_tabs, [anchorPaneId](const auto& t) { return t->id == anchorPaneId; });
      if (foundAnchor != m_tabs.end())
        paneInsertIt = foundAnchor;
    }
    m_tabs.insert(paneInsertIt, std::move(tab));
    m_logicalTabs.insert(
        m_logicalTabs.begin() + static_cast<std::ptrdiff_t>(targetIndex),
        LogicalTab{
            .id = id,
            .activePaneId = id,
            .root = makeSplitLeaf(id),
        }
    );

    if (activate) {
      BrowserTab* outgoing = findTab(m_activeTabId);
      const TabViewState previousViewState = outgoing != nullptr ? outgoing->viewState : viewState;
      if (outgoing != nullptr && outgoing != tabPtr && m_callbacks.onBeforeTabSwitch)
        m_callbacks.onBeforeTabSwitch(*outgoing, *tabPtr);
      m_activeTabId = id;
      updateVisibleSessionsActiveState();
      if (m_callbacks.onActiveTabChanged)
        m_callbacks.onActiveTabChanged(*tabPtr, previousViewState);
      if (startNavigation)
        tabPtr->session.navigateLocation(location, false);
    } else {
      updateVisibleSessionsActiveState();
      if (startNavigation)
        tabPtr->session.navigateLocation(location, false);
    }

    if (m_callbacks.onTabsChanged)
      m_callbacks.onTabsChanged();
    return id;
  }

  TabId TabManager::duplicateTab(TabId sourceTabId) {
    const LogicalTab* sourceLogical = findLogicalTab(sourceTabId);
    const std::optional<std::size_t> sourceIndex = indexOf(sourceTabId);
    if (sourceLogical == nullptr || !sourceIndex)
      return kInvalidTabId;

    std::vector<TabId> sourcePanes;
    collectSplitPanes(sourceLogical->root.get(), sourcePanes);
    if (sourcePanes.empty())
      return kInvalidTabId;

    if (sourcePanes.size() == 1) {
      const BrowserTab* source = findTab(sourcePanes.front());
      if (source == nullptr)
        return kInvalidTabId;
      return openTab(
          source->session.location(), source->viewState, true, *sourceIndex + 1, true, source->session.backHistory(),
          source->session.forwardHistory()
      );
    }

    std::unordered_map<TabId, TabId> idMap;
    std::vector<std::pair<BrowserTab*, BrowserLocation>> created;
    created.reserve(sourcePanes.size());
    for (const TabId oldPaneId : sourcePanes) {
      const BrowserTab* source = findTab(oldPaneId);
      if (source == nullptr)
        continue;
      const TabId newPaneId = m_nextTabId++;
      idMap.emplace(oldPaneId, newPaneId);
      auto pane = createPane(
          newPaneId, source->session.location().path, source->viewState, source->session.backHistory(),
          source->session.forwardHistory()
      );
      created.emplace_back(pane.get(), source->session.location());
      m_tabs.push_back(std::move(pane));
    }
    if (idMap.empty())
      return kInvalidTabId;

    auto clonedRoot = cloneSplitTree(sourceLogical->root.get(), [&idMap](TabId oldId) {
      const auto it = idMap.find(oldId);
      return it != idMap.end() ? it->second : kInvalidTabId;
    });
    const TabId newLogicalId = firstSplitPane(clonedRoot.get());
    const auto activeIt = idMap.find(sourceLogical->activePaneId);
    const TabId newActivePaneId = activeIt != idMap.end() ? activeIt->second : newLogicalId;

    BrowserTab* outgoing = findTab(m_activeTabId);
    BrowserTab* incoming = findTab(newActivePaneId);
    const TabViewState previousViewState = outgoing != nullptr ? outgoing->viewState : TabViewState{};
    if (outgoing != nullptr && incoming != nullptr && m_callbacks.onBeforeTabSwitch)
      m_callbacks.onBeforeTabSwitch(*outgoing, *incoming);

    const std::size_t insertPos = std::min(*sourceIndex + 1, m_logicalTabs.size());
    m_logicalTabs.insert(
        m_logicalTabs.begin() + static_cast<std::ptrdiff_t>(insertPos),
        LogicalTab{
            .id = newLogicalId,
            .activePaneId = newActivePaneId,
            .root = std::move(clonedRoot),
        }
    );

    m_activeTabId = newActivePaneId;
    updateVisibleSessionsActiveState();
    if (incoming != nullptr && m_callbacks.onActiveTabChanged)
      m_callbacks.onActiveTabChanged(*incoming, previousViewState);
    for (auto& [panePtr, loc] : created)
      panePtr->session.navigateLocation(loc, false);

    if (m_callbacks.onTabsChanged)
      m_callbacks.onTabsChanged();
    return newLogicalId;
  }

  bool TabManager::activateTab(TabId tabId) {
    LogicalTab* targetLogical = findLogicalTab(tabId);
    if (targetLogical == nullptr)
      return false;

    const TabId targetPaneId = (tabId != targetLogical->id && splitContainsPane(targetLogical->root.get(), tabId))
        ? tabId
        : targetLogical->activePaneId;
    targetLogical->activePaneId = targetPaneId;

    if (targetPaneId == m_activeTabId)
      return findTab(targetPaneId) != nullptr;

    BrowserTab* incoming = findTab(targetPaneId);
    BrowserTab* outgoing = findTab(m_activeTabId);
    if (incoming == nullptr || outgoing == nullptr)
      return false;

    const TabViewState previousViewState = outgoing->viewState;
    if (m_callbacks.onBeforeTabSwitch)
      m_callbacks.onBeforeTabSwitch(*outgoing, *incoming);

    m_activeTabId = incoming->id;
    updateVisibleSessionsActiveState();

    if (m_callbacks.onActiveTabChanged)
      m_callbacks.onActiveTabChanged(*incoming, previousViewState);
    if (m_callbacks.onTabsChanged)
      m_callbacks.onTabsChanged();
    return true;
  }

  bool TabManager::activateRelative(int delta) {
    if (m_logicalTabs.size() <= 1 || delta == 0)
      return false;
    const auto current = indexOf(m_activeTabId);
    if (!current)
      return false;
    const auto count = static_cast<std::ptrdiff_t>(m_logicalTabs.size());
    const auto next = (static_cast<std::ptrdiff_t>(*current) + (delta % count) + count) % count;
    return activateTab(m_logicalTabs[static_cast<std::size_t>(next)].id);
  }

  bool TabManager::closeTab(TabId tabId) {
    const auto idxOpt = indexOf(tabId);
    if (!idxOpt)
      return false;
    const std::size_t idx = *idxOpt;
    if (m_logicalTabs.size() <= 1) {
      if (m_callbacks.onRequestCloseLastTab)
        m_callbacks.onRequestCloseLastTab();
      return false;
    }

    LogicalTab closingLogical = std::move(m_logicalTabs[idx]);
    recordClosedTabSnapshot(closingLogical, idx);

    const bool closingActive = splitContainsPane(closingLogical.root.get(), m_activeTabId);
    if (closingActive) {
      m_logicalTabs.erase(m_logicalTabs.begin() + static_cast<std::ptrdiff_t>(idx));
      const std::size_t replacementIdx = std::min(idx, m_logicalTabs.size() - 1);
      LogicalTab& replacementLogical = m_logicalTabs[replacementIdx];
      BrowserTab* closingPane = findTab(m_activeTabId);
      BrowserTab* replacement = findTab(replacementLogical.activePaneId);
      const TabViewState previousViewState = closingPane != nullptr ? closingPane->viewState : TabViewState{};
      if (closingPane != nullptr && replacement != nullptr && m_callbacks.onBeforeTabSwitch)
        m_callbacks.onBeforeTabSwitch(*closingPane, *replacement);

      m_activeTabId = replacementLogical.activePaneId;
      erasePanesForLogicalTab(closingLogical);
      updateVisibleSessionsActiveState();

      if (replacement != nullptr && m_callbacks.onActiveTabChanged)
        m_callbacks.onActiveTabChanged(*replacement, previousViewState);
    } else {
      m_logicalTabs.erase(m_logicalTabs.begin() + static_cast<std::ptrdiff_t>(idx));
      erasePanesForLogicalTab(closingLogical);
      updateVisibleSessionsActiveState();
    }

    if (m_callbacks.onTabsChanged)
      m_callbacks.onTabsChanged();
    return true;
  }

  bool TabManager::closeOtherTabs(TabId keepTabId) {
    const LogicalTab* keepLogical = findLogicalTab(keepTabId);
    if (keepLogical == nullptr || m_logicalTabs.size() <= 1)
      return false;
    const TabId keepId = keepLogical->id;
    if (activeLogicalTabId() != keepId)
      activateTab(keepId);

    for (std::size_t i = 0; i < m_logicalTabs.size(); ++i) {
      if (m_logicalTabs[i].id != keepId)
        recordClosedTabSnapshot(m_logicalTabs[i], i);
    }

    std::vector<LogicalTab> doomed;
    for (auto it = m_logicalTabs.begin(); it != m_logicalTabs.end();) {
      if (it->id != keepId) {
        doomed.push_back(std::move(*it));
        it = m_logicalTabs.erase(it);
      } else {
        ++it;
      }
    }
    for (const auto& logical : doomed)
      erasePanesForLogicalTab(logical);
    updateVisibleSessionsActiveState();

    if (m_callbacks.onTabsChanged)
      m_callbacks.onTabsChanged();
    return true;
  }

  bool TabManager::closeTabsToRight(TabId pivotTabId) {
    auto pivotIdx = indexOf(pivotTabId);
    if (!pivotIdx || *pivotIdx + 1 >= m_logicalTabs.size())
      return false;

    const TabId pivotId = m_logicalTabs[*pivotIdx].id;
    if (const auto activeIdx = indexOf(m_activeTabId); activeIdx && *activeIdx > *pivotIdx)
      activateTab(pivotId);

    pivotIdx = indexOf(pivotTabId);
    if (!pivotIdx || *pivotIdx + 1 >= m_logicalTabs.size())
      return false;

    for (std::size_t i = *pivotIdx + 1; i < m_logicalTabs.size(); ++i)
      recordClosedTabSnapshot(m_logicalTabs[i], i);

    std::vector<LogicalTab> doomed;
    for (std::size_t i = *pivotIdx + 1; i < m_logicalTabs.size(); ++i)
      doomed.push_back(std::move(m_logicalTabs[i]));
    m_logicalTabs.erase(m_logicalTabs.begin() + static_cast<std::ptrdiff_t>(*pivotIdx + 1), m_logicalTabs.end());
    for (const auto& logical : doomed)
      erasePanesForLogicalTab(logical);
    updateVisibleSessionsActiveState();

    if (m_callbacks.onTabsChanged)
      m_callbacks.onTabsChanged();
    return true;
  }

  TabId TabManager::reopenClosedTab() {
    if (m_closedTabs.empty())
      return kInvalidTabId;
    ClosedTabSnapshot snapshot = std::move(m_closedTabs.back());
    m_closedTabs.pop_back();
    if (snapshot.panes.empty())
      return kInvalidTabId;

    if (snapshot.panes.size() == 1) {
      auto& only = snapshot.panes.front();
      return openTab(
          std::move(only.path), only.viewState, true, snapshot.index, true, std::move(only.backHistory),
          std::move(only.forwardHistory)
      );
    }

    std::unordered_map<TabId, TabId> idMap;
    std::vector<std::pair<BrowserTab*, BrowserLocation>> created;
    created.reserve(snapshot.panes.size());
    for (auto& paneSnap : snapshot.panes) {
      const TabId newPaneId = m_nextTabId++;
      idMap.emplace(paneSnap.originalPaneId, newPaneId);
      auto pane = createPane(
          newPaneId, paneSnap.path.path, paneSnap.viewState, std::move(paneSnap.backHistory),
          std::move(paneSnap.forwardHistory)
      );
      created.emplace_back(pane.get(), std::move(paneSnap.path));
      m_tabs.push_back(std::move(pane));
    }

    auto restoredRoot = cloneSplitTree(snapshot.layout.get(), [&idMap](TabId oldId) {
      const auto it = idMap.find(oldId);
      return it != idMap.end() ? it->second : kInvalidTabId;
    });
    const TabId newLogicalId = firstSplitPane(restoredRoot.get());
    const auto activeIt = idMap.find(snapshot.activeOriginalPaneId);
    const TabId newActivePaneId = activeIt != idMap.end() ? activeIt->second : newLogicalId;

    BrowserTab* outgoing = findTab(m_activeTabId);
    BrowserTab* incoming = findTab(newActivePaneId);
    const TabViewState previousViewState = outgoing != nullptr ? outgoing->viewState : TabViewState{};
    if (outgoing != nullptr && incoming != nullptr && m_callbacks.onBeforeTabSwitch)
      m_callbacks.onBeforeTabSwitch(*outgoing, *incoming);

    const std::size_t insertPos = std::min(snapshot.index, m_logicalTabs.size());
    m_logicalTabs.insert(
        m_logicalTabs.begin() + static_cast<std::ptrdiff_t>(insertPos),
        LogicalTab{
            .id = newLogicalId,
            .activePaneId = newActivePaneId,
            .root = std::move(restoredRoot),
        }
    );

    m_activeTabId = newActivePaneId;
    updateVisibleSessionsActiveState();
    if (incoming != nullptr && m_callbacks.onActiveTabChanged)
      m_callbacks.onActiveTabChanged(*incoming, previousViewState);
    for (auto& [panePtr, loc] : created)
      panePtr->session.navigateLocation(loc, false);

    if (m_callbacks.onTabsChanged)
      m_callbacks.onTabsChanged();
    return newLogicalId;
  }

  bool TabManager::reorderTab(TabId tabId, std::size_t targetIndex) {
    if (m_logicalTabs.size() <= 1)
      return false;
    const auto oldIdxOpt = indexOf(tabId);
    if (!oldIdxOpt)
      return false;
    const std::size_t oldIdx = *oldIdxOpt;
    const std::size_t clampedTarget = std::min(targetIndex, m_logicalTabs.size() - 1);
    if (clampedTarget == oldIdx)
      return false;

    if (oldIdx < clampedTarget) {
      std::rotate(
          m_logicalTabs.begin() + static_cast<std::ptrdiff_t>(oldIdx),
          m_logicalTabs.begin() + static_cast<std::ptrdiff_t>(oldIdx + 1),
          m_logicalTabs.begin() + static_cast<std::ptrdiff_t>(clampedTarget + 1)
      );
    } else {
      std::rotate(
          m_logicalTabs.begin() + static_cast<std::ptrdiff_t>(clampedTarget),
          m_logicalTabs.begin() + static_cast<std::ptrdiff_t>(oldIdx),
          m_logicalTabs.begin() + static_cast<std::ptrdiff_t>(oldIdx + 1)
      );
    }

    std::vector<TabId> orderedPaneIds;
    orderedPaneIds.reserve(m_tabs.size());
    for (const auto& logical : m_logicalTabs)
      collectSplitPanes(logical.root.get(), orderedPaneIds);
    std::vector<std::unique_ptr<BrowserTab>> reordered;
    reordered.reserve(m_tabs.size());
    for (const TabId paneId : orderedPaneIds) {
      if (const auto it = std::ranges::find(m_tabs, paneId, [](const auto& p) { return p ? p->id : kInvalidTabId; });
          it != m_tabs.end()) {
        reordered.push_back(std::move(*it));
      }
    }
    for (auto& remaining : m_tabs) {
      if (remaining != nullptr)
        reordered.push_back(std::move(remaining));
    }
    m_tabs = std::move(reordered);

    if (m_callbacks.onTabsChanged)
      m_callbacks.onTabsChanged();
    return true;
  }

  TabId TabManager::splitPane(
      TabId targetPaneId, SplitDirection direction, std::optional<BrowserLocation> location,
      std::optional<TabViewState> initialViewState, bool startNavigation
  ) {
    LogicalTab* logical = findLogicalTab(targetPaneId);
    BrowserTab* source = findTab(targetPaneId);
    if (logical == nullptr || source == nullptr || splitPaneCount(logical->root.get()) >= kMaxPanesPerTab)
      return kInvalidTabId;

    const TabId newPaneId = m_nextTabId++;
    BrowserLocation targetLocation = location ? std::move(*location) : source->session.location();
    auto& targetPath = targetLocation.path;
    if (isTrashTabPath(targetPath))
      targetPath = "trash:/";
    else if (isRecentTabPath(targetPath))
      targetPath = "recent:/";
    else if (isNetworkTabPath(targetPath))
      targetPath = "network:/";
    else if (!targetPath.empty())
      targetPath = normalizeTabPath(targetPath);

    auto pane = createPane(newPaneId, targetPath, initialViewState.value_or(source->viewState));
    BrowserTab* panePtr = pane.get();

    if (!splitLeafNode(logical->root, targetPaneId, newPaneId, direction))
      return kInvalidTabId;

    m_tabs.push_back(std::move(pane));

    const bool inActiveLogical = (logical->id == activeLogicalTabId());
    if (inActiveLogical) {
      BrowserTab* outgoing = findTab(m_activeTabId);
      const TabViewState previousViewState = outgoing != nullptr ? outgoing->viewState : source->viewState;
      if (outgoing != nullptr && outgoing != panePtr && m_callbacks.onBeforeTabSwitch)
        m_callbacks.onBeforeTabSwitch(*outgoing, *panePtr);
      logical->activePaneId = newPaneId;
      m_activeTabId = newPaneId;
      updateVisibleSessionsActiveState();
      if (m_callbacks.onActiveTabChanged)
        m_callbacks.onActiveTabChanged(*panePtr, previousViewState);
    } else {
      logical->activePaneId = newPaneId;
      updateVisibleSessionsActiveState();
    }

    if (startNavigation)
      panePtr->session.navigateLocation(targetLocation, false);

    if (m_callbacks.onTabsChanged)
      m_callbacks.onTabsChanged();
    return newPaneId;
  }

  TabId TabManager::splitPane(TabId targetPaneId, SplitOrientation orientation, bool startNavigation) {
    return splitPane(
        targetPaneId, orientation == SplitOrientation::Horizontal ? SplitDirection::Right : SplitDirection::Down,
        std::nullopt, std::nullopt, startNavigation
    );
  }

  bool TabManager::canMoveTabToSplit(TabId sourceTabOrPaneId, TabId targetPaneId) const noexcept {
    const LogicalTab* sourceLogical = findLogicalTab(sourceTabOrPaneId);
    const LogicalTab* targetLogical = findLogicalTab(targetPaneId);
    if (sourceLogical == nullptr || targetLogical == nullptr || sourceLogical == targetLogical)
      return false;
    if (!splitContainsPane(targetLogical->root.get(), targetPaneId))
      return false;
    return splitPaneCount(targetLogical->root.get()) + splitPaneCount(sourceLogical->root.get()) <= kMaxPanesPerTab;
  }

  bool TabManager::moveTabToSplit(TabId sourceTabOrPaneId, TabId targetPaneId, SplitDirection direction) {
    if (!canMoveTabToSplit(sourceTabOrPaneId, targetPaneId))
      return false;
    LogicalTab* sourceLogical = findLogicalTab(sourceTabOrPaneId);
    LogicalTab* targetLogical = findLogicalTab(targetPaneId);
    const TabId targetLogicalId = targetLogical->id;
    const TabId movedFocusPaneId = sourceLogical->activePaneId;
    auto movedRoot = std::move(sourceLogical->root);

    const auto sourceIdx = indexOf(sourceLogical->id);
    if (!sourceIdx)
      return false;
    m_logicalTabs.erase(m_logicalTabs.begin() + static_cast<std::ptrdiff_t>(*sourceIdx));

    targetLogical = findLogicalTab(targetLogicalId);
    if (targetLogical == nullptr)
      return false;
    if (!splitLeafWithSubtree(targetLogical->root, targetPaneId, std::move(movedRoot), direction))
      return false;

    const bool inActiveLogical = (targetLogical->id == activeLogicalTabId());
    if (inActiveLogical) {
      BrowserTab* outgoing = findTab(m_activeTabId);
      BrowserTab* incoming = findTab(movedFocusPaneId);
      const TabViewState previousViewState = outgoing != nullptr ? outgoing->viewState : TabViewState{};
      if (outgoing != nullptr && incoming != nullptr && outgoing != incoming && m_callbacks.onBeforeTabSwitch)
        m_callbacks.onBeforeTabSwitch(*outgoing, *incoming);
      targetLogical->activePaneId = movedFocusPaneId;
      m_activeTabId = movedFocusPaneId;
      updateVisibleSessionsActiveState();
      if (incoming != nullptr && m_callbacks.onActiveTabChanged)
        m_callbacks.onActiveTabChanged(*incoming, previousViewState);
    } else {
      targetLogical->activePaneId = movedFocusPaneId;
      updateVisibleSessionsActiveState();
    }

    if (m_callbacks.onTabsChanged)
      m_callbacks.onTabsChanged();
    return true;
  }

  bool TabManager::focusPane(TabId paneId) {
    LogicalTab* logical = findLogicalTab(paneId);
    if (logical == nullptr || !splitContainsPane(logical->root.get(), paneId))
      return false;
    if (logical->id != activeLogicalTabId())
      return activateTab(paneId);
    if (paneId == m_activeTabId)
      return true;

    BrowserTab* incoming = findTab(paneId);
    BrowserTab* outgoing = findTab(m_activeTabId);
    if (incoming == nullptr || outgoing == nullptr)
      return false;

    const TabViewState previousViewState = outgoing->viewState;
    if (m_callbacks.onBeforeTabSwitch)
      m_callbacks.onBeforeTabSwitch(*outgoing, *incoming);

    logical->activePaneId = paneId;
    m_activeTabId = paneId;
    updateVisibleSessionsActiveState();

    if (m_callbacks.onActiveTabChanged)
      m_callbacks.onActiveTabChanged(*incoming, previousViewState);
    if (m_callbacks.onTabsChanged)
      m_callbacks.onTabsChanged();
    return true;
  }

  bool TabManager::focusRelativePane(int delta) {
    const auto panes = panesInTab(m_activeTabId);
    if (panes.size() <= 1 || delta == 0)
      return false;
    const auto it = std::ranges::find(panes, m_activeTabId);
    if (it == panes.end())
      return false;
    const auto count = static_cast<std::ptrdiff_t>(panes.size());
    const auto current = static_cast<std::ptrdiff_t>(it - panes.begin());
    const auto next = (current + (delta % count) + count) % count;
    return focusPane(panes[static_cast<std::size_t>(next)]);
  }

  bool TabManager::closePane(TabId paneId) {
    LogicalTab* logical = findLogicalTab(paneId);
    if (logical == nullptr || splitPaneCount(logical->root.get()) <= 1)
      return false;

    TabId fallbackPaneId = kInvalidTabId;
    if (!removeSplitLeaf(logical->root, paneId, fallbackPaneId) || fallbackPaneId == kInvalidTabId)
      return false;

    const bool closingActive = (paneId == m_activeTabId);
    BrowserTab* closingPane = findTab(paneId);
    BrowserTab* replacement = findTab(fallbackPaneId);
    const TabViewState previousViewState = closingPane != nullptr ? closingPane->viewState : TabViewState{};

    if (logical->activePaneId == paneId)
      logical->activePaneId = fallbackPaneId;

    if (closingActive && closingPane != nullptr && replacement != nullptr) {
      if (m_callbacks.onBeforeTabSwitch)
        m_callbacks.onBeforeTabSwitch(*closingPane, *replacement);
      m_activeTabId = fallbackPaneId;
    }

    const auto it = std::ranges::find_if(m_tabs, [paneId](const auto& t) { return t->id == paneId; });
    if (it != m_tabs.end()) {
      auto doomed = std::move(*it);
      m_tabs.erase(it);
      doomed->shutdown();
    }

    updateVisibleSessionsActiveState();
    if (closingActive && replacement != nullptr && m_callbacks.onActiveTabChanged)
      m_callbacks.onActiveTabChanged(*replacement, previousViewState);

    if (m_callbacks.onTabsChanged)
      m_callbacks.onTabsChanged();
    return true;
  }

  bool TabManager::resizeSplit(SplitNode* node, float fraction) {
    if (node == nullptr || node->isLeaf() || !std::isfinite(fraction))
      return false;
    const float clamped = clampSplitFraction(fraction);
    if (std::abs(clamped - node->fraction) <= 1e-4F)
      return false;
    node->fraction = clamped;
    return true;
  }

  bool TabManager::resetSplitFraction(SplitNode* node) {
    if (node == nullptr || node->isLeaf())
      return false;
    if (std::abs(node->fraction - kDefaultSplitFraction) <= 1e-4F)
      return false;
    node->fraction = kDefaultSplitFraction;
    return true;
  }

  void TabManager::shutdownAll() {
    for (auto& tab : m_tabs)
      tab->shutdown();
  }

  void TabManager::setAdminTransportLauncherForTesting(AdminTransportLauncher launcher) {
    m_adminTransportLauncherForTesting = std::move(launcher);
    for (auto& tab : m_tabs) {
      if (!tab->adminSession.isActive() && !tab->adminSession.isAuthenticating())
        tab->adminSession.setTransportLauncher(m_adminTransportLauncherForTesting);
    }
  }

  void TabManager::configureTabAdminSession(BrowserTab& tab) {
    const TabId tabId = tab.id;
    std::weak_ptr<bool> weakAlive = tab.alive;
    if (m_adminTransportLauncherForTesting)
      tab.adminSession.setTransportLauncher(m_adminTransportLauncherForTesting);
    tab.adminSession.setStateChangedCallback([this, tabId, weakAlive](const AdminSessionStatus& status) {
      const auto locked = weakAlive.lock();
      if (!locked || !*locked || status.tabId != tabId)
        return;
      auto* current = findTab(tabId);
      if (current == nullptr)
        return;
      if (m_callbacks.onTabMetadataChanged)
        m_callbacks.onTabMetadataChanged(tabId);
      if (m_callbacks.onTabAdminSessionChanged)
        m_callbacks.onTabAdminSessionChanged(*current, status);
    });
  }

  void
  TabManager::handleMountRemoved(const std::filesystem::path& mountPath, const std::filesystem::path& fallbackPath) {
    const auto normalizedMount = normalizeTabPath(mountPath);
    if (normalizedMount.empty())
      return;
    std::vector<TabId> affected;
    for (const auto& tab : m_tabs) {
      if (tab->session.browsingTrash())
        continue;
      const auto current = normalizeTabPath(tab->session.path());
      const auto rel = current.lexically_relative(normalizedMount);
      if (current == normalizedMount || (!rel.empty() && *rel.begin() != ".." && !rel.is_absolute()))
        affected.push_back(tab->id);
    }
    for (const TabId tabId : affected) {
      if (auto* tab = findTab(tabId))
        tab->session.navigate(fallbackPath, false);
    }
  }

  BrowserTab& TabManager::activeTab() noexcept {
    assert(!m_tabs.empty());
    if (auto* found = findTab(m_activeTabId))
      return *found;
    return *m_tabs.front();
  }

  const BrowserTab& TabManager::activeTab() const noexcept {
    assert(!m_tabs.empty());
    if (const auto* found = findTab(m_activeTabId))
      return *found;
    return *m_tabs.front();
  }

  BrowserTab* TabManager::findTab(TabId tabId) noexcept {
    for (const auto& tab : m_tabs) {
      if (tab->id == tabId)
        return tab.get();
    }
    return nullptr;
  }

  const BrowserTab* TabManager::findTab(TabId tabId) const noexcept {
    for (const auto& tab : m_tabs) {
      if (tab->id == tabId)
        return tab.get();
    }
    return nullptr;
  }

  TabId TabManager::activeLogicalTabId() const noexcept {
    if (const auto* logical = activeLogicalTab())
      return logical->id;
    return kInvalidTabId;
  }

  LogicalTab* TabManager::findLogicalTab(TabId paneOrTabId) noexcept {
    for (auto& logical : m_logicalTabs) {
      if (logical.id == paneOrTabId || splitContainsPane(logical.root.get(), paneOrTabId))
        return &logical;
    }
    return nullptr;
  }

  const LogicalTab* TabManager::findLogicalTab(TabId paneOrTabId) const noexcept {
    for (const auto& logical : m_logicalTabs) {
      if (logical.id == paneOrTabId || splitContainsPane(logical.root.get(), paneOrTabId))
        return &logical;
    }
    return nullptr;
  }

  std::optional<TabId> TabManager::logicalTabIdFor(TabId paneOrTabId) const noexcept {
    if (const auto* logical = findLogicalTab(paneOrTabId))
      return logical->id;
    return std::nullopt;
  }

  std::vector<TabId> TabManager::panesInTab(TabId paneOrTabId) const {
    std::vector<TabId> out;
    if (const auto* logical = findLogicalTab(paneOrTabId))
      collectSplitPanes(logical->root.get(), out);
    return out;
  }

  bool TabManager::isSplit(TabId paneOrTabId) const noexcept {
    const auto* logical = findLogicalTab(paneOrTabId);
    return logical != nullptr && splitPaneCount(logical->root.get()) > 1;
  }

  bool TabManager::canSplit(TabId paneOrTabId) const noexcept {
    const auto* logical = findLogicalTab(paneOrTabId);
    return logical != nullptr && splitPaneCount(logical->root.get()) < kMaxPanesPerTab;
  }

  std::optional<std::size_t> TabManager::indexOf(TabId tabId) const noexcept {
    for (std::size_t i = 0; i < m_logicalTabs.size(); ++i) {
      if (m_logicalTabs[i].id == tabId || splitContainsPane(m_logicalTabs[i].root.get(), tabId))
        return i;
    }
    return std::nullopt;
  }

  void TabManager::recordClosedTabSnapshot(const LogicalTab& logicalTab, std::size_t index) {
    if (m_closedTabs.size() >= kMaxClosedTabs)
      m_closedTabs.erase(m_closedTabs.begin());
    ClosedTabSnapshot snapshot;
    snapshot.index = index;
    snapshot.activeOriginalPaneId = logicalTab.activePaneId;
    snapshot.layout = cloneSplitTree(logicalTab.root.get(), [](TabId id) { return id; });
    std::vector<TabId> paneIds;
    collectSplitPanes(logicalTab.root.get(), paneIds);
    for (const TabId paneId : paneIds) {
      if (const auto* pane = findTab(paneId)) {
        snapshot.panes.push_back(
            ClosedPaneSnapshot{
                .path = pane->session.location(),
                .backHistory = pane->session.backHistory(),
                .forwardHistory = pane->session.forwardHistory(),
                .viewState = pane->viewState,
                .originalPaneId = paneId,
            }
        );
      }
    }
    m_closedTabs.push_back(std::move(snapshot));
  }

  DirectorySession::Callbacks TabManager::makeSessionCallbacks(TabId tabId) {
    return DirectorySession::Callbacks{
        .sortField =
            [this, tabId] {
              if (const auto* tab = findTab(tabId))
                return tab->viewState.sortField;
              return FileDialogSortField::Name;
            },
        .sortOrder =
            [this, tabId] {
              if (const auto* tab = findTab(tabId))
                return tab->viewState.sortOrder;
              return FileDialogSortOrder::Ascending;
            },
        .searchSortField =
            [this, tabId] {
              if (const auto* tab = findTab(tabId))
                return tab->searchViewState.sortField;
              return FileDialogSortField::Name;
            },
        .searchSortOrder =
            [this, tabId] {
              if (const auto* tab = findTab(tabId))
                return tab->searchViewState.sortOrder;
              return FileDialogSortOrder::Ascending;
            },
        .isSizeColumnVisible =
            [this, tabId] { return m_callbacks.isSizeColumnVisible ? m_callbacks.isSizeColumnVisible(tabId) : false; },
        .isRenaming = [this, tabId] { return m_callbacks.isRenaming ? m_callbacks.isRenaming(tabId) : false; },
        .onDeferRefreshDuringRename =
            [this, tabId] {
              if (m_callbacks.onDeferRefreshDuringRename)
                m_callbacks.onDeferRefreshDuringRename(tabId);
            },
        .onCancelFileGesture =
            [this, tabId] {
              if (tabId == m_activeTabId && m_callbacks.onCancelFileGesture)
                m_callbacks.onCancelFileGesture();
            },
        .onReorderSearchResults =
            [this, tabId] {
              if (tabId == m_activeTabId && m_callbacks.onReorderSearchResults)
                m_callbacks.onReorderSearchResults();
            },
        .onBeforeNavigate =
            [this, tabId](const std::filesystem::path& targetPath, bool pathChanged) {
              auto* tab = findTab(tabId);
              if (tab == nullptr)
                return;
              tab->operationResultAfterRefresh.reset();
              tab->selectionPathToReveal.reset();
              tab->itemsToSelectAfterLoad.clear();
              tab->needsRefresh = false;
              tab->lastStatusMessage.clear();
              if (pathChanged)
                tab->patternSelection.leaveDirectory();
              if (tabId == m_activeTabId && m_callbacks.onActiveBeforeNavigate)
                m_callbacks.onActiveBeforeNavigate(*tab, targetPath, pathChanged);
            },
        .onBeforePathChange =
            [this, tabId](const std::filesystem::path& newPath) {
              auto* tab = findTab(tabId);
              if (tab == nullptr)
                return;
              tab->clearSelection();
              tab->clearBrowsingSelection();
              tab->pendingScrollOffsetAfterRefresh.reset();
              if (m_callbacks.onAnyBeforePathChange)
                m_callbacks.onAnyBeforePathChange(*tab, newPath);
              if (tabId == m_activeTabId && m_callbacks.onActiveBeforePathChange)
                m_callbacks.onActiveBeforePathChange(*tab, newPath);
            },
        .onAfterNavigatePathSet =
            [this, tabId](const std::filesystem::path& path, bool pathChanged) {
              auto* tab = findTab(tabId);
              if (tab == nullptr)
                return;
              if (pathChanged && m_callbacks.onAnyViewLocationChanged)
                m_callbacks.onAnyViewLocationChanged(*tab);
              if (m_callbacks.onInvalidateMountCapacities)
                m_callbacks.onInvalidateMountCapacities(path);
              if (m_callbacks.onTabMetadataChanged)
                m_callbacks.onTabMetadataChanged(tabId);
              if (tabId == m_activeTabId && m_callbacks.onActiveAfterNavigatePathSet)
                m_callbacks.onActiveAfterNavigatePathSet(*tab, path, tab->session.browsingTrash());
            },
        .onEnumerateStarted =
            [this, tabId](const std::filesystem::path& path, bool trash) {
              auto* tab = findTab(tabId);
              if (tab == nullptr)
                return;
              tab->cancelSelectionInfoQuery();
              if (m_callbacks.onAnyEnumerateStarted)
                m_callbacks.onAnyEnumerateStarted(*tab, path, trash);
              tab->lastStatusMessage = "Loading…";
              if (tabId == m_activeTabId) {
                if (!trash) {
                  tab->queryStatusFreeSpaceAsync(path);
                  if (!tab->hasActiveAdminSession() && m_callbacks.onResolvePathAsync)
                    m_callbacks.onResolvePathAsync(path);
                } else {
                  tab->cancelStatusFreeSpaceQuery();
                }
                if (m_callbacks.onActiveEnumerateStarted)
                  m_callbacks.onActiveEnumerateStarted(*tab, path, trash);
              } else {
                tab->cancelStatusFreeSpaceQuery();
              }
            },
        .onEntriesLoaded =
            [this, tabId](bool chooseFirst) {
              auto* tab = findTab(tabId);
              if (tab == nullptr)
                return;
              tab->reconcileSelectionWithEntries();
              tab->applyPatternSelection();
              chooseFirst = chooseFirst && !tab->patternSelection.canApply();
              if (!tab->itemsToSelectAfterLoad.empty()) {
                auto requested = std::exchange(tab->itemsToSelectAfterLoad, {});
                std::unordered_set<std::string_view> names;
                for (const auto& item : requested)
                  names.insert(item.native());
                std::unordered_set<std::string> selection;
                for (const auto& entry : tab->session.entries()) {
                  if (names.contains(entry.absPath.native()))
                    selection.insert(entry.absPath.native());
                }
                const auto first = std::ranges::find_if(requested, [&](const auto& item) {
                  return selection.contains(item.native());
                });
                if (first != requested.end()) {
                  tab->setSelectionWithAnchor(std::move(selection), *first);
                  tab->selectionPathToReveal = *first;
                }
                chooseFirst = false;
              }
              if (m_callbacks.onSearchActivityChanged)
                m_callbacks.onSearchActivityChanged(tabId);
              if (m_callbacks.onAnyEntriesLoaded)
                m_callbacks.onAnyEntriesLoaded(*tab, chooseFirst);
              if (tabId == m_activeTabId && m_callbacks.onActiveEntriesLoaded)
                m_callbacks.onActiveEntriesLoaded(*tab, chooseFirst);
            },
        .onAfterEntriesLoaded =
            [this, tabId] {
              auto* tab = findTab(tabId);
              if (tab == nullptr)
                return;
              if (m_callbacks.onApplyPendingPasteSelection)
                m_callbacks.onApplyPendingPasteSelection(*tab);
              if (m_callbacks.onTabMetadataChanged)
                m_callbacks.onTabMetadataChanged(tabId);
            },
        .onEntryMonitoredRenamed =
            [this, tabId](const std::filesystem::path& oldPath, const std::filesystem::path& newPath) {
              auto* tab = findTab(tabId);
              if (tab == nullptr)
                return;
              tab->renameSelectedPath(oldPath, newPath);
            },
        .onEntryMonitoredRemoved =
            [this, tabId](const std::filesystem::path& path) {
              auto* tab = findTab(tabId);
              if (tab == nullptr)
                return;
              tab->eraseSelectedPath(path);
            },
        .onEntriesChanged =
            [this, tabId] {
              auto* tab = findTab(tabId);
              if (!tab)
                return;
              if (!tab->session.search().active())
                (void)tab->restoreBrowsingSelection();
              tab->applyPatternSelection();
              if (m_callbacks.onSearchActivityChanged)
                m_callbacks.onSearchActivityChanged(tabId);
              if (m_callbacks.onAnyEntriesChanged)
                m_callbacks.onAnyEntriesChanged(*tab);
              if (tabId == m_activeTabId && m_callbacks.onActiveEntriesChanged)
                m_callbacks.onActiveEntriesChanged(*tab);
            },
        .onEntryChangedAt =
            [this, tabId](std::size_t index) {
              auto* tab = findTab(tabId);
              if (tab == nullptr)
                return;
              if (m_callbacks.onAnyEntryChangedAt)
                m_callbacks.onAnyEntryChangedAt(*tab, index);
              if (tabId == m_activeTabId && m_callbacks.onActiveEntryChangedAt)
                m_callbacks.onActiveEntryChangedAt(*tab, index);
            },
        .onMonitorQueryCompleted =
            [this, tabId] {
              auto* tab = findTab(tabId);
              if (tab == nullptr)
                return;
              if (m_callbacks.onAnyMonitorQueryCompleted)
                m_callbacks.onAnyMonitorQueryCompleted(*tab);
              if (tabId == m_activeTabId && m_callbacks.onActiveMonitorQueryCompleted)
                m_callbacks.onActiveMonitorQueryCompleted(*tab);
            },
        .onBackgroundMonitorDirty =
            [this, tabId] {
              if (auto* tab = findTab(tabId))
                tab->needsRefresh = true;
            },
        .onStatus =
            [this, tabId](std::string text) {
              auto* tab = findTab(tabId);
              if (tab == nullptr)
                return;
              tab->lastStatusMessage = text;
              if (tabId == m_activeTabId && m_callbacks.onActiveStatus)
                m_callbacks.onActiveStatus(*tab, std::move(text));
            },
        .onEnumerateFailed =
            [this, tabId](const std::string& detail) {
              auto* tab = findTab(tabId);
              if (tab == nullptr)
                return;
              tab->itemsToSelectAfterLoad.clear();
              std::string msg = tab->operationResultAfterRefresh
                  ? *tab->operationResultAfterRefresh + "; refresh failed: " + detail
                  : detail;
              tab->operationResultAfterRefresh.reset();
              tab->lastStatusMessage = msg;
              if (tabId == m_activeTabId && m_callbacks.onActiveStatus)
                m_callbacks.onActiveStatus(*tab, std::move(msg));
            },
        .onEnumerateCompletedStatus =
            [this, tabId](bool empty) {
              auto* tab = findTab(tabId);
              if (tab == nullptr)
                return;
              const bool emptyFolder = empty && !tab->session.browsingNetwork();
              std::string msg = tab->operationResultAfterRefresh.value_or(emptyFolder ? "This folder is empty" : "");
              tab->operationResultAfterRefresh.reset();
              tab->lastStatusMessage = msg;
              if (tabId == m_activeTabId && m_callbacks.onActiveStatus)
                m_callbacks.onActiveStatus(*tab, std::move(msg));
            },
        .archivePassword = m_callbacks.archivePassword,
        .recentItems = m_callbacks.recentItems,
        .browseSmbServer = m_callbacks.browseSmbServer,
    };
  }

} // namespace filemanager

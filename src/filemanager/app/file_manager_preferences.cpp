#include "core/deferred_call.h"
#include "core/log.h"
#include "filemanager/app/file_manager.h"
#include "filemanager/app/startup_path.h"
#include "filemanager/navigation/path_autocomplete.h"
#include "ui/controls/color_picker.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"

#include <algorithm>

namespace {
  using filemanager::isExistingDirectory;

  void jumpHistory(
      filemanager::BrowserLocation current, std::vector<filemanager::BrowserLocation>& source,
      std::vector<filemanager::BrowserLocation>& destination, std::size_t steps,
      const std::function<void(filemanager::BrowserLocation)>& navigate
  ) {
    if (steps == 0 || steps > source.size())
      return;
    for (; steps > 0; --steps) {
      destination.push_back(std::move(current));
      current = std::move(source.back());
      source.pop_back();
    }
    navigate(std::move(current));
  }
} // namespace

std::filesystem::path FileManager::resolveStartupLocationPath() const {
  using filemanager::StartupLocation;
  const auto mode = m_settings.startupLocation();
  const auto path = mode == StartupLocation::Last
      ? m_runtimeState.loadLastVisitedLocation().value_or(std::filesystem::path{})
      : mode == StartupLocation::Custom ? m_settings.startupCustomPath()
                                        : std::filesystem::path{};
  return isExistingDirectory(path) ? path : defaultTabPath();
}

std::filesystem::path FileManager::initialWindowLocation() const {
  if (m_startupOptions.explicitPath)
    return *m_startupOptions.explicitPath;
  if (m_settings.restoreTabs()) {
    const auto saved = m_runtimeState.loadLastWindowTabs();
    const auto first = std::ranges::find_if(saved.paths, isExistingDirectory);
    if (first != saved.paths.end())
      return *first;
  }
  return resolveStartupLocationPath();
}

void FileManager::restoreWindowTabs() {
  if (!m_startupOptions.explicitPath && !m_startupOptions.fileManagerActivation && m_settings.restoreTabs()) {
    const auto saved = m_runtimeState.loadLastWindowTabs();
    std::size_t insertion = 0;
    auto selected = m_tabs.activeTabId();
    const bool hasLayouts = saved.layouts.size() == saved.paths.size();
    for (std::size_t i = 0; i < saved.paths.size(); ++i) {
      if (!filemanager::isExistingDirectory(saved.paths[i]))
        continue;
      const auto id = insertion++ == 0
          ? m_tabs.activeTabId()
          : m_tabs.openTab(saved.paths[i], directoryViewForPath(saved.paths[i]), false, std::nullopt, false);
      if (insertion > 1)
        m_tabs.findTab(id)->needsRefresh = true;
      filemanager::TabId activePaneInTab = id;
      if (hasLayouts && !saved.layouts[i].nodes.empty()) {
        const auto& layout = saved.layouts[i];
        std::size_t leafCounter = 0;
        auto restoreNode = [&](auto& self, int nodeIdx, filemanager::TabId currentPaneId) -> void {
          if (nodeIdx < 0 || static_cast<std::size_t>(nodeIdx) >= layout.nodes.size())
            return;
          const auto& nodeData = layout.nodes[static_cast<std::size_t>(nodeIdx)];
          if (nodeData.first < 0 || nodeData.second < 0) {
            if (auto* pane = m_tabs.findTab(currentPaneId);
                pane != nullptr && filemanager::isExistingDirectory(nodeData.path)) {
              pane->session.navigateLocation(nodeData.path, false);
              pane->needsRefresh = (i != saved.activeIndex || leafCounter != layout.activeLeafIndex);
            }
            if (leafCounter == layout.activeLeafIndex)
              activePaneInTab = currentPaneId;
            ++leafCounter;
            return;
          }
          const auto newPaneId = m_tabs.splitPane(currentPaneId, nodeData.orientation, false);
          if (newPaneId == filemanager::kInvalidTabId)
            return;
          if (auto* logical = m_tabs.findLogicalTab(currentPaneId)) {
            auto findSplit = [&](auto& findSelf, filemanager::SplitNode* n) -> filemanager::SplitNode* {
              if (n == nullptr || n->isLeaf())
                return nullptr;
              if (filemanager::splitContainsPane(n->first.get(), currentPaneId)
                  && filemanager::splitContainsPane(n->second.get(), newPaneId))
                return n;
              if (auto* found = findSelf(findSelf, n->first.get()))
                return found;
              return findSelf(findSelf, n->second.get());
            };
            if (auto* splitNode = findSplit(findSplit, logical->root.get()))
              (void)m_tabs.resizeSplit(splitNode, nodeData.fraction);
          }
          self(self, nodeData.first, currentPaneId);
          self(self, nodeData.second, newPaneId);
        };
        restoreNode(restoreNode, 0, id);
      }
      if (i == saved.activeIndex)
        selected = activePaneInTab;
    }
    if (auto* selectedTab = m_tabs.findTab(selected))
      selectedTab->needsRefresh = false;
    (void)m_tabs.activateTab(selected);
    m_workspace.syncPaneBindings();
  }
}

std::filesystem::path FileManager::resolveNewTabPath() const {
  using filemanager::NewTabLocation;
  switch (m_settings.newTabLocation()) {
  case NewTabLocation::Current:
    if (activeSession().canSearch()
        && !activeTab().administratorBrowsing
        && isExistingDirectory(activeSession().path()))
      return activeSession().path();
    break;
  case NewTabLocation::Custom: {
    const auto custom = m_settings.newTabCustomPath();
    if (isExistingDirectory(custom))
      return custom;
    break;
  }
  case NewTabLocation::Startup:
    return resolveStartupLocationPath();
  case NewTabLocation::Home:
    break;
  }
  return defaultTabPath();
}

std::optional<std::size_t> FileManager::newTabInsertIndex() const {
  if (m_settings.newTabPosition() != filemanager::NewTabPosition::AfterCurrent)
    return std::nullopt;
  const auto idx = m_tabs.indexOf(m_tabs.activeTabId());
  if (!idx)
    return std::nullopt;
  return *idx + 1;
}

void FileManager::openFolderWithMiddleClick(filemanager::BrowserLocation target) {
  using filemanager::MiddleClickFolderAction;
  const auto action = m_settings.middleClickFolder();
  if (action == MiddleClickFolderAction::None)
    return;
  if (action == MiddleClickFolderAction::NewWindow) {
    if (!target.archiveDirectory && !activeTab().administratorBrowsing && !activeTab().hasActiveAdminSession())
      launchNewWindow(target.path);
    return;
  }
  const bool activate = action == MiddleClickFolderAction::ForegroundTab;
  if (target.archiveDirectory)
    (void)m_tabs.openTab(std::move(target), m_settings.loadDirectoryView(), activate, newTabInsertIndex());
  else
    (void)openFolderInNewTab(target.path, activate);
}

void FileManager::startInstanceCoordinator() {
  (void)m_instanceCoordinator.start({}, [this](const std::filesystem::path& path, std::string_view activationToken) {
    if (!m_windowOpen || m_quitting || m_settings.externalOpenMode() != filemanager::ExternalOpenMode::NewTab)
      return false;
    if (openFolderInNewTab(path, true) == filemanager::kInvalidTabId)
      return false;
    activateWindow(activationToken);
    return true;
  });
}

void FileManager::activateWindow(std::string_view activationToken) {
  const std::weak_ptr<bool> alive = m_alive;
  DeferredCall::callLater([this, alive, token = std::string(activationToken)] {
    const auto life = alive.lock();
    if (life && *life && m_windowOpen && m_surface) {
      Logger("files-wayland").debug("Activating main window (hasToken={})", !token.empty());
      m_wayland.activateSurface(m_surface->wlSurface(), token);
    } else {
      Logger("files-wayland").warn("Window activation request dropped: main window is unavailable");
    }
  });
}

void FileManager::startFileManagerBus() {
  if (!filemanager::FileManagerBus::isDefaultDirectoryHandler())
    return;
  g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
  if (bus) {
    (void)m_fileManagerBus.start(bus, [this](bool reveal, const auto& paths, std::string_view token) {
      if (!m_windowOpen || m_quitting || !openExternalPaths(reveal, paths))
        return false;
      activateWindow(token);
      return true;
    });
  }
}

bool FileManager::openExternalPaths(bool reveal, const std::vector<std::filesystem::path>& paths) {
  using std::filesystem::path;
  std::vector<std::pair<path, std::vector<path>>> locations;
  for (const auto& item : paths) {
    const auto parent = reveal && item.has_relative_path() ? item.parent_path() : item;
    auto location = std::ranges::find_if(locations, [&](const auto& group) { return group.first == parent; });
    if (location == locations.end()) {
      if (!isExistingDirectory(parent))
        continue;
      location = locations.emplace(locations.end(), parent, std::vector<path>{});
    }
    if (reveal && item != parent)
      location->second.push_back(item);
  }
  if (locations.empty())
    return false;

  auto first = filemanager::kInvalidTabId;
  auto index = newTabInsertIndex();
  for (auto& [directory, items] : locations) {
    const auto id = std::exchange(m_startupOptions.fileManagerActivation, false)
        ? m_tabs.activeTabId()
        : m_tabs.openTab(directory, directoryViewForPath(directory), false, index, false);
    if (first == filemanager::kInvalidTabId)
      first = id;
    if (index)
      ++*index;

    auto& tab = *m_tabs.findTab(id);
    tab.session.navigateLocation(directory, false, {}, {}, items);
    tab.itemsToSelectAfterLoad = std::move(items);
  }
  (void)m_tabs.activateTab(first);
  return true;
}

void FileManager::recordLocationVisit(filemanager::BrowserTab& tab) {
  const auto& session = tab.session;
  const auto& path = session.path();
  if (!m_surface
      || session.browsingTrash()
      || session.browsingRecent()
      || session.browsingNetwork()
      || session.browsingSmbServer()
      || session.browsingArchive()
      || tab.administratorBrowsing
      || tab.hasActiveAdminSession()
      || !isExistingDirectory(path)) {
    m_lastRecordedLocation.reset();
    return;
  }
  const auto location = std::pair{tab.id, path};
  if (m_lastRecordedLocation == location)
    return;
  m_lastRecordedLocation = location;
  (void)m_runtimeState.saveLastVisitedLocation(path);
  if (m_settings.recentActivityEnabled()) {
    (void)m_recentActivity.update([&](auto& store) {
      store.recordDirectoryVisit(path);
      return true;
    });
  }
}

void FileManager::recordFileOpen(const std::filesystem::path& path) {
  if (m_settings.recentActivityEnabled()) {
    (void)m_recentActivity.update([&](auto& store) {
      store.recordFileOpen(path);
      return true;
    });
  }
}

void FileManager::saveWindowSessionState() {
  if (m_surface && m_settings.rememberWindowGeometry()) {
    const auto width = m_surface->floatingWidth();
    const auto height = m_surface->floatingHeight();
    if (width != 0 && height != 0)
      (void)m_runtimeState.saveMainWindowGeometry({width, height, m_surface->isMaximized()});
  }
  filemanager::SavedTabsState saved;
  const auto activeLogicalId = m_tabs.activeLogicalTabId();
  for (const auto& logical : m_tabs.logicalTabs()) {
    filemanager::SavedTabLayout layout;
    std::filesystem::path fallbackPath;
    std::size_t leafCount = 0;

    auto collectNode = [&](auto& self, const filemanager::SplitNode* node) -> int {
      if (node == nullptr)
        return -1;
      if (node->isLeaf()) {
        const auto* pane = m_tabs.findTab(node->paneId);
        if (pane == nullptr
            || pane->administratorBrowsing
            || pane->hasActiveAdminSession()
            || pane->session.browsingArchive()
            || !isExistingDirectory(pane->session.path())) {
          return -1;
        }
        if (fallbackPath.empty() || pane->id == logical.activePaneId)
          fallbackPath = pane->session.path();
        if (pane->id == logical.activePaneId)
          layout.activeLeafIndex = leafCount;
        ++leafCount;
        const int idx = static_cast<int>(layout.nodes.size());
        layout.nodes.push_back(filemanager::SavedSplitNodeData{.path = pane->session.path()});
        return idx;
      }
      const int idx = static_cast<int>(layout.nodes.size());
      layout.nodes.push_back(
          filemanager::SavedSplitNodeData{
              .orientation = node->orientation,
              .fraction = node->fraction,
          }
      );
      const int firstIdx = self(self, node->first.get());
      const int secondIdx = self(self, node->second.get());
      if (firstIdx < 0 && secondIdx < 0)
        return -1;
      if (firstIdx < 0) {
        layout.nodes[static_cast<std::size_t>(idx)] = layout.nodes[static_cast<std::size_t>(secondIdx)];
        return idx;
      }
      if (secondIdx < 0) {
        layout.nodes[static_cast<std::size_t>(idx)] = layout.nodes[static_cast<std::size_t>(firstIdx)];
        return idx;
      }
      layout.nodes[static_cast<std::size_t>(idx)].first = firstIdx;
      layout.nodes[static_cast<std::size_t>(idx)].second = secondIdx;
      return idx;
    };

    if (collectNode(collectNode, logical.root.get()) < 0 || fallbackPath.empty())
      continue;
    if (logical.id == activeLogicalId)
      saved.activeIndex = saved.paths.size();
    saved.paths.push_back(fallbackPath);
    saved.layouts.push_back(std::move(layout));
  }
  (void)m_runtimeState.saveLastWindowTabs(saved);
}

bool FileManager::handleWindowCloseRequest() {
  using filemanager::DialogChoiceStyle;
  if (!m_windowOpen)
    return false;
  if (m_modalDialog.isOpen())
    return false;
  if (m_tabs.count() > 1 && m_settings.confirmCloseMultipleTabs()) {
    const auto activeId = m_tabs.activeTabId();
    showDialog(
        "Close window?", "This window has multiple tabs.",
        {{"Cancel", 0, DialogChoiceStyle::Cancel},
         {"Close current tab", 1, DialogChoiceStyle::Normal},
         {"Close entire window", 2, DialogChoiceStyle::Primary}},
        [this, activeId](int choice) {
          if (choice == 1)
            (void)closeTab(activeId);
          else if (choice == 2 && confirmCloseWithOperations())
            performWindowClose();
        },
        m_surface.get()
    );
    return false;
  }
  return confirmCloseWithOperations();
}

bool FileManager::confirmCloseWithOperations() {
  using filemanager::DialogChoiceStyle;
  if (!m_operations.active() || !m_settings.confirmCloseActiveOperations())
    return true;
  showDialog(
      "File operations are active", "Choose what to do with the running operations.",
      {{"Keep window open", 0, DialogChoiceStyle::Cancel},
       {"Continue in background", 1, DialogChoiceStyle::Normal},
       {"Cancel operations and close", 2, DialogChoiceStyle::Destructive}},
      [this](int choice) {
        if (choice == 0)
          return;
        if (choice == 2) {
          for (const auto& operation : m_operations.operations())
            if (!operation.finished)
              m_operations.cancel(operation.id);
        }
        performWindowClose();
      },
      m_surface.get()
  );
  return false;
}

void FileManager::performWindowClose() {
  if (!m_surface || !m_windowOpen)
    return;
  m_surface->setCloseRequestCallback({});
  ToplevelSurface::handleToplevelClose(m_surface.get(), nullptr);
  syncProgressWindow();
}

void FileManager::showPreferenceColorPicker(std::string title, Color initial, std::function<void(Color)> apply) {
  if (!m_settingsWindow || !m_settingsWindow->isOpen())
    return;
  const auto color = std::make_shared<Color>(initial);
  m_modalDialog.showDialog(
      std::move(title), {},
      {{"Cancel", 0, filemanager::DialogChoiceStyle::Cancel}, {"Apply", 1, filemanager::DialogChoiceStyle::Primary}},
      [color, apply = std::move(apply)](int result) {
        if (result == 1)
          apply(*color);
      },
      m_settingsWindow->surface(),
      filemanager::ModalDialogHost::CustomContent{
          .buildFields =
              [color](Flex& root, float) {
                auto picker = std::make_unique<ColorPicker>();
                picker->setFillWidth();
                picker->setAlphaEnabled(true);
                picker->setColor(*color);
                picker->setOnColorChanged([color](const Color& next) { *color = next; });
                root.addChild(std::move(picker));
              },
          .useMeasuredMinHeight = true,
          .selectDropdowns = true,
          .rememberSize = false,
          .preferredWidth = 440,
      }
  );
}

void FileManager::jumpBackHistory(std::size_t steps) {
  auto& session = activeSession();
  jumpHistory(session.location(), session.backHistory(), session.forwardHistory(), steps, [this](auto location) {
    navigateLocation(std::move(location), false);
  });
}

void FileManager::jumpForwardHistory(std::size_t steps) {
  auto& session = activeSession();
  jumpHistory(session.location(), session.forwardHistory(), session.backHistory(), steps, [this](auto location) {
    navigateLocation(std::move(location), false);
  });
}

void FileManager::openHistoryMenu(bool forward, float x, float y) {
  const auto& history = forward ? activeSession().forwardHistory() : activeSession().backHistory();
  std::vector<ContextMenuControlEntry> entries;
  for (std::size_t i = 1; i <= history.size(); ++i) {
    const auto& location = history[history.size() - i];
    const auto label = location.archiveDirectory ? location.path.string() + " / " + *location.archiveDirectory
                                                 : location.path.string();
    entries.push_back({.id = static_cast<int>(i), .label = label});
  }
  if (!entries.empty()) {
    m_menus.showPlacesMenu(std::move(entries), x, y, false, [this, forward](int id) {
      if (forward)
        jumpForwardHistory(static_cast<std::size_t>(id));
      else
        jumpBackHistory(static_cast<std::size_t>(id));
    });
  }
}

void FileManager::closeLocationAutocomplete() {
  if (std::exchange(m_showingLocationSuggestions, false) && m_menus.hasOpenPopup())
    m_menus.closeAll();
}

bool FileManager::acceptLocationAutocompleteTab() {
  if (!m_locationInput || !m_surface || activeTab().administratorBrowsing || activeTab().hasActiveAdminSession())
    return false;
  const auto input = m_locationInput->value();
  auto result = filemanager::completeDirectoryPath(input, g_get_home_dir());
  if (result.suggestions.empty())
    return false;
  if (result.suggestions.size() == 1 || result.commonPrefix.size() > input.size())
    m_locationInput->setValue(result.commonPrefix);
  if (result.suggestions.size() == 1)
    return true;

  float x = 0.0F, y = 0.0F;
  Node::absolutePosition(m_locationInput, x, y);
  std::vector<ContextMenuControlEntry> entries;
  entries.reserve(result.suggestions.size());
  for (std::size_t i = 0; i < result.suggestions.size(); ++i)
    entries.push_back({.id = static_cast<int>(i), .label = result.suggestions[i]});
  m_showingLocationSuggestions = true;
  m_menus.showPlacesMenu(
      std::move(entries), x, y + m_locationInput->height(), true,
      [this, suggestions = std::move(result.suggestions)](int id) {
        m_showingLocationSuggestions = false;
        setLocationEditMode(true);
        m_locationInput->setValue(suggestions.at(static_cast<std::size_t>(id)));
      }
  );
  return true;
}

#include "filemanager/app/session_controller.h"

#include "core/deferred_call.h"
#include "core/log.h"
#include "filemanager/app/startup_path.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/config/recent_activity_store.h"
#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/navigation/navigation_controller.h"
#include "filemanager/operations/file_operation_manager.h"
#include "filemanager/views/view_preferences_controller.h"
#include "filemanager/window/main_window_controller.h"
#include "filemanager/workspace/split_layout.h"
#include "filemanager/workspace/tab_manager.h"
#include "filemanager/workspace/workspace_controller.h"
#include "wayland/toplevel_surface.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <chrono>
#include <gio/gio.h>

namespace filemanager {

  std::filesystem::path SessionController::resolveStartupLocationPath(
      const FileManagerSettings& settings,
      const FilesRuntimeState& runtimeState
  ) {
    using filemanager::StartupLocation;
    const auto mode = settings.startupLocation();
    const auto path = mode == StartupLocation::Last
        ? runtimeState.loadLastVisitedLocation().value_or(std::filesystem::path{})
        : mode == StartupLocation::Custom ? settings.startupCustomPath()
                                          : std::filesystem::path{};
    return isExistingDirectory(path) ? path : defaultTabPath();
  }

  std::filesystem::path SessionController::initialWindowLocation(
      const std::optional<std::filesystem::path>& explicitPath,
      const FileManagerSettings& settings,
      const FilesRuntimeState& runtimeState
  ) {
    if (explicitPath)
      return *explicitPath;
    if (settings.restoreTabs()) {
      const auto saved = runtimeState.loadLastWindowTabs();
      const auto first = std::ranges::find_if(saved.paths, isExistingDirectory);
      if (first != saved.paths.end())
        return *first;
    }
    return resolveStartupLocationPath(settings, runtimeState);
  }

  std::filesystem::path SessionController::defaultTabPath() {
    try {
      return std::filesystem::path(filemanager::startupPath(""));
    } catch (const std::exception&) {
      std::error_code error;
      const auto cwd = std::filesystem::current_path(error);
      return error ? std::filesystem::path("/") : cwd;
    }
  }

  std::filesystem::path SessionController::resolveNewTabPath() const {
    using filemanager::NewTabLocation;
    switch (m_dependencies.settings.newTabLocation()) {
    case NewTabLocation::Current:
      if (m_dependencies.tabs.activeTab().session.canSearch()
          && !m_dependencies.tabs.activeTab().administratorBrowsing
          && isExistingDirectory(m_dependencies.tabs.activeTab().session.path()))
        return m_dependencies.tabs.activeTab().session.path();
      break;
    case NewTabLocation::Custom: {
      const auto custom = m_dependencies.settings.newTabCustomPath();
      if (isExistingDirectory(custom))
        return custom;
      break;
    }
    case NewTabLocation::Startup:
      return resolveStartupLocationPath(m_dependencies.settings, m_dependencies.runtimeState);
    case NewTabLocation::Home:
      break;
    }
    return defaultTabPath();
  }

  std::optional<std::size_t> SessionController::newTabInsertIndex() const {
    if (m_dependencies.settings.newTabPosition() != filemanager::NewTabPosition::AfterCurrent)
      return std::nullopt;
    const auto idx = m_dependencies.tabs.indexOf(m_dependencies.tabs.activeTabId());
    if (!idx)
      return std::nullopt;
    return *idx + 1;
  }

  void SessionController::start() {
    startInstanceCoordinator();
    startFileManagerBus();
    if (!m_instanceCoordinator.listening()
        && !filemanager::InstanceCoordinator::defaultSocketPath().empty()) {
      m_instanceRetryTimer.startRepeating(std::chrono::seconds(1), [this] {
        startInstanceCoordinator();
        if (m_instanceCoordinator.listening())
          m_instanceRetryTimer.stop();
      });
    }
  }
  void SessionController::stop() {
    m_instanceRetryTimer.stop();
    m_instanceCoordinator.stop();
    m_fileManagerBus.stop();
  }

  void SessionController::restoreWindowTabs() {
    if (!m_dependencies.explicitPath
        && !m_dependencies.fileManagerActivation
        && m_dependencies.settings.restoreTabs()) {
      const auto saved = m_dependencies.runtimeState.loadLastWindowTabs();
      std::size_t insertion = 0;
      auto selected = m_dependencies.tabs.activeTabId();
      const bool hasLayouts = saved.layouts.size() == saved.paths.size();
      for (std::size_t i = 0; i < saved.paths.size(); ++i) {
        if (!filemanager::isExistingDirectory(saved.paths[i]))
          continue;
        const auto id = insertion++ == 0
            ? m_dependencies.tabs.activeTabId()
            : m_dependencies.tabs.openTab(
                  saved.paths[i],
                  m_dependencies.viewPreferences.directoryViewForPath(saved.paths[i]),
                  false,
                  std::nullopt,
                  false
              );
        if (insertion > 1)
          m_dependencies.tabs.findTab(id)->needsRefresh = true;
        filemanager::TabId activePaneInTab = id;
        if (hasLayouts && !saved.layouts[i].nodes.empty()) {
          const auto& layout = saved.layouts[i];
          std::size_t leafCounter = 0;
          auto restoreNode =
              [&](auto& self, int nodeIdx, filemanager::TabId currentPaneId) -> void {
            if (nodeIdx < 0 || static_cast<std::size_t>(nodeIdx) >= layout.nodes.size())
              return;
            const auto& nodeData = layout.nodes[static_cast<std::size_t>(nodeIdx)];
            if (nodeData.first < 0 || nodeData.second < 0) {
              if (auto* pane = m_dependencies.tabs.findTab(currentPaneId);
                  pane != nullptr && filemanager::isExistingDirectory(nodeData.path)) {
                pane->session.navigateLocation(nodeData.path, false);
                pane->needsRefresh =
                    (i != saved.activeIndex || leafCounter != layout.activeLeafIndex);
              }
              if (leafCounter == layout.activeLeafIndex)
                activePaneInTab = currentPaneId;
              ++leafCounter;
              return;
            }
            const auto newPaneId =
                m_dependencies.tabs.splitPane(currentPaneId, nodeData.orientation, false);
            if (newPaneId == filemanager::kInvalidTabId)
              return;
            if (auto* logical = m_dependencies.tabs.findLogicalTab(currentPaneId)) {
              auto findSplit = [&](auto& findSelf,
                                   filemanager::SplitNode* n) -> filemanager::SplitNode* {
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
                (void)m_dependencies.tabs.resizeSplit(splitNode, nodeData.fraction);
            }
            self(self, nodeData.first, currentPaneId);
            self(self, nodeData.second, newPaneId);
          };
          restoreNode(restoreNode, 0, id);
        }
        if (i == saved.activeIndex)
          selected = activePaneInTab;
      }
      if (auto* selectedTab = m_dependencies.tabs.findTab(selected))
        selectedTab->needsRefresh = false;
      (void)m_dependencies.tabs.activateTab(selected);
      m_dependencies.workspace.syncPaneBindings();
    }
  }

  void SessionController::startInstanceCoordinator() {
    (void)m_instanceCoordinator.start(
        {},
        [this](const std::filesystem::path& path, std::string_view activationToken) {
          if (!m_dependencies.windowOpen
              || m_dependencies.quitting
              || m_dependencies.settings.externalOpenMode()
                  != filemanager::ExternalOpenMode::NewTab)
            return false;
          if (m_dependencies.openFolderInNewTab(path, true) == filemanager::kInvalidTabId)
            return false;
          activateWindow(activationToken);
          return true;
        }
    );
  }

  void SessionController::activateWindow(std::string_view activationToken) {
    const std::weak_ptr<bool> alive = m_dependencies.alive;
    DeferredCall::callLater([this, alive, token = std::string(activationToken)] {
      const auto life = alive.lock();
      if (life && *life && m_dependencies.windowOpen && m_dependencies.window.surface()) {
        Logger("files-wayland").debug("Activating main window (hasToken={})", !token.empty());
        m_dependencies.wayland.activateSurface(m_dependencies.window.surface()->wlSurface(), token);
      } else {
        Logger("files-wayland")
            .warn("Window activation request dropped: main window is unavailable");
      }
    });
  }

  void SessionController::startFileManagerBus() {
    if (!filemanager::FileManagerBus::isDefaultDirectoryHandler())
      return;
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    if (bus) {
      (void)m_fileManagerBus.start(
          bus,
          [this](bool reveal, const auto& paths, std::string_view token) {
            if (!m_dependencies.windowOpen
                || m_dependencies.quitting
                || !openExternalPaths(reveal, paths))
              return false;
            activateWindow(token);
            return true;
          }
      );
    }
  }

  bool SessionController::openExternalPaths(
      bool reveal,
      const std::vector<std::filesystem::path>& paths
  ) {
    return m_dependencies.navigation.openExternalPaths(
        reveal,
        paths,
        m_dependencies.fileManagerActivation,
        newTabInsertIndex()
    );
  }

  void SessionController::recordLocationVisit(filemanager::BrowserTab& tab) {
    const auto& session = tab.session;
    const auto& path = session.path();
    if (!m_dependencies.window.surface()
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
    (void)m_dependencies.runtimeState.saveLastVisitedLocation(path);
    if (m_dependencies.settings.recentActivityEnabled()) {
      (void)m_dependencies.recentActivity.update([&](auto& store) {
        store.recordDirectoryVisit(path);
        return true;
      });
    }
  }

  void SessionController::recordFileOpen(const std::filesystem::path& path) {
    if (m_dependencies.settings.recentActivityEnabled()) {
      (void)m_dependencies.recentActivity.update([&](auto& store) {
        store.recordFileOpen(path);
        return true;
      });
    }
  }

  void SessionController::saveWindowSessionState() {
    if (m_dependencies.window.surface() && m_dependencies.settings.rememberWindowGeometry()) {
      const auto width = m_dependencies.window.surface()->floatingWidth();
      const auto height = m_dependencies.window.surface()->floatingHeight();
      if (width != 0 && height != 0)
        (void)m_dependencies.runtimeState.saveMainWindowGeometry(
            {width, height, m_dependencies.window.surface()->isMaximized()}
        );
    }
    filemanager::SavedTabsState saved;
    const auto activeLogicalId = m_dependencies.tabs.activeLogicalTabId();
    for (const auto& logical : m_dependencies.tabs.logicalTabs()) {
      filemanager::SavedTabLayout layout;
      std::filesystem::path fallbackPath;
      std::size_t leafCount = 0;

      auto collectNode = [&](auto& self, const filemanager::SplitNode* node) -> int {
        if (node == nullptr)
          return -1;
        if (node->isLeaf()) {
          const auto* pane = m_dependencies.tabs.findTab(node->paneId);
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
          layout.nodes[static_cast<std::size_t>(idx)] =
              layout.nodes[static_cast<std::size_t>(secondIdx)];
          return idx;
        }
        if (secondIdx < 0) {
          layout.nodes[static_cast<std::size_t>(idx)] =
              layout.nodes[static_cast<std::size_t>(firstIdx)];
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
    (void)m_dependencies.runtimeState.saveLastWindowTabs(saved);
  }

  bool SessionController::handleWindowCloseRequest() {
    using filemanager::DialogChoiceStyle;
    if (!m_dependencies.windowOpen)
      return false;
    if (m_dependencies.modalDialog.isOpen())
      return false;
    if (m_dependencies.tabs.count() > 1 && m_dependencies.settings.confirmCloseMultipleTabs()) {
      const auto activeId = m_dependencies.tabs.activeTabId();
      m_dependencies.modalDialog.showDialog(
          "Close window?",
          "This window has multiple tabs.",
          {{"Cancel", 0, DialogChoiceStyle::Cancel},
           {"Close current tab", 1, DialogChoiceStyle::Normal},
           {"Close entire window", 2, DialogChoiceStyle::Primary}},
          [this, activeId](int choice) {
            if (choice == 1)
              (void)m_dependencies.closeTab(activeId);
            else if (choice == 2 && confirmCloseWithOperations())
              performWindowClose();
          },
          m_dependencies.window.surface()
      );
      return false;
    }
    return confirmCloseWithOperations();
  }

  bool SessionController::confirmCloseWithOperations() {
    using filemanager::DialogChoiceStyle;
    if (!m_dependencies.operations.active()
        || !m_dependencies.settings.confirmCloseActiveOperations())
      return true;
    m_dependencies.modalDialog.showDialog(
        "File operations are active",
        "Choose what to do with the running operations.",
        {{"Keep window open", 0, DialogChoiceStyle::Cancel},
         {"Continue in background", 1, DialogChoiceStyle::Normal},
         {"Cancel operations and close", 2, DialogChoiceStyle::Destructive}},
        [this](int choice) {
          if (choice == 0)
            return;
          if (choice == 2) {
            for (const auto& operation : m_dependencies.operations.operations())
              if (!operation.finished)
                m_dependencies.operations.cancel(operation.id);
          }
          performWindowClose();
        },
        m_dependencies.window.surface()
    );
    return false;
  }

  void SessionController::performWindowClose() {
    if (!m_dependencies.window.surface() || !m_dependencies.windowOpen)
      return;
    m_dependencies.window.surface()->setCloseRequestCallback({});
    ToplevelSurface::handleToplevelClose(m_dependencies.window.surface(), nullptr);
    m_dependencies.syncProgressWindow();
  }

  void SessionController::launchNewWindow(const std::filesystem::path& path) {
    std::error_code pathError;
    const auto executable = std::filesystem::read_symlink("/proc/self/exe", pathError);
    if (pathError) {
      if (m_dependencies.setStatus)
        m_dependencies.setStatus("Could not locate the Files executable");
      return;
    }
    const std::string executableText = executable.string();
    const std::string pathText = path.string();
    gchar* argv[] = {
        const_cast<gchar*>(executableText.c_str()),
        const_cast<gchar*>("--new-window"),
        const_cast<gchar*>(pathText.c_str()),
        nullptr
    };
    GError* spawnError = nullptr;
    const bool launched = g_spawn_async(
        nullptr,
        argv,
        nullptr,
        G_SPAWN_SEARCH_PATH,
        nullptr,
        nullptr,
        nullptr,
        &spawnError
    );
    if (!launched) {
      if (m_dependencies.setStatus) {
        m_dependencies.setStatus(
            spawnError ? std::string("Could not open new window: ") + spawnError->message
                       : "Could not open new window"
        );
      }
    }
    g_clear_error(&spawnError);
  }

  void SessionController::requestQuit(ToplevelSurface* parent) {
    const auto pendingClipboard = m_dependencies.pendingClipboardReads
        ? m_dependencies.pendingClipboardReads()
        : std::size_t{0};
    if (!m_dependencies.operations.active()) {
      m_dependencies.quitting = true;
      if (m_dependencies.window.surface() && m_dependencies.windowOpen)
        performWindowClose();
      if (pendingClipboard == 0)
        m_dependencies.running = false;
      return;
    }
    const auto activeCount =
        std::ranges::count_if(m_dependencies.operations.operations(), [](const auto& operation) {
          return !operation.finished;
        });
    m_dependencies.modalDialog.showDialog(
        "Quit Nythera Files?",
        "Quitting will stop "
            + std::to_string(activeCount)
            + (activeCount == 1
                   ? " active file operation. Incomplete staged copies will be removed."
                   : " active file operations. Incomplete staged copies will be removed."),
        {{"Cancel", 0, DialogChoiceStyle::Cancel}, {"Quit", 1, DialogChoiceStyle::Destructive}},
        [this](int choice) {
          if (choice != 1)
            return;
          for (const auto& operation : m_dependencies.operations.operations())
            if (!operation.finished)
              m_dependencies.operations.cancel(operation.id);
          m_dependencies.quitting = true;
          if (m_dependencies.window.surface() && m_dependencies.windowOpen)
            performWindowClose();
          const auto clipboardReads = m_dependencies.pendingClipboardReads
              ? m_dependencies.pendingClipboardReads()
              : std::size_t{0};
          if (!m_dependencies.operations.active() && clipboardReads == 0)
            m_dependencies.running = false;
        },
        parent
    );
  }

} // namespace filemanager

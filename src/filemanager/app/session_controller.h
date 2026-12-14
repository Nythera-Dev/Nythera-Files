#pragma once
#include "core/timer_manager.h"
#include "filemanager/app/file_manager_bus.h"
#include "filemanager/app/instance_coordinator.h"
#include "filemanager/workspace/tab_id.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

class FileOperationManager;
class ToplevelSurface;
class WaylandConnection;

namespace filemanager {
  class BrowserTab;
  class FileManagerSettings;
  class FilesRuntimeState;
  class RecentActivityStore;
  class TabManager;
  class WorkspaceController;
  class ViewPreferencesController;
  class NavigationController;
  class MainWindowController;
  class ModalDialogHost;

  class SessionController {
  public:
    struct Dependencies {
      FileManagerSettings& settings;
      FilesRuntimeState& runtimeState;
      RecentActivityStore& recentActivity;
      TabManager& tabs;
      WorkspaceController& workspace;
      ViewPreferencesController& viewPreferences;
      NavigationController& navigation;
      MainWindowController& window;
      WaylandConnection& wayland;
      ModalDialogHost& modalDialog;
      FileOperationManager& operations;
      const bool& windowOpen;
      bool& quitting;
      bool& running;
      std::weak_ptr<bool> alive;
      std::optional<std::filesystem::path> explicitPath;
      bool fileManagerActivation = false;
      std::function<TabId(const std::filesystem::path&, bool)> openFolderInNewTab;
      std::function<bool(TabId)> closeTab;
      std::function<void()> syncProgressWindow;
      std::function<std::size_t()> pendingClipboardReads;
      std::function<void(std::string)> setStatus;
    };

    explicit SessionController(Dependencies dependencies)
        : m_dependencies(std::move(dependencies)) {}

    [[nodiscard]] static std::filesystem::path resolveStartupLocationPath(
        const FileManagerSettings& settings,
        const FilesRuntimeState& runtimeState
    );
    [[nodiscard]] static std::filesystem::path initialWindowLocation(
        const std::optional<std::filesystem::path>& explicitPath,
        const FileManagerSettings& settings,
        const FilesRuntimeState& runtimeState
    );
    [[nodiscard]] static std::filesystem::path defaultTabPath();
    [[nodiscard]] std::filesystem::path resolveNewTabPath() const;
    [[nodiscard]] std::optional<std::size_t> newTabInsertIndex() const;
    void start();
    void stop();
    InstanceCoordinator& instanceCoordinator() { return m_instanceCoordinator; }
    void restoreWindowTabs();
    bool openExternalPaths(bool reveal, const std::vector<std::filesystem::path>& paths);
    void recordLocationVisit(BrowserTab& tab);
    void recordFileOpen(const std::filesystem::path& path);
    void saveWindowSessionState();
    [[nodiscard]] bool handleWindowCloseRequest();
    void performWindowClose();
    void launchNewWindow(const std::filesystem::path& path);
    void requestQuit(ToplevelSurface* parent = nullptr);

  private:
    void startInstanceCoordinator();
    void startFileManagerBus();
    void activateWindow(std::string_view activationToken);
    [[nodiscard]] bool confirmCloseWithOperations();
    Dependencies m_dependencies;
    InstanceCoordinator m_instanceCoordinator;
    FileManagerBus m_fileManagerBus;
    Timer m_instanceRetryTimer;
    std::optional<std::pair<TabId, std::filesystem::path>> m_lastRecordedLocation;
  };
} // namespace filemanager

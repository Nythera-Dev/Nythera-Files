#pragma once

#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/workspace/tab_manager.h"
#include "filemanager/workspace/workspace_controller.h"

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

class Button;
class InputDispatcher;

namespace filemanager {

  class ViewPreferencesController {
  public:
    struct Callbacks {
      std::function<void(const std::filesystem::path&, bool, std::string_view)> navigate;
      std::function<void()> cancelFileGesture;
      std::function<void(bool)> restoreSelection;
      std::function<void()> updateNavigation;
      std::function<void()> requestLayout;
      std::function<void(std::string)> setStatus;
      std::function<void()> preferencesReloaded;
      std::function<bool()> windowOpen;
    };

    ViewPreferencesController(
        TabManager& tabs,
        WorkspaceController& workspace,
        FileManagerSettings& settings,
        FilesRuntimeState& runtimeState,
        InputDispatcher& dispatcher,
        std::array<Button*, 3>& viewButtons,
        std::weak_ptr<bool> alive,
        Callbacks callbacks
    );

    [[nodiscard]] static TabViewState directoryViewForPath(
        const FileManagerSettings& settings,
        const FilesRuntimeState& runtimeState,
        const std::filesystem::path& path
    );
    [[nodiscard]] TabViewState directoryViewForPath(const std::filesystem::path& path) const;
    [[nodiscard]] bool hasSavedDirectoryViewMode(const std::filesystem::path& path) const;

    void initialize();
    void onAnyViewLocationChanged(BrowserTab& tab);
    void applyFileViewPreferences(const toml::table& previous, bool resetActiveFolder = false);
    void persistFileViewState();
    void persistFileViewStateForTab(BrowserTab& tab, FileListHeaderController& header);
    void saveCurrentFolderView(bool reset);

    void setGridMode(bool gridMode);
    void setViewMode(BrowseViewMode mode);
    void syncViewSelector();
    void selectColumnEntryNow(
        std::size_t slot,
        const std::filesystem::path& directory,
        const std::filesystem::path& entry
    );
    void selectColumnEntry(
        std::size_t slot,
        const std::filesystem::path& directory,
        const std::filesystem::path& entry
    );
    void adjustViewScale(float value);
    void loadSearchView();
    void applyActiveView();
    void applyViewScale();
    void setSortField(FileDialogSortField field);
    void toggleSortOrder();
    void syncSortControls();
    void sortEntries();

  private:
    [[nodiscard]] static toml::table rememberedFolderView(
        const FileManagerSettings& settings,
        const FilesRuntimeState& runtimeState,
        const std::filesystem::path& path
    );

    TabManager& m_tabs;
    WorkspaceController& m_workspace;
    FileManagerSettings& m_settings;
    FilesRuntimeState& m_runtimeState;
    InputDispatcher& m_dispatcher;
    std::array<Button*, 3>& m_viewButtons;
    std::weak_ptr<bool> m_alive;
    Callbacks m_callbacks;
    TabId m_preserveColumnModeTabId = kInvalidTabId;
  };

} // namespace filemanager

#pragma once

#include "filemanager/config/file_manager_settings.h"
#include "filemanager/search/search_bar_controller.h"
#include "filemanager/search/search_history_store.h"
#include "filemanager/search/search_thumbnails.h"
#include "filemanager/workspace/tab_manager.h"
#include "filemanager/workspace/workspace_controller.h"

#include <functional>
#include <optional>
#include <string>
#include <utility>

class FileManagerTestAccess;
class Node;
class Renderer;
class ThumbnailService;
class ToplevelSurface;

namespace filemanager {

  /// Owns search activation, query and scope lifecycle, selection reset policy,
  /// and orchestration of visible search thumbnails.
  class SearchController {
  public:
    struct Callbacks {
      std::function<void(std::string)> onStatus;
      std::function<void()> onUpdateStatusBar;
      std::function<void()> onPreferencesReloaded;
      std::function<ToplevelSurface*()> mainSurface;
      std::function<void()> onCancelEditModes;
      std::function<void()> onLoadSearchView;
      std::function<void()> onResetApplicationSelection;
      std::function<void()> onMakeRenderContextCurrent;
    };

    SearchController(
        FileManagerSettings& settings, SearchHistoryStore& searchHistory, TabManager& tabs,
        WorkspaceController& workspace, SearchBarController& searchBar, ThumbnailService& thumbnailService,
        std::function<void()> requestThumbnailUpdate, Callbacks callbacks
    );

    void refreshSearchQuery(std::string query);
    void focusSearch();
    void toggleSearch();
    void closeSearch();
    void resetSearchSelection();
    void configureSearchBackend(DirectorySession& session);
    void applyPreferences(const toml::table& previous);
    void toggleSearchOption(bool SearchOptions::* option);
    void selectSearchScope(SearchSelection selection);
    [[nodiscard]] std::pair<SearchSelection, std::optional<CustomSearch>> defaultSearchSelection() const;
    void refreshSearchSettings(const SearchSettings& previous);
    void selectSearchMode(SearchMode mode);
    void updateSearchThumbnails(Renderer& renderer);
    void updateSearchFolderCounts();
    void releaseSearchThumbnails();
    void clearThumbnails() { m_searchThumbnails.clear(); }

  private:
    friend class ::FileManagerTestAccess;

    FileManagerSettings& m_settings;
    SearchHistoryStore& m_searchHistory;
    TabManager& m_tabs;
    WorkspaceController& m_workspace;
    SearchBarController& m_searchBar;
    SearchThumbnails m_searchThumbnails;
    Callbacks m_callbacks;
  };

} // namespace filemanager

#include "filemanager/search/search_controller.h"

#include "core/files/directory_scanner.h"
#include "filemanager/search/fzf_search.h"
#include "filemanager/search/search_filters.h"
#include "filemanager/views/view_columns.h"
#include "render/scene/node.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/dialogs/file_entry_row.h"
#include "ui/dialogs/file_entry_tile.h"
#include "wayland/toplevel_surface.h"

#include <algorithm>
#include <ranges>

namespace filemanager {

  SearchController::SearchController(
      FileManagerSettings& settings,
      SearchHistoryStore& searchHistory,
      TabManager& tabs,
      WorkspaceController& workspace,
      SearchBarController& searchBar,
      ThumbnailService& thumbnailService,
      std::function<void()> requestThumbnailUpdate,
      Callbacks callbacks
  )
      : m_settings(settings),
        m_searchHistory(searchHistory),
        m_tabs(tabs),
        m_workspace(workspace),
        m_searchBar(searchBar),
        m_searchThumbnails(thumbnailService, std::move(requestThumbnailUpdate)),
        m_callbacks(std::move(callbacks)) {}

  void SearchController::refreshSearchQuery(std::string query) {
    auto& tab = m_tabs.activeTab();
    auto& session = tab.session;
    if (!session.searchOpen())
      return;
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    const bool willSearch =
        !query.empty() || resolveSearchFilters(session.searchFilters(), now).active();
    if (!session.search().active() && willSearch) {
      tab.saveBrowsingSelection();
      tab.searchScrollState = {};
    }
    if (session.search().active() || willSearch)
      resetSearchSelection();
    session.setSearchQuery(std::move(query));
    if (m_callbacks.onUpdateStatusBar)
      m_callbacks.onUpdateStatusBar();
  }

  std::pair<SearchSelection, std::optional<CustomSearch>>
  SearchController::defaultSearchSelection() const {
    const auto scope = m_settings.searchDefaultScope();
    const auto includeSystem = m_settings.searchGlobalIncludeSystem();
    if (scope == SearchScope::Custom) {
      const auto name = m_settings.searchDefaultCustomScope();
      const auto& profiles = m_settings.searchSettings().profiles;
      if (const auto found = std::ranges::find(profiles, name, &CustomSearch::name);
          found != profiles.end())
        return {SearchSelection{.scope = SearchScope::Custom, .profile = found->name}, *found};
      return {SearchSelection{.scope = SearchScope::Recursive}, std::nullopt};
    }
    const bool drive = scope == SearchScope::Local || scope == SearchScope::All;
    return {SearchSelection{.scope = scope, .includeSystem = drive && includeSystem}, std::nullopt};
  }

  void SearchController::focusSearch() {
    auto& tab = m_tabs.activeTab();
    auto& session = tab.session;
    if (tab.administratorBrowsing || !session.canSearch()) {
      if (m_callbacks.onStatus)
        m_callbacks.onStatus("Search is available in regular folders");
      return;
    }
    if (m_callbacks.onCancelEditModes)
      m_callbacks.onCancelEditModes();
    if (!session.searchOpen()) {
      m_searchBar.refreshContentBackends();
      if (m_callbacks.onLoadSearchView)
        m_callbacks.onLoadSearchView();
      configureSearchBackend(session);
      const auto& settings = m_settings.searchSettings();
      const auto [selection, profile] = defaultSearchSelection();
      session.configureSearchScope(
          selection,
          profile,
          settings.exclusions,
          settings.standardOptions,
          m_settings.globalSearchPolicy()
      );
    }
    session.openSearch();
    m_searchBar.syncUi();
    m_searchBar.focusInput();
    if (m_callbacks.mainSurface) {
      if (auto* surface = m_callbacks.mainSurface())
        surface->requestLayout();
    }
  }

  void SearchController::toggleSearch() {
    if (m_tabs.activeTab().session.searchOpen())
      closeSearch();
    else
      focusSearch();
  }

  void SearchController::closeSearch() {
    auto& tab = m_tabs.activeTab();
    auto& session = tab.session;
    if (!session.searchOpen())
      return;
    if (session.search().active()) {
      if (m_settings.searchHistoryEnabled() && !tab.administratorBrowsing) {
        const auto& query = session.search().query();
        if (!query.empty()) {
          m_searchHistory.setRetention(m_settings.searchHistoryRetention());
          (void)m_searchHistory.update([&](auto& store) { return store.recordQuery(query); });
        }
      }
      resetSearchSelection();
    }
    session.closeSearch();
    if (m_callbacks.onUpdateStatusBar)
      m_callbacks.onUpdateStatusBar();
  }

  void SearchController::resetSearchSelection() {
    m_searchThumbnails.clear();
    if (m_callbacks.onResetApplicationSelection)
      m_callbacks.onResetApplicationSelection();

    auto& tab = m_tabs.activeTab();
    tab.clearSelection();
    tab.cancelSelectionInfoQuery();
    if (auto* grid = m_workspace.activeGrid(); grid && tab.session.search().active())
      grid->scrollView().requestScrollToOffset(0.0F);
  }

  void SearchController::configureSearchBackend(DirectorySession& session) {
    const auto settings = m_settings.preferences()["files"];
    session.configureSearchBackend(
        settings["fzf_search"].value_or(true) ? findFzf() : std::string{},
        searchModeFromConfig(settings["search_default_mode"].value_or(std::string_view{}))
    );
  }

  void SearchController::applyPreferences(const toml::table& previous) {
    const auto& current = m_settings.preferences();
    const auto changed = [&](std::string_view key) {
      return previous["files"][key] != current["files"][key];
    };
    if (changed("fzf_search") || changed("search_default_mode")) {
      for (const auto& tab : m_tabs.tabs()) {
        if (tab->session.searchOpen())
          configureSearchBackend(tab->session);
      }
      m_searchBar.syncUi();
    }
    if (changed("search_default_scope") || changed("search_default_custom_scope")) {
      const auto& searchSettings = m_settings.searchSettings();
      const auto [selection, profile] = defaultSearchSelection();
      for (const auto& tab : m_tabs.tabs()) {
        if (tab->session.searchOpen() && !tab->session.search().active()) {
          tab->session.configureSearchScope(
              selection,
              profile,
              searchSettings.exclusions,
              searchSettings.standardOptions,
              m_settings.globalSearchPolicy()
          );
        }
      }
      m_searchBar.syncUi();
    }
    if (changed("search_global_include_system")
        || changed("search_global_include_internal")
        || changed("search_global_include_removable")
        || changed("search_global_include_network")) {
      const auto& searchSettings = m_settings.searchSettings();
      const auto policy = m_settings.globalSearchPolicy();
      for (const auto& tab : m_tabs.tabs()) {
        if (!tab->session.searchOpen())
          continue;
        auto selection = tab->session.searchSelection();
        if (changed("search_global_include_system") && !selection.includeSystemExplicit)
          selection.includeSystem = policy.includeSystem;
        std::optional<CustomSearch> profile;
        if (selection.scope == SearchScope::Custom) {
          const auto found =
              std::ranges::find(searchSettings.profiles, selection.profile, &CustomSearch::name);
          if (found != searchSettings.profiles.end())
            profile = *found;
        }
        tab->session.configureSearchScope(
            std::move(selection),
            std::move(profile),
            searchSettings.exclusions,
            searchSettings.standardOptions,
            policy
        );
      }
      m_searchBar.syncUi();
    }
    if (changed("search_thumbnail_policy")) {
      clearThumbnails();
      if (auto* grid = m_workspace.activeGrid())
        grid->notifyDataChanged();
      if (m_callbacks.mainSurface) {
        if (auto* surface = m_callbacks.mainSurface())
          surface->requestLayout();
      }
    }
    if (changed("search_history_enabled"))
      m_searchBar.syncUi();
    if (changed("search_history_retention"))
      m_searchHistory.setRetention(m_settings.searchHistoryRetention());
  }

  void SearchController::selectSearchMode(SearchMode mode) {
    auto& session = m_tabs.activeTab().session;
    if (!session.searchOpen() || !session.fzfSearchActive())
      return;
    if (session.search().active() && !manualSearchMode(session.search().query()))
      resetSearchSelection();
    session.setSearchMode(mode);
    m_searchBar.syncUi();
  }

  void SearchController::toggleSearchOption(bool SearchOptions::* option) {
    const auto& selection = m_tabs.activeTab().session.searchSelection();
    const auto& settings = m_settings.searchSettings();
    bool saved = false;
    if (selection.scope == SearchScope::Custom) {
      const auto found =
          std::ranges::find(settings.profiles, selection.profile, &CustomSearch::name);
      if (found != settings.profiles.end()) {
        auto replacement = *found;
        replacement.options.*option = !(replacement.options.*option);
        saved = m_settings.editCustomSearch(*found, replacement);
      }
    } else {
      auto options = settings.standardOptions;
      options.*option = !(options.*option);
      saved = m_settings.saveStandardSearchOptions(options);
    }
    if (!saved && m_callbacks.onStatus)
      m_callbacks.onStatus("Could not save search options");
  }

  void SearchController::selectSearchScope(SearchSelection selection) {
    auto& session = m_tabs.activeTab().session;
    if (!session.searchOpen() || session.searchSelection() == selection)
      return;
    const auto& settings = m_settings.searchSettings();
    const auto found = std::ranges::find(settings.profiles, selection.profile, &CustomSearch::name);
    auto profile =
        found == settings.profiles.end() ? std::nullopt : std::optional<CustomSearch>(*found);
    if (selection.scope == SearchScope::Custom && !profile)
      return;
    if (session.search().active())
      resetSearchSelection();
    session.configureSearchScope(
        std::move(selection),
        std::move(profile),
        settings.exclusions,
        settings.standardOptions,
        m_settings.globalSearchPolicy()
    );
    m_searchBar.syncUi();
  }

  void SearchController::refreshSearchSettings(const SearchSettings& previous) {
    if (m_callbacks.onPreferencesReloaded)
      m_callbacks.onPreferencesReloaded();
    const auto& settings = m_settings.searchSettings();
    const auto globalPolicy = m_settings.globalSearchPolicy();
    const bool exclusionsChanged = previous.exclusions != settings.exclusions;
    const bool standardChanged = previous.standardOptions != settings.standardOptions;
    const auto findIn = [](const SearchSettings& source, std::string_view name) {
      const auto it = std::ranges::find(source.profiles, name, &CustomSearch::name);
      return it == source.profiles.end() ? std::nullopt : std::optional<CustomSearch>(*it);
    };
    for (const auto& tab : m_tabs.tabs()) {
      auto& session = tab->session;
      if (!session.searchOpen())
        continue;
      auto selection = session.searchSelection();
      std::optional<CustomSearch> profile;
      bool profileChanged = false;
      if (selection.scope == SearchScope::Custom) {
        profile = findIn(settings, selection.profile);
        profileChanged = profile != findIn(previous, selection.profile);
        if (!profile) {
          auto [fallbackSelection, fallbackProfile] = defaultSearchSelection();
          selection = std::move(fallbackSelection);
          profile = std::move(fallbackProfile);
        }
      }
      const bool restart = exclusionsChanged || profileChanged || (!profile && standardChanged);
      if (restart || standardChanged) {
        if (restart && tab->id == m_tabs.activeTabId() && session.search().active())
          resetSearchSelection();
        session.configureSearchScope(
            std::move(selection),
            std::move(profile),
            settings.exclusions,
            settings.standardOptions,
            globalPolicy
        );
      }
    }
    m_searchBar.syncUi();
  }

  void SearchController::updateSearchFolderCounts() {
    auto& session = m_tabs.activeTab().session;
    if (!m_workspace.activeGrid() || !session.search().active())
      return;
    std::unordered_map<std::string, std::size_t> visible;
    const auto& header = m_workspace.activeListHeader();
    if (!header.gridMode()
        && header.columnLayout()
               .visible[filemanager::viewColumnIndex(filemanager::ViewColumn::Size)]) {
      const auto& entries = session.entries();
      m_workspace.activeGrid()->visitVisibleTiles([&](Node&, std::size_t index) {
        if (index < entries.size() && entries[index].isDir)
          visible.emplace(entries[index].absPath.string(), index);
      });
    }
    session.updateVisibleSearchFolders(std::move(visible));
  }

  void SearchController::updateSearchThumbnails(Renderer& renderer) {
    auto* grid = m_workspace.activeGrid();
    if (!grid
        || m_tabs.activeTab().hasActiveAdminSession()
        || !m_tabs.activeTab().capabilities().canGenerateThumbnails) {
      m_searchThumbnails.clear();
      m_searchThumbnails.releaseRetired();
      return;
    }

    const auto& entries = m_tabs.activeTab().session.entries();
    const bool gridMode = m_workspace.activeListHeader().gridMode();
    std::vector<std::string> eligiblePaths;
    grid->visitVisibleTiles([&](Node&, std::size_t index) {
      if (index < entries.size() && SearchThumbnails::eligible(entries[index]))
        eligiblePaths.push_back(entries[index].absPath.string());
    });
    m_searchThumbnails.updateVisible(
        eligiblePaths,
        gridMode ? ThumbnailService::kDefaultTargetPx : 64,
        m_settings.searchThumbnailPolicy()
    );
    grid->visitVisibleTiles([&](Node& tile, std::size_t index) {
      const auto handle = index < entries.size()
          ? m_searchThumbnails.peek(entries[index].absPath.string())
          : TextureHandle{};
      if (gridMode)
        static_cast<FileEntryTile&>(tile).showThumbnail(renderer, handle);
      else
        static_cast<FileEntryRow&>(tile).showThumbnail(renderer, handle);
    });
  }

  void SearchController::releaseSearchThumbnails() {
    m_searchThumbnails.clear();
    if (m_callbacks.onMakeRenderContextCurrent)
      m_callbacks.onMakeRenderContextCurrent();
    m_searchThumbnails.releaseRetired();
  }

} // namespace filemanager

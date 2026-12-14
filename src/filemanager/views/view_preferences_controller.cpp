#include "filemanager/views/view_preferences_controller.h"

#include "core/deferred_call.h"
#include "filemanager/navigation/location_path.h"
#include "ui/controls/button.h"
#include "ui/controls/virtual_grid_view.h"
#include "wayland/wayland_seat.h"

#include <algorithm>
#include <system_error>
#include <utility>

namespace filemanager {

  namespace {

    bool isSpecialLocation(const std::filesystem::path& path) {
      return path.empty()
          || isTrashTabPath(path)
          || isRecentTabPath(path)
          || isNetworkTabPath(path);
    }

  } // namespace

  ViewPreferencesController::ViewPreferencesController(
      TabManager& tabs,
      WorkspaceController& workspace,
      FileManagerSettings& settings,
      FilesRuntimeState& runtimeState,
      InputDispatcher& dispatcher,
      std::array<Button*, 3>& viewButtons,
      std::weak_ptr<bool> alive,
      Callbacks callbacks
  )
      : m_tabs(tabs),
        m_workspace(workspace),
        m_settings(settings),
        m_runtimeState(runtimeState),
        m_dispatcher(dispatcher),
        m_viewButtons(viewButtons),
        m_alive(std::move(alive)),
        m_callbacks(std::move(callbacks)) {}

  toml::table ViewPreferencesController::rememberedFolderView(
      const FileManagerSettings& settings,
      const FilesRuntimeState& runtimeState,
      const std::filesystem::path& path
  ) {
    return settings.autoSaveFolderView() ? runtimeState.loadFolderView(path) : toml::table{};
  }

  TabViewState ViewPreferencesController::directoryViewForPath(
      const FileManagerSettings& settings,
      const FilesRuntimeState& runtimeState,
      const std::filesystem::path& path
  ) {
    if (isSpecialLocation(path))
      return settings.loadDirectoryView();
    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error);
    const auto directory = error ? path : absolute;
    return FileManagerSettings::resolveDirectoryView(
        settings.preferences(),
        directory,
        rememberedFolderView(settings, runtimeState, directory)
    );
  }

  TabViewState
  ViewPreferencesController::directoryViewForPath(const std::filesystem::path& path) const {
    return directoryViewForPath(m_settings, m_runtimeState, path);
  }

  bool
  ViewPreferencesController::hasSavedDirectoryViewMode(const std::filesystem::path& path) const {
    if (isSpecialLocation(path))
      return false;
    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error);
    const auto directory = error ? path : absolute;
    return FileManagerSettings::hasSavedDirectoryViewMode(
        m_settings.preferences(),
        directory,
        rememberedFolderView(m_settings, m_runtimeState, directory)
    );
  }

  void ViewPreferencesController::initialize() {
    auto& header = m_workspace.activeListHeader();
    header.loadInitialState();
    header.applyTabViewState(m_tabs.activeTab().viewState);
  }

  void ViewPreferencesController::onAnyViewLocationChanged(BrowserTab& tab) {
    const bool wasColumnMode = tab.viewState.columnMode;
    const bool keepColumn = m_preserveColumnModeTabId == tab.id;
    const auto viewDirectory = tab.viewDirectory();
    const bool isDirectory = !isSpecialLocation(viewDirectory);
    tab.viewState = directoryViewForPath(viewDirectory);
    if (isDirectory && (keepColumn || (wasColumnMode && !hasSavedDirectoryViewMode(viewDirectory))))
      tab.viewState.setMode(BrowseViewMode::Column);
    tab.applyBrowsingViewOptions();
    if (tab.id != m_tabs.activeTabId())
      m_workspace.applyBoundView(tab.id);
  }

  void ViewPreferencesController::applyFileViewPreferences(
      const toml::table& previous,
      bool resetActiveFolder
  ) {
    const auto& current = m_settings.preferences();
    const auto changed = [&](std::string_view key) {
      return previous["files"][key] != current["files"][key];
    };

    bool directoryChanged = changed("view_mode")
        || changed("grid_view")
        || changed("view_scale")
        || changed("folder_views")
        || changed("auto_save_folder_view");
    visitDirectoryViewFields([&](auto key, auto) { directoryChanged |= changed(key); });
    bool searchChanged = changed("search_view_scale");
    visitSearchViewFields([&](auto key, auto) {
      searchChanged |= changed(FileManagerSettings::searchViewKey(key).back());
    });
    const bool searchColumns = changed("search_column_widths") || changed("search_column_layout");
    const bool searchGrid = changed("search_grid_view");
    const bool searchScale = changed("search_view_scale")
        || changed("search_list_view_scale")
        || changed("search_grid_view_scale");
    const bool searchSortField = changed("search_sort_field");
    const bool searchSortOrder = changed("search_sort_descending");
    const bool searchFoldersFirst = changed("search_folders_first");
    const bool searchHiddenLast = changed("search_hidden_last");
    const bool searchPadding = changed("search_list_side_padding");
    if (!(resetActiveFolder || directoryChanged || searchChanged))
      return;

    const auto search = m_settings.loadSearchView();
    auto& activeTab = m_tabs.activeTab();
    bool updateActiveView = false;
    bool activeVisibilityChanged = false;
    bool activeSortingChanged = false;
    const auto resetPath = resetActiveFolder ? activeTab.viewDirectory() : std::filesystem::path{};
    for (const auto& tabOwner : m_tabs.tabs()) {
      auto& tab = *tabOwner;
      auto& searchState = tab.searchViewState;
      const bool searching = tab.session.search().active();
      const bool active = &tab == &activeTab;
      const auto searchBefore = searchState;
      if (searchChanged) {
        if (searchGrid)
          searchState.gridMode = search.gridMode;
        if (searchScale) {
          searchState.viewScale = search.viewScale;
          searchState.gridScale = search.gridScale;
        }
        if (searchSortField)
          searchState.sortField = search.sortField;
        if (searchSortOrder)
          searchState.sortOrder = search.sortOrder;
        if (searchFoldersFirst)
          searchState.foldersFirst = search.foldersFirst;
        if (searchHiddenLast)
          searchState.hiddenLast = search.hiddenLast;
        if (searchColumns) {
          searchState.columns = search.columns;
          searchState.widths = search.widths;
        }
        if (searchPadding)
          searchState.sidePadding = search.sidePadding;
      }
      if (searching && (searchFoldersFirst || searchHiddenLast))
        tab.applySearchViewOptions();
      const auto before = tab.viewState;
      auto& state = tab.viewState;
      if (!resetPath.empty() && tab.viewDirectory() == resetPath) {
        state = directoryViewForPath(tab.viewDirectory());
      } else if (directoryChanged) {
        const auto path = tab.viewDirectory();
        const auto remembered = m_runtimeState.loadFolderView(path);
        const auto oldDefaults = FileManagerSettings::resolveDirectoryView(
            previous,
            path,
            previous["files"]["auto_save_folder_view"].value_or(true) ? remembered : toml::table{}
        );
        const auto newDefaults = FileManagerSettings::resolveDirectoryView(
            current,
            path,
            m_settings.autoSaveFolderView() ? remembered : toml::table{}
        );
        const auto oldExplicit = FileManagerSettings::resolveDirectoryView(previous, path);
        const auto newExplicit = FileManagerSettings::resolveDirectoryView(current, path);
        if (oldDefaults.mode() != newDefaults.mode() || oldExplicit.mode() != newExplicit.mode())
          state.setMode(newDefaults.mode());
        visitDirectoryViewFields([&](auto, auto member) {
          // Apply changed defaults field by field, even while other fields have temporary edits.
          if (!sameViewField(oldDefaults.*member, newDefaults.*member)
              || !sameViewField(oldExplicit.*member, newExplicit.*member))
            state.*member = newDefaults.*member;
        });
      }

      const bool visibilityChanged = !searching && before.showHidden != state.showHidden;
      const bool sortingChanged = !searching
          && (before.sortField != state.sortField
              || before.sortOrder != state.sortOrder
              || before.foldersFirst != state.foldersFirst
              || before.hiddenLast != state.hiddenLast);
      if (!searching && state.mode() != BrowseViewMode::List && before.mode() != state.mode())
        tab.session.clearFolderCounts();
      if (!searching)
        tab.applyBrowsingViewOptions();
      if (!active && (visibilityChanged || sortingChanged))
        tab.needsRefresh = true;

      const bool searchSortChanged =
          searchSortField || searchSortOrder || searchFoldersFirst || searchHiddenLast;
      if (active) {
        updateActiveView = searching ? searchBefore != searchState : before != state;
        activeVisibilityChanged = visibilityChanged;
        activeSortingChanged = sortingChanged || (searching && searchSortChanged);
      } else {
        if (searching && searchSortChanged)
          tab.session.sortEntries();
        if (auto* paneGrid = m_workspace.gridForPane(tab.id)) {
          if (searching ? (searchBefore != searchState) : (before != state))
            m_workspace.applyBoundView(tab.id);
          if (visibilityChanged) {
            tab.needsRefresh = false;
            tab.session.refreshPreservingSelection(false);
          } else if (sortingChanged || (searching && searchSortChanged)) {
            tab.needsRefresh = false;
            tab.session.sortEntries(true);
            paneGrid->notifyDataChanged();
          }
        }
      }
    }
    if (searchColumns && activeTab.session.search().active())
      m_workspace.reloadColumnPreferences();
    if (updateActiveView)
      applyActiveView();
    if (activeVisibilityChanged) {
      activeTab.session.refreshPreservingSelection();
    } else if (activeSortingChanged) {
      activeTab.session.sortEntries(true);
      if (auto* grid = m_workspace.activeGrid()) {
        grid->notifyDataChanged();
        m_callbacks.restoreSelection(false);
      }
    }
    if (updateActiveView || activeVisibilityChanged || activeSortingChanged)
      m_callbacks.updateNavigation();
  }

  void ViewPreferencesController::persistFileViewState() {
    persistFileViewStateForTab(m_tabs.activeTab(), m_workspace.activeListHeader());
  }

  void ViewPreferencesController::persistFileViewStateForTab(
      BrowserTab& tab,
      FileListHeaderController& header
  ) {
    auto& state = tab.displayedViewState();
    const auto previous = state;
    state.setMode(header.mode());
    state.showHidden = tab.session.showHidden();
    state.foldersFirst = tab.session.foldersFirst();
    state.hiddenLast = tab.session.hiddenLast();
    state.sortField = header.sortField();
    state.sortOrder = header.sortOrder();
    (state.gridMode ? state.gridScale : state.viewScale) = header.viewScale();
    state.columns = header.columnLayout();
    state.widths = header.preferredColumns();
    if (tab.session.search().active()) {
      if (!m_settings.saveSearchView(state, previous))
        m_callbacks.setStatus("Unable to save search view preferences");
      return;
    }

    if (previous == state || !m_settings.autoSaveFolderView() || tab.viewDirectory().empty())
      return;
    const auto path = tab.viewDirectory();
    if (!m_runtimeState
             .saveFolderView(path, FileManagerSettings::directoryViewPatch(state, previous))) {
      m_callbacks.setStatus("Unable to remember folder view");
      return;
    }
    const auto resolved = directoryViewForPath(path);
    for (const auto& otherOwner : m_tabs.tabs()) {
      auto& other = *otherOwner;
      if (&other == &tab || other.viewDirectory() != path)
        continue;
      const auto before = other.viewState;
      if (state.mode() != previous.mode())
        other.viewState.setMode(resolved.mode());
      visitDirectoryViewFields([&](auto, auto member) {
        if (!sameViewField(state.*member, previous.*member))
          other.viewState.*member = resolved.*member;
      });
      if (!other.session.search().active())
        other.applyBrowsingViewOptions();
      const bool visibilityChanged = before.showHidden != other.viewState.showHidden;
      const bool sortingChanged = before.sortField != other.viewState.sortField
          || before.sortOrder != other.viewState.sortOrder
          || before.foldersFirst != other.viewState.foldersFirst
          || before.hiddenLast != other.viewState.hiddenLast;
      other.needsRefresh |= visibilityChanged || sortingChanged;
      if (auto* paneGrid = m_workspace.gridForPane(other.id)) {
        if (before != other.viewState)
          m_workspace.applyBoundView(other.id);
        if (visibilityChanged && !other.session.search().active()) {
          other.needsRefresh = false;
          other.session.refreshPreservingSelection(false);
        } else if (sortingChanged && !other.session.search().active()) {
          other.needsRefresh = false;
          other.session.sortEntries(true);
          paneGrid->notifyDataChanged();
        }
      }
    }
  }

  void ViewPreferencesController::saveCurrentFolderView(bool reset) {
    auto& tab = m_tabs.activeTab();
    const auto path = tab.viewDirectory();
    if (path.empty() || tab.session.search().active())
      return;
    const auto preferences = m_settings.preferences();
    const auto id = FileManagerSettings::folderViewId(preferences, path);
    if (id.empty())
      return;
    const auto defaults = m_settings.loadDirectoryView(id);
    const bool ok = reset ? m_settings.resetFolderView(id)
                          : m_settings.saveDirectoryView(id, tab.viewState, defaults);
    if (!ok) {
      m_callbacks.setStatus(m_settings.lastSaveError());
      return;
    }
    if (reset && !m_runtimeState.resetFolderView(path)) {
      m_callbacks.setStatus("Unable to reset remembered folder view");
      return;
    }
    applyFileViewPreferences(preferences, reset);
    m_callbacks.preferencesReloaded();
    m_callbacks.setStatus(reset ? "Folder view reset" : "Folder view saved");
  }

  void ViewPreferencesController::setGridMode(bool gridMode) {
    setViewMode(gridMode ? BrowseViewMode::Grid : BrowseViewMode::List);
  }

  void ViewPreferencesController::setViewMode(BrowseViewMode mode) {
    if (m_tabs.activeTab().session.search().active() && mode == BrowseViewMode::Column)
      return;
    m_workspace.activeListHeader().setViewMode(mode);
    syncViewSelector();
  }

  void ViewPreferencesController::syncViewSelector() {
    constexpr std::array modes{BrowseViewMode::Grid, BrowseViewMode::List, BrowseViewMode::Column};
    for (std::size_t i = 0; i < modes.size(); ++i) {
      if (auto* button = m_viewButtons[i]) {
        button->setEnabled(
            modes[i] != BrowseViewMode::Column || !m_tabs.activeTab().session.search().active()
        );
        button->setSelected(m_workspace.activeListHeader().mode() == modes[i]);
      }
    }
  }

  void ViewPreferencesController::selectColumnEntryNow(
      std::size_t slot,
      const std::filesystem::path& directory,
      const std::filesystem::path& entry
  ) {
    auto* target = m_workspace.paneForSlot(slot);
    if (target == nullptr || !target->displayedViewState().columnMode)
      return;
    if (target->id != m_tabs.activeTab().id)
      (void)m_tabs.focusPane(target->id);
    m_preserveColumnModeTabId = m_tabs.activeTab().id;
    m_callbacks.navigate(directory, true, entry.filename().native());
    m_preserveColumnModeTabId = kInvalidTabId;
    auto& active = m_tabs.activeTab();
    active.selectSingle(entry);
    active.selectionPathToReveal = entry;
    m_callbacks.restoreSelection(false);
    if (auto* grid = m_workspace.activeGrid())
      m_dispatcher.setFocus(grid->focusArea());
  }

  void ViewPreferencesController::selectColumnEntry(
      std::size_t slot,
      const std::filesystem::path& directory,
      const std::filesystem::path& entry
  ) {
    const auto* pane = m_workspace.paneForSlot(slot);
    if (pane == nullptr)
      return;
    DeferredCall::callLater([this, alive = m_alive, slot, id = pane->id, directory, entry] {
      const auto locked = alive.lock();
      if (!locked || !*locked || !m_callbacks.windowOpen())
        return;
      auto* target = m_workspace.paneForSlot(slot);
      if (target == nullptr || target->id != id || !target->displayedViewState().columnMode)
        return;
      selectColumnEntryNow(slot, directory, entry);
    });
  }

  void ViewPreferencesController::adjustViewScale(float value) {
    m_workspace.activeListHeader().adjustViewScale(value);
  }

  void ViewPreferencesController::loadSearchView() {
    auto& tab = m_tabs.activeTab();
    tab.searchViewState = m_settings.loadSearchView();
    tab.searchScrollState = {};
  }

  void ViewPreferencesController::applyActiveView() {
    auto& tab = m_tabs.activeTab();
    const auto& state = tab.displayedViewState();
    const bool search = tab.session.search().active();
    auto& header = m_workspace.activeListHeader();
    const bool geometryChanged = header.mode() != state.mode()
        || header.viewScale() != state.scale()
        || header.searchView() != search;
    if (search)
      tab.applySearchViewOptions();
    else
      tab.applyBrowsingViewOptions();
    header.applyTabViewState(state, search);
    m_workspace.syncActiveNetworkMode();
    syncViewSelector();
    if (auto* grid = m_workspace.activeGrid()) {
      grid->bindScrollState(&tab.displayedScrollState());
      if (geometryChanged)
        applyViewScale();
    }
    if (tab.session.browsingNetwork())
      m_callbacks.requestLayout();
  }

  void ViewPreferencesController::applyViewScale() {
    if (!m_workspace.activeGrid())
      return;
    m_callbacks.cancelFileGesture();
    m_workspace.resetActiveGridGeometry();
    m_callbacks.restoreSelection(false);
    m_callbacks.requestLayout();
  }

  void ViewPreferencesController::setSortField(FileDialogSortField field) {
    m_workspace.activeListHeader().setSortField(field);
  }

  void ViewPreferencesController::toggleSortOrder() {
    m_workspace.activeListHeader().toggleSortOrder();
  }

  void ViewPreferencesController::syncSortControls() {
    m_workspace.activeListHeader().syncSortControls();
  }

  void ViewPreferencesController::sortEntries() { m_tabs.activeTab().session.sortEntries(); }

} // namespace filemanager

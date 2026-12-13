#include "filemanager/app/file_manager.h"

#include "app/timer_poll_source.h"
#include "core/deferred_call.h"
#include "core/files/display_text.h"
#include "core/files/resource_paths.h"
#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "core/input/keybind_matcher.h"
#include "core/log_file.h"
#include "core/text_clipboard.h"
#include "core/ui_phase.h"
#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/app/startup_path.h"
#include "filemanager/archive/file_archive_actions.h"
#include "filemanager/directory/file_sort.h"
#include "filemanager/directory/folder_size.h"
#include "filemanager/interaction/file_interaction.h"
#include "filemanager/menus/file_view_menu.h"
#include "filemanager/navigation/file_breadcrumbs.h"
#include "filemanager/network/network_device_interaction.h"
#include "filemanager/network/network_explorer_view.h"
#include "filemanager/operations/file_creation.h"
#include "filemanager/operations/job_view_reporter.h"
#include "filemanager/operations/permanent_delete_prompt.h"
#include "filemanager/properties/property_operations.h"
#include "filemanager/settings/inline_settings_hint.h"
#include "filemanager/transfer/file_transfer_payload.h"
#include "filemanager/ui/byte_size_format.h"
#include "filemanager/views/file_list_columns.h"
#include "filemanager/views/file_view_items.h"
#include "filemanager/views/file_view_zoom.h"
#include "filemanager/views/view_columns.h"
#include "filemanager/wastebin/wastebin_fallback.h"
#include "filemanager/wastebin/wastebin_operations.h"
#include "filemanager/window/files_window_chrome.h"
#include "filemanager/window/window_decorations.h"
#include "i18n/i18n_service.h"
#include "render/animation/motion_service.h"
#include "render/animation/surface_haze.h"
#include "render/core/renderer.h"
#include "render/render_target.h"
#include "render/scene/input_area.h"
#include "system/icon_resolver.h"
#include "theme/builtin_palettes.h"
#include "theme/fixed_palette.h"
#include "theme/fixed_palette_json.h"
#include "ui/builders.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/checkbox.h"
#include "ui/controls/flex.h"
#include "ui/controls/glyph.h"
#include "ui/controls/image.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/progress_bar.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/select_dropdown_popup.h"
#include "ui/controls/separator.h"
#include "ui/controls/spinner.h"
#include "ui/dialogs/file_entry_row.h"
#include "ui/dialogs/file_entry_tile.h"
#include "ui/dialogs/file_icon.h"
#include "ui/palette.h"
#include "ui/scroll_into_view.h"
#include "ui/style.h"
#include "ui/tooltip/tooltip_manager.h"
#include "util/string_utils.h"
#include "wayland/key_repeat_poll_source.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <clocale>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <format>
#include <future>
#include <iomanip>
#include <linux/input-event-codes.h>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>
#include <tuple>
#include <utility>
#include <wayland-client-protocol.h>
#include <xdg-shell-client-protocol.h>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace {

  using namespace filemanager::menu_id;

  using filemanager::ViewColumn;
  using filemanager::viewColumnIndex;

  FileManager* g_activeInputHooksOwner = nullptr;

  constexpr std::array kManagedKeybindActions{
      KeybindAction::Validate, KeybindAction::Cancel, KeybindAction::Up,      KeybindAction::Down,
      KeybindAction::Left,     KeybindAction::Right,  KeybindAction::TabNext, KeybindAction::TabPrevious,
      KeybindAction::Copy,     KeybindAction::Save,   KeybindAction::Delete,
  };

} // namespace

class FileManager::NativeTextClipboard final : public TextClipboard {
public:
  NativeTextClipboard(NativeDataTransfer& transfer, std::function<void(std::string)> writeText)
      : m_transfer(transfer), m_writeText(std::move(writeText)) {}

  [[nodiscard]] std::optional<std::string> clipboardText() override { return std::nullopt; }

  void requestClipboardText(std::function<void(std::optional<std::string>)> callback) override {
    m_transfer.readTextSelection(std::move(callback));
  }

  void setClipboardText(std::string text) override {
    if (m_writeText) {
      m_writeText(std::move(text));
    }
  }

private:
  NativeDataTransfer& m_transfer;
  std::function<void(std::string)> m_writeText;
};

namespace {

  constexpr float kWindowPadding = filemanager::chrome::kWindowPadding;
  constexpr float kPaneGap = filemanager::chrome::kPaneGap;
  constexpr float kSidebarDividerWidth = filemanager::chrome::kSidebarDividerWidth;

} // namespace

filemanager::TabManager::Callbacks FileManager::makeTabManagerCallbacks() {
  return filemanager::TabManager::Callbacks{
      .onBeforeTabSwitch =
          [this](filemanager::BrowserTab& outgoing, filemanager::BrowserTab&) {
            if (m_patternDropdown)
              m_patternDropdown->closeSelectDropdown();
            m_searchThumbnails.clear();
            m_protectedFiles.clearThumbnails();
            m_inlineEdit.beforeTabSwitch(outgoing);
            m_navigation.setLocationEditMode(false);
            cancelFileGesture();
            m_workspace.cancelAllListHeaderGestures();
            m_menus.closeContextMenu();
            m_selection.resetForTabSwitch();
            if (auto* grid = m_workspace.activeGrid())
              grid->resetTransientStateForDataSwap();
          },
      .onActiveTabChanged =
          [this](filemanager::BrowserTab& active, const filemanager::TabViewState&) {
            recordLocationVisit(active);
            m_workspace.syncPaneBindings();
            m_viewPreferences.applyActiveView();
            m_patternBar.sync(active.patternSelection);
            m_status.restoreStatusMessage(active.lastStatusMessage);
            const bool searchView = active.session.search().active();
            const bool needsRefresh = active.needsRefresh;
            if (needsRefresh) {
              if (!searchView)
                active.pendingScrollOffsetAfterRefresh = active.displayedScrollState().offset;
              active.needsRefresh = false;
              active.session.refreshPreservingSelection(false);
            }
            if (!needsRefresh || searchView) {
              if (auto* grid = m_workspace.activeGrid()) {
                grid->notifyDataChanged();
                restoreSelection(false);
              }
              if (active.pendingPasteSelection && !active.session.loading())
                m_clipboard.applyPendingPasteSelection(active);
              if (active.pendingRevealOnActivate) {
                active.pendingRevealOnActivate = false;
                if (m_workspace.activeGrid() != nullptr
                    && active.selectedPath()
                    && (!active.pendingDropScrollGeneration
                        || *active.pendingDropScrollGeneration == active.displayedScrollState().userScrollGeneration)) {
                  const auto entry =
                      std::ranges::find(active.session.entries(), *active.selectedPath(), &FileEntry::absPath);
                  if (entry != active.session.entries().end())
                    m_workspace.activeGrid()->scrollToIndex(
                        static_cast<std::size_t>(entry - active.session.entries().begin())
                    );
                }
              }
            }
            m_navigation.rebuildBreadcrumbs();
            m_navigation.syncLocationText(active.session.path());
            updateNavigationControls();
            updateStatusBar();
            m_window.updateWindowTitle();
            m_window.updateAdminHeaderUi();
            m_workspace.updateSplitPaneHeaderStyles();
            m_tabBar.markDirty();
            if (m_window.surface())
              m_window.surface()->requestLayout();
          },
      .onTabsChanged =
          [this] {
            m_window.updateAdminHeaderUi();
            m_tabBar.markDirty();
            if (m_window.surface())
              m_window.surface()->requestLayout();
          },
      .onTabMetadataChanged =
          [this](filemanager::TabId tabId) {
            m_tabBar.markDirty();
            if (tabId == m_tabs.activeTabId()) {
              m_window.updateWindowTitle();
              m_window.updateAdminHeaderUi();
            }
            if (m_window.surface())
              m_window.surface()->requestLayout();
          },
      .onSearchActivityChanged = [this](filemanager::TabId id) { m_tabBar.syncSearchActivity(id); },
      .onRequestCloseLastTab = [this] { requestQuit(m_window.surface()); },
      .isSizeColumnVisible =
          [this](filemanager::TabId tabId) {
            if (!m_settings.showFolderItemCount())
              return false;
            if (auto* tab = m_tabs.findTab(tabId))
              return tab->displayedViewState().columns.visible[viewColumnIndex(ViewColumn::Size)];
            return m_workspace.activeListHeader().columnLayout().visible[viewColumnIndex(ViewColumn::Size)];
          },
      .isRenaming =
          [this](filemanager::TabId tabId) { return tabId == m_tabs.activeTabId() && m_inlineEdit.renaming(); },
      .onDeferRefreshDuringRename = [this](filemanager::TabId tabId) { m_inlineEdit.deferRefresh(tabId); },
      .onCancelFileGesture = [this] { cancelFileGesture(); },
      .onReorderSearchResults =
          [this] {
            if (m_transfers.isDragPending()
                || m_transfers.isDraggingFiles()
                || (m_workspace.activeGrid() && m_workspace.activeGrid()->rubberBandActive()))
              cancelFileGesture();
          },
      .onActiveBeforeNavigate =
          [this](filemanager::BrowserTab& tab, const std::filesystem::path&, bool pathChanged) {
            if (pathChanged) {
              m_navigation.closeAddressMenu();
              closePatternSelection();
            }
            if (tab.session.search().active())
              resetSearchSelection();
            m_inlineEdit.beforeNavigate(pathChanged, tab.session.searchOpen());
            m_selection.clearLastPointerIndex();
          },
      .onActiveBeforePathChange =
          [this](filemanager::BrowserTab&, const std::filesystem::path&) {
            if (auto* grid = m_workspace.activeGrid()) {
              grid->setSelectedIndex(std::nullopt, false);
              grid->notifyDataChanged();
            }
          },
      .onActiveAfterNavigatePathSet =
          [this](filemanager::BrowserTab& active, const std::filesystem::path& path, bool) {
            m_navigation.syncLocationText(path);
            m_viewPreferences.applyActiveView();
            m_navigation.rebuildBreadcrumbs();
            updateNavigationControls();
            m_window.updateWindowTitle();
            m_tabBar.markDirty();
            recordLocationVisit(active);
            if (active.session.browsingNetwork()) {
              (void)m_networkDiscovery.refresh();
              updateStatusBar();
              if (m_window.surface())
                m_window.surface()->requestLayout();
            }
          },
      .onActiveEnumerateStarted =
          [this](filemanager::BrowserTab& active, const std::filesystem::path& path, bool) {
            if (!active.session.browsingNetwork())
              setStatus("Loading…");
            m_navigation.rebuildBreadcrumbs();
            m_navigation.syncLocationText(path);
            if (m_window.surface())
              m_window.surface()->requestLayout();
          },
      .onActiveEntriesLoaded =
          [this](filemanager::BrowserTab& active, bool chooseFirst) {
            m_navigation.rebuildBreadcrumbs();
            if (!active.session.search().active())
              m_status.resetSelectionSize();
            m_searchThumbnails.clear();
            syncSearchUi();
            if (m_workspace.activeGrid() != nullptr) {
              m_workspace.activeGrid()->notifyDataChanged();
              if (active.pendingScrollOffsetAfterRefresh.has_value()) {
                const float savedOffset = *active.pendingScrollOffsetAfterRefresh;
                active.pendingScrollOffsetAfterRefresh.reset();
                m_workspace.activeGrid()->scrollView().requestScrollToOffset(savedOffset);
              }
            }
            restoreSelection(chooseFirst);
            updateStatusBar();
            if (m_window.surface())
              m_window.surface()->requestLayout();
          },
      .onActiveEntriesChanged =
          [this](filemanager::BrowserTab& tab) {
            if (!tab.session.search().active())
              m_status.resetSelectionSize();
            if (!tab.session.search().active() || tab.session.entries().empty())
              m_searchThumbnails.clear();
            syncSearchUi();
            if (auto* grid = m_workspace.activeGrid()) {
              grid->notifyDataChanged();
              restoreSelection();
            }
            updateStatusBar();
            if (m_window.surface())
              m_window.surface()->requestLayout();
          },
      .onActiveEntryChangedAt =
          [this](filemanager::BrowserTab&, std::size_t index) {
            if (auto* grid = m_workspace.activeGrid()) {
              grid->notifyItemChanged(index);
              if (m_window.surface())
                m_window.surface()->requestLayout();
            }
          },
      .onActiveMonitorQueryCompleted =
          [this](filemanager::BrowserTab& active) {
            if (m_columnMetadata.needsRefresh(active.session) && m_workspace.activeGrid())
              m_workspace.activeGrid()->notifyDataChanged();
            if ((active.pendingPasteRevealPath || m_columnMetadata.needsRefresh(active.session)) && m_window.surface())
              m_window.surface()->requestLayout();
          },
      .onActiveStatus =
          [this](filemanager::BrowserTab&, std::string text) {
            setStatus(std::move(text));
            if (m_window.surface())
              m_window.surface()->requestLayout();
          },
      .onActiveStatusInfoChanged =
          [this](filemanager::BrowserTab&) {
            updateStatusBar();
            if (m_window.surface())
              m_window.surface()->requestLayout();
          },
      .onApplyPendingPasteSelection =
          [this](filemanager::BrowserTab& tab) { m_clipboard.applyPendingPasteSelection(tab); },
      .onAnyViewLocationChanged =
          [this](filemanager::BrowserTab& tab) { m_viewPreferences.onAnyViewLocationChanged(tab); },
      .onAnyBeforePathChange =
          [this](filemanager::BrowserTab& tab, const std::filesystem::path&) {
            (void)tab.adminSession.cancelAuthentication();
            m_clipboard.onBeforePathChange(tab);
            m_transfers.onBeforePathChange(tab);
          },
      .onAnyEnumerateStarted =
          [this](filemanager::BrowserTab& tab, const std::filesystem::path&, bool) {
            m_clipboard.onEnumerateStarted(tab);
            m_workspace.updateSplitPaneHeaderStyles();
            m_tabBar.markDirty();
            if (m_window.surface())
              m_window.surface()->requestLayout();
          },
      .onAnyEntriesLoaded =
          [this](filemanager::BrowserTab& tab, bool) {
            if (tab.id != m_tabs.activeTabId()) {
              if (auto* paneGrid = m_workspace.gridForPane(tab.id)) {
                paneGrid->notifyDataChanged();
                if (tab.pendingScrollOffsetAfterRefresh.has_value()) {
                  const float savedOffset = *tab.pendingScrollOffsetAfterRefresh;
                  tab.pendingScrollOffsetAfterRefresh.reset();
                  paneGrid->scrollView().requestScrollToOffset(savedOffset);
                }
                m_workspace.updateSplitPaneHeaderStyles();
                if (m_window.surface())
                  m_window.surface()->requestLayout();
              }
            }
          },
      .onAnyEntriesChanged =
          [this](filemanager::BrowserTab& tab) {
            if (tab.id != m_tabs.activeTabId()) {
              if (auto* paneGrid = m_workspace.gridForPane(tab.id)) {
                paneGrid->notifyDataChanged();
                if (m_window.surface())
                  m_window.surface()->requestLayout();
              }
            }
          },
      .onAnyEntryChangedAt =
          [this](filemanager::BrowserTab& tab, std::size_t index) {
            if (tab.id != m_tabs.activeTabId()) {
              if (auto* paneGrid = m_workspace.gridForPane(tab.id)) {
                paneGrid->notifyItemChanged(index);
                if (m_window.surface())
                  m_window.surface()->requestLayout();
              }
            }
          },
      .onAnyMonitorQueryCompleted =
          [this](filemanager::BrowserTab& tab) {
            if (tab.id != m_tabs.activeTabId()) {
              if (auto* paneGrid = m_workspace.gridForPane(tab.id)) {
                paneGrid->notifyDataChanged();
                if (m_window.surface())
                  m_window.surface()->requestLayout();
              }
            }
          },
      .onTabAdminSessionChanged =
          [this](filemanager::BrowserTab& tab, const filemanager::AdminSessionStatus& status) {
            if (status.state == filemanager::AdminSessionState::Failed && tab.administratorBrowsing) {
              // If the session was already active and failed (inactivity expiry, unexpected termination,
              // or protocol failure), recover the tab back to unprivileged browsing.
              finishAdministratorMode(tab.id, status.message.empty() ? "Administrator Mode ended." : status.message);
              return;
            }
            m_workspace.updateSplitPaneHeaderStyles();
            m_tabBar.markDirty();
            if (tab.id == m_tabs.activeTabId()) {
              m_window.updateWindowTitle();
              m_window.updateAdminHeaderUi();
            }
            if (m_window.surface())
              m_window.surface()->requestLayout();
          },
      .onInvalidateMountCapacities =
          [this](const std::filesystem::path& path) { m_places.invalidateMountCapacitiesForPath(path); },
      .onResolvePathAsync = [this](const std::filesystem::path& path) { m_pathCache.resolveAsync(path); },
      .archivePassword = m_modalDialog.makeArchivePasswordResolver(),
      .recentItems =
          [this] {
            if (!m_settings.recentActivityEnabled())
              return std::vector<filemanager::RecentActivityItem>{};
            (void)m_recentActivity.load();
            return m_recentActivity.recentItems();
          },
      .browseSmbServer =
          [this](std::string uri, GCancellable* cancellable, auto complete) {
            m_shareOpener.browseSmbServer(
                std::move(uri), cancellable, [complete = std::move(complete)](auto shares, std::string error) {
                  std::vector<FileEntry> entries;
                  entries.reserve(shares.size());
                  for (auto& share : shares) {
                    FileEntry entry;
                    entry.name = std::move(share.label);
                    entry.absPath = std::move(share.uri);
                    entry.isDir = true;
                    entry.type = "inode/directory";
                    entries.push_back(std::move(entry));
                  }
                  complete(std::move(entries), std::move(error));
                }
            );
          },
  };
}

filemanager::WorkspaceController::Callbacks FileManager::makeWorkspaceCallbacks() {
  return {
      .adapter =
          {
              .isPathCut = [this](const auto& path) { return m_clipboard.isPathCut(path); },
              .protectedThumbnail = [this](
                                        auto& tab, const auto& entry, std::size_t index
                                    ) { return m_protectedFiles.thumbnailPath(tab, entry, index); },
              .selectionFocusVisible = [this] { return m_selection.focusVisible(); },
              .dropTargetPaneId = [this] { return m_transfers.dropTargetPaneId(); },
              .dropIndex = [this] { return m_transfers.dropIndex(); },
              .hoveredColumn = [this] { return m_input.hoveredColumn(); },
              .activatePointerItem = [this](std::size_t index) { activatePointerItem(index); },
              .activatePointerMiddleItem = [this](std::size_t index) { activatePointerMiddleItem(index); },
              .openContextMenu = [this](std::size_t index, float x, float y) { m_menus.openContextMenu(index, x, y); },
              .openEmptyContextMenu = [this](float x, float y) { m_menus.openEmptyContextMenu(x, y); },
          },
      .network =
          filemanager::network::NetworkExplorerView::Callbacks{
              .onDeviceSelected = [this](const std::string& id) { handleNetworkDeviceSelected(id); },
              .onDeviceActivated = [this](const std::string& id) { handleNetworkDeviceActivated(id); },
              .onDeviceContextMenu =
                  [this](const std::string& id, float x, float y) { openNetworkDeviceMenu(id, x, y); },
              .onZoomChanged =
                  [this](filemanager::network::NetworkExplorerView::ViewMode mode, float scale) {
                    const bool isGrid = mode == filemanager::network::NetworkExplorerView::ViewMode::Grid;
                    (isGrid ? m_networkGridZoom : m_networkListZoom) = scale;
                    const bool saved =
                        isGrid ? m_runtimeState.saveNetworkGridZoom(scale) : m_runtimeState.saveNetworkListZoom(scale);
                    if (!saved)
                      setStatus("Unable to save Network Explorer zoom");
                    m_workspace.syncNetworkExplorerViews();
                  },
          },
      .syncExplorer =
          [this](filemanager::network::NetworkExplorerView& explorer) {
            explorer.setZoomLevels(m_networkGridZoom, m_networkListZoom);
            explorer.setSnapshot(m_networkDiscovery.snapshot(), m_networkDeviceLabels);
            explorer.setSelectedDeviceId(m_selectedNetworkDeviceId);
          },
      .hasSurface = [this] { return m_window.surface() != nullptr; },
      .requestLayout =
          [this] {
            if (m_window.surface())
              m_window.surface()->requestLayout();
          },
      .requestRedraw =
          [this] {
            if (m_window.surface())
              m_window.surface()->requestRedraw();
          },
      .pointerSerial = [this] { return m_input.pointerSerial(); },
      .directoryView = [this](const auto& path) { return m_viewPreferences.directoryViewForPath(path); },
      .persistView = [this](auto& tab, auto& header) { m_viewPreferences.persistFileViewStateForTab(tab, header); },
      .restoreSelection = [this] { restoreSelection(); },
      .updateNavigation = [this] { updateNavigationControls(); },
      .applyViewScale = [this] { m_viewPreferences.applyViewScale(); },
      .status = [this](std::string text) { setStatus(std::move(text)); },
      .headerBlocked = [this] { return m_input.hasActiveGesture(true, false, true); },
      .paneFocusBlocked =
          [this] {
            return m_input.hasActiveGesture(true, true, true) || m_menus.isContextMenuOpen() || m_modalDialog.isOpen();
          },
      .renaming = [this] { return m_inlineEdit.renaming(); },
      .cancelRename = [this] { m_inlineEdit.cancelRename(); },
      .headerMenu =
          [this](std::optional<filemanager::ViewColumn> column, float x, float y) {
            using namespace filemanager::menu_id;
            auto entries = m_menus.columnVisibilityEntries(true);
            entries.insert(entries.begin(), {.label = "Visible Columns", .header = true});
            entries.push_back({.separator = true});
            entries.push_back({.label = "Column Widths", .header = true});
            if (column) {
              entries.push_back({
                  .id = kFirstFitColumn + static_cast<int>(*column),
                  .label = "Fit " + std::string(m_workspace.activeListHeader().columnLabel(*column)) + " to Contents",
              });
            }
            entries.push_back({.id = kFitAllColumns, .label = "Fit All Columns to Contents"});
            m_menus.openColumnHeaderMenu(std::move(entries), x, y);
          },
      .rubberBand = [this](
                        const auto& hits, bool finished, bool cancelled
                    ) { m_selection.handleRubberBandSelection(hits, finished, cancelled); },
      .restoringSelection = [this] { return m_selection.isRestoringSelection(); },
      .selectionChanged = [this](std::optional<std::size_t> index) { m_selection.handleGridSelectionChanged(index); },
      .selectColumnEntry = [this](
                               std::size_t slot, const auto& directory, const auto& entry
                           ) { m_viewPreferences.selectColumnEntry(slot, directory, entry); },
  };
}

FileManager::FileManager(std::string initialPath)
    : FileManager(
          StartupOptions{
              .explicitPath = initialPath.empty() ? std::nullopt : std::optional<std::filesystem::path>(initialPath),
              .forceNewWindow = true,
          }
      ) {}

FileManager::FileManager(StartupOptions options)
    : m_startupOptions(std::move(options)), m_operations([this](const FileOperationManager::Operation& operation) {
        if (operation.adminOrigin) {
          const auto& origin = *operation.adminOrigin;
          auto* tab = m_tabs.findTab(origin.tabId);
          const bool sameSession = m_windowOpen
              && tab
              && tab->hasActiveAdminSession()
              && tab->adminSession.sessionGeneration() == origin.sessionGeneration;
          const bool sameContext = sameSession
              && tab->session.navigationGeneration() == origin.navigation
              && tab->session.path() == origin.directory;
          if (sameContext && tab->active)
            setStatus(operation.status);
          else if (sameSession && operation.finished)
            tab->lastStatusMessage = operation.status;

          if (operation.finished) {
            using Kind = FileOperationManager::Kind;
            m_inlineEdit.operationFinished(operation, sameContext);
            if (sameContext && operation.succeeded) {
              if (operation.kind == Kind::Rename) {
                tab->renameSelectedPath(operation.source, operation.destination);
              } else if (operation.kind == Kind::CreateFolder || operation.kind == Kind::CreateFile) {
                tab->selectSingle(operation.destination);
                if (tab->active)
                  m_inlineEdit.scheduleRename(operation.destination);
              }
            }
            m_transfers.onOperationFinished(operation);
            m_clipboard.onOperationFinished(operation);
            if (operation.mutated || operation.outcomeUncertain) {
              for (const auto& other : m_tabs.tabs()) {
                if (!m_windowOpen || other->session.browsingTrash() || (other.get() == tab && !sameSession))
                  continue;
                const auto& directory = other->session.path();
                if (directory != origin.directory
                    && (operation.source.empty() || directory != std::filesystem::path(operation.source).parent_path())
                    && std::ranges::none_of(operation.movedSources, [&](const auto& source) {
                         return directory == std::filesystem::path(source).parent_path();
                       }))
                  continue;
                if (sameContext && other.get() == tab)
                  tab->operationResultAfterRefresh = operation.status;
                if (other->active) {
                  other->session.setNextEnumerateUserInitiated(false);
                  other->session.refreshPreservingSelection();
                } else {
                  other->needsRefresh = true;
                }
              }
              m_places.refreshCapacities();
            }
            if (!m_operations.active() && ((!m_windowOpen && m_clipboard.pendingClipboardReads() == 0) || m_quitting))
              m_running = false;
          }
          syncProgressWindow();
          return;
        }
        if (operation.finished) {
          setStatus(operation.status);
          if (operation.succeeded && operation.kind == FileOperationManager::Kind::Rename) {
            for (const auto& tabPtr : m_tabs.tabs())
              tabPtr->renameSelectedPath(operation.source, operation.destination);
          }
          m_inlineEdit.operationFinished(operation);
          m_transfers.onOperationFinished(operation);
          const bool pastedEntries = m_clipboard.onOperationFinished(operation);
          const bool wastebinOperation = operation.kind == FileOperationManager::Kind::Restore
              || operation.kind == FileOperationManager::Kind::EmptyWastebin;
          const bool anyTrashChange = wastebinOperation
              || operation.kind == FileOperationManager::Kind::Trash
              || operation.kind == FileOperationManager::Kind::TrashToHome;
          if (!operation.succeeded && !operation.cancelled && operation.trashFallback.has_value() && m_windowOpen) {
            m_trashFallbackDialog.show(
                *operation.trashFallback,
                [this](std::vector<std::string> sources) {
                  if (!sources.empty() && m_windowOpen)
                    m_operations.trashToHomeWastebin(std::move(sources));
                },
                [this](std::vector<std::string> sources) {
                  if (sources.empty() || !m_windowOpen)
                    return;
                  const auto prompt = filemanager::permanentDeletePrompt(sources, sources.size());
                  showDialog(
                      "Permanently delete?", prompt,
                      {{"Cancel", 0, filemanager::DialogChoiceStyle::Cancel},
                       {"Delete", 1, filemanager::DialogChoiceStyle::Destructive}},
                      [this, sources = std::move(sources)](int response) mutable {
                        if (response == 1 && m_windowOpen)
                          m_operations.removePermanently(std::move(sources));
                      },
                      nullptr, filemanager::DialogStyle::Warning
                  );
                }
            );
          }
          // A drop target can request an archive export while the pointer is
          // still held. Refreshing the view here would cancel the source drag.
          const bool dirtyChange = !operation.temporaryArchiveExport
              && (operation.succeeded || operation.mutated || wastebinOperation || pastedEntries);
          if (dirtyChange && m_windowOpen) {
            if (wastebinOperation || operation.undoUnavailable || !operation.succeeded)
              activeTab().operationResultAfterRefresh = operation.status;
            enumerate(activeSession().path());
          }
          if (dirtyChange) {
            const auto activeId = m_tabs.activeTabId();
            const bool historyReplay = operation.kind == FileOperationManager::Kind::Undo
                || operation.kind == FileOperationManager::Kind::Redo;
            const auto matchesDir = [this](const std::filesystem::path& tabPath, const std::filesystem::path& dir) {
              if (dir.empty())
                return false;
              if (filemanager::normalizeTabPath(tabPath) == filemanager::normalizeTabPath(dir))
                return true;
              const auto same = m_pathCache.sameDirectoryPathCached(tabPath, dir);
              return same.value_or(true);
            };
            const auto srcParent = operation.source.empty() ? std::filesystem::path{}
                                                            : std::filesystem::path(operation.source).parent_path();
            const std::filesystem::path dstPath(operation.destination);
            const auto dstParent = dstPath.empty() ? std::filesystem::path{} : dstPath.parent_path();
            for (const auto& tabPtr : m_tabs.tabs()) {
              if (tabPtr->id == activeId)
                continue;
              if (tabPtr->session.browsingTrash()) {
                if (anyTrashChange || historyReplay)
                  tabPtr->needsRefresh = true;
                continue;
              }
              if (tabPtr->session.search().active()
                  || historyReplay
                  || matchesDir(tabPtr->session.path(), srcParent)
                  || matchesDir(tabPtr->session.path(), dstPath)
                  || matchesDir(tabPtr->session.path(), dstParent)) {
                tabPtr->needsRefresh = true;
                continue;
              }
              for (const auto& completed : operation.completedEntries) {
                if (matchesDir(tabPtr->session.path(), std::filesystem::path(completed.path).parent_path())) {
                  tabPtr->needsRefresh = true;
                  break;
                }
              }
            }
          }
          if (operation.succeeded || operation.mutated)
            m_places.refreshCapacities();
          if (!m_operations.active() && !m_windowOpen && m_clipboard.pendingClipboardReads() == 0)
            m_running = false;
          if (!m_operations.active() && m_quitting)
            m_running = false;
        } else {
          using Kind = FileOperationManager::Kind;
          const bool transferProgressKind = operation.kind == Kind::Copy
              || operation.kind == Kind::Duplicate
              || operation.kind == Kind::Move
              || operation.kind == Kind::Compress
              || operation.kind == Kind::Extract
              || operation.kind == Kind::TrashToHome;
          if (transferProgressKind) {
            updateStatusBar();
          } else {
            setStatus(operation.status);
          }
        }
        syncProgressWindow();
      }),
      m_tabs(
          initialWindowLocation(),
          filemanager::ViewPreferencesController::directoryViewForPath(
              m_settings, m_runtimeState, initialWindowLocation()
          ),
          makeTabManagerCallbacks()
      ),
      m_workspace(
          m_tabs, m_settings, m_wayland, m_dispatcher, m_menuAnimations, m_pickerThumbnails, makeWorkspaceCallbacks()
      ),
      m_menus(
          m_wayland, m_renderContext, m_menuAnimations, m_dispatcher, m_settings, m_operations, m_tabs, m_places,
          m_checksumDialog, m_helpDialog, m_protectedFiles, m_launcher, m_clipboard, m_transfer,
          {
              .mainSurface = [this] { return m_window.surface(); },
              .lastInputSerial = [this] { return m_lastInputSerial; },
              .setLastInputSerial = [this](std::uint32_t serial) { m_lastInputSerial = serial; },
              .isModalOpen = [this] { return m_modalDialog.isOpen(); },
              .isRenaming = [this] { return m_inlineEdit.renaming(); },
              .alwaysShowTabBar = [this] { return m_alwaysShowTabBar; },
              .openTabsInBackground = [this] { return m_openTabsInBackground; },
              .canChangeSelection = [this] { return canChangeSelection(); },
              .selectedPath = [this] { return activeTab().selectedPath(); },
              .selectedPaths = [this] -> const std::unordered_set<std::string>& { return activeTab().selectedPaths(); },
              .selectedPathsOrdered = [this] { return selectedPaths(); },
              .symlinkSelection = [this] { return symlinkSelection(); },
              .checksumMenuEntry = [this] { return checksumMenuEntry(); },
              .onSelectSingleForContextMenu =
                  [this](std::size_t index) { m_selection.selectSingleForContextMenu(index); },
              .onClearSelectionForEmptyMenu = [this] { m_selection.clearSelectionForEmptyMenu(); },
              .onStatus = [this](std::string text) { setStatus(std::move(text)); },
              .onRequestLayout =
                  [this] {
                    if (m_window.surface())
                      m_window.surface()->requestLayout();
                  },
              .activateArchiveAction = [this](int id) { return activateArchiveAction(id); },
              .activateSearchScopeEntry = [this](
                                              const ContextMenuControlEntry& entry
                                          ) { return m_searchBarController.activateScopeEntry(entry); },
              .activateSearchFilterEntry = [this](
                                               const ContextMenuControlEntry& entry
                                           ) { return m_searchBarController.activateFilterEntry(entry); },
              .activateSearchHistoryEntry = [this](
                                                const ContextMenuControlEntry& entry
                                            ) { return m_searchBarController.activateHistoryEntry(entry); },
              .selectSearchMode = [this](filemanager::SearchMode mode) { selectSearchMode(mode); },
              .enterAdministratorMode = [this](
                                            filemanager::TabId tabId, std::optional<std::filesystem::path> target
                                        ) { (void)enterAdministratorMode(tabId, std::move(target)); },
              .showChecksumDialog = [this] { showChecksumDialog(); },
              .launchNewWindow = [this](const std::filesystem::path& path) { launchNewWindow(path); },
              .activateSelected = [this] { activateSelected(); },
              .activatePath = [this](const std::filesystem::path& path) { activatePath(path); },
              .browseArchive =
                  [this](const auto& path) {
                    const auto& tab = activeTab();
                    const auto& entries = tab.session.entries();
                    const auto entry = std::ranges::find(entries, path, &FileEntry::absPath);
                    if (entry != entries.end() && filemanager::canBrowseArchive(tab, *entry))
                      m_navigation.navigateLocation({path, std::string{}});
                  },
              .openArchiveMember =
                  [this](const std::filesystem::path& member, bool withApp) { openArchiveMember(member, withApp); },
              .pinPlace = [this](const std::filesystem::path& path) { pinPlace(path); },
              .openProperties = [this](const std::filesystem::path& path) { openProperties(path); },
              .openVolumeProperties =
                  [this](const filemanager::Place& place) {
                    if (!m_propertiesWindow)
                      m_propertiesWindow = std::make_unique<PropertiesWindow>(
                          m_wayland, m_renderContext, m_settings, m_runtimeState, m_operations, m_pickerThumbnails,
                          [this](std::string text) {
                            writeDesktopClipboard(std::move(text), "text/plain;charset=utf-8");
                          }
                      );
                    if (!m_propertiesWindow->openVolume(place, m_window.surface()))
                      setStatus("Could not open Properties window");
                  },
              .requestQuit = [this] { requestQuit(m_window.surface()); },
              .openNewTab = [this] { (void)openNewTab(); },
              .reopenClosedTab = [this] { (void)reopenClosedTab(); },
              .closeTab = [this](filemanager::TabId tabId) { (void)closeTab(tabId); },
              .duplicateTab = [this](filemanager::TabId tabId) { (void)duplicateTab(tabId); },
              .closeOtherTabs = [this](filemanager::TabId tabId) { (void)closeOtherTabs(tabId); },
              .closeTabsToRight = [this](filemanager::TabId tabId) { (void)closeTabsToRight(tabId); },
              .contextMenuTabId = [this] { return m_tabBar.contextMenuTabId(); },
              .openFolderInNewTab = [this](
                                        const std::filesystem::path& path, bool activate
                                    ) { (void)openFolderInNewTab(path, activate); },
              .openQuickLook = [this] { (void)m_preview.openQuickLook(); },
              .openPreferences = [this] { openPreferences(); },
              .setPreviewMode = [this](filemanager::PreviewMode mode) { m_preview.setPreviewMode(mode); },
              .setThumbnailPolicy = [this](filemanager::ThumbnailPolicy policy) { setThumbnailPolicy(policy); },
              .inspectThumbnailCache = [this](bool clear) { inspectThumbnailCache(clear); },
              .goToLinkTarget = [this](const std::filesystem::path& link) { goToLinkTarget(link); },
              .navigate = [this](const std::filesystem::path& path) { m_navigation.navigate(path); },
              .navigateTrash = [this] { m_navigation.navigateTrash(); },
              .enumerate = [this](const std::filesystem::path& path) { enumerate(path); },
              .setAlwaysShowTabBar = [this](bool show) { setAlwaysShowTabBar(show); },
              .setOpenTabsInBackground = [this](bool bg) { setOpenTabsInBackground(bg); },
              .handleLocationInputAction = [this](int id) { m_navigation.handleLocationInputAction(id); },
              .recordAdminTabUserActivity = [this](filemanager::BrowserTab& tab) { recordAdminTabUserActivity(tab); },
              .changeSelection = [this](SelectionChange change) { changeSelection(change); },
              .togglePatternSelection = [this] { togglePatternSelection(); },
              .duplicateSelection = [this] { duplicateSelection(); },
              .createSelectionSymlink = [this] { createSelectionSymlink(); },
              .showSymlinkDialog = [this] { showSymlinkDialog(); },
              .restoreWastebinSelection = [this](bool chooseDest) { restoreWastebinSelection(chooseDest); },
              .confirmEmptyWastebin = [this] { confirmEmptyWastebin(); },
              .copyToDesktopClipboard = [this](bool cut) { copyToDesktopClipboard(cut); },
              .beginRename = [this] { m_inlineEdit.beginRename(); },
              .trashSelection = [this] { confirmTrashSelection(); },
              .confirmPermanentDelete = [this] { confirmPermanentDelete(); },
              .createNewItem = [this](int id) { m_inlineEdit.createNewItem(id); },
              .setViewMode = [this](filemanager::BrowseViewMode mode) { m_viewPreferences.setViewMode(mode); },
              .adjustViewScale = [this](float scale) { m_viewPreferences.adjustViewScale(scale); },
              .setSortField = [this](FileDialogSortField field) { m_viewPreferences.setSortField(field); },
              .toggleSortOrder = [this] { m_viewPreferences.toggleSortOrder(); },
              .toggleSearchHidden = [this] { toggleSearchOption(&filemanager::SearchOptions::showHidden); },
              .persistFileViewState = [this] { m_viewPreferences.persistFileViewState(); },
              .saveFolderView = [this](bool reset) { m_viewPreferences.saveCurrentFolderView(reset); },
              .syncSortOrHiddenEntries =
                  [this] {
                    if (auto* grid = m_workspace.activeGrid()) {
                      grid->notifyDataChanged();
                      restoreSelection();
                    }
                  },
              .activeListHeader = [this] -> filemanager::FileListHeaderController& {
                return m_workspace.activeListHeader();
              },
              .splitPane = [this](filemanager::SplitDirection dir) { m_workspace.splitActivePane(dir); },
              .openLocationInSplit = [this](
                                         const filemanager::BrowserLocation& location, filemanager::SplitDirection dir
                                     ) { m_workspace.openLocationInSplit(location, dir); },
              .moveTabToSplit = [this](
                                    filemanager::TabId sourceTabId, filemanager::SplitDirection dir
                                ) { m_workspace.moveTabToActiveSplit(sourceTabId, dir); },
              .closeSplitPane = [this] { m_workspace.closeSplitPane(activeTab().id); },
              .focusNextPane = [this] { m_workspace.focusNextSplitPane(); },
              .refreshNetwork =
                  [this] {
                    if (m_networkDiscovery.refresh())
                      updateStatusBar();
                  },
          }
      ),
      m_navigation(
          m_tabs, m_workspace, m_settings, m_menus, m_wayland, m_dispatcher, m_transfer, m_lastInputSerial, m_alive,
          {
              .windowOpen = [this] { return m_windowOpen; },
              .surface = [this] { return m_window.surface(); },
              .modalOpen = [this] { return m_modalDialog.isOpen(); },
              .status = [this](std::string text) { setStatus(std::move(text)); },
              .clearTypeahead = [this] { m_selection.clearTypeahead(); },
              .copyText =
                  [this](std::string text) { writeDesktopClipboard(std::move(text), "text/plain;charset=utf-8"); },
              .openDestination =
                  [this](const auto& dest, auto reply) {
                    m_shareOpener.openDestination(dest, m_places.discoverPlaces(), std::move(reply));
                  },
              .directoryView = [this](const auto& path) { return m_viewPreferences.directoryViewForPath(path); },
          }
      ),
      m_viewPreferences(
          m_tabs, m_workspace, m_settings, m_runtimeState, m_dispatcher, m_window.viewButtons(), m_alive,
          {
              .navigate = [this](
                              const auto& path, bool history, std::string_view reveal
                          ) { m_navigation.navigate(path, history, reveal); },
              .cancelFileGesture = [this] { cancelFileGesture(); },
              .restoreSelection = [this](bool first) { restoreSelection(first); },
              .updateNavigation = [this] { updateNavigationControls(); },
              .requestLayout =
                  [this] {
                    if (m_window.surface())
                      m_window.surface()->requestLayout();
                  },
              .setStatus = [this](std::string text) { setStatus(std::move(text)); },
              .preferencesReloaded =
                  [this] {
                    if (m_settingsWindow)
                      m_settingsWindow->onPreferencesReloaded();
                  },
              .windowOpen = [this] { return m_windowOpen; },
          }
      ),
      m_tabBar(
          m_tabs, m_settings, m_menuAnimations, m_dispatcher, m_wayland,
          {
              .isAlwaysShowTabBar = [this] { return m_alwaysShowTabBar; },
              .homePath = [] { return std::filesystem::path(g_get_home_dir()); },
              .onNewTab = [this] { openNewTab(); },
              .onActivateTab = [this](filemanager::TabId tabId) { activateTab(tabId); },
              .onCloseTab = [this](filemanager::TabId tabId) { closeTab(tabId); },
              .onReorderTab =
                  [this](filemanager::TabId tabId, std::size_t targetIndex) { m_tabs.reorderTab(tabId, targetIndex); },
              .onOpenTabContextMenu = [this](
                                          std::vector<ContextMenuControlEntry> entries, float x, float y
                                      ) { m_menus.openTabContextMenu(std::move(entries), x, y); },
              .onRequestLayout =
                  [this] {
                    if (m_window.surface())
                      m_window.surface()->requestLayout();
                  },
              .onRequestRedraw =
                  [this] {
                    if (m_window.surface())
                      m_window.surface()->requestRedraw();
                  },
              .canHandlePointer = [this] { return !m_input.hasActiveGesture(true, true, false); },
              .pointerSerial = [this] { return m_input.pointerSerial(); },
          }
      ),
      m_transfers(
          m_wayland, m_renderContext, m_dispatcher, m_transfer, m_operations, m_tabs, m_places, m_pathCache,
          m_clipboard,
          {
              .mainSurface = [this] { return m_window.surface(); },
              .sceneRoot = [this] { return m_root.get(); },
              .grid = [this] { return m_workspace.activeGrid(); },
              .isWindowOpen = [this] { return m_windowOpen; },
              .isQuitting = [this] { return m_quitting; },
              .isRenaming = [this] { return m_inlineEdit.renaming(); },
              .keyboardModifiers = [this] { return m_input.keyboardModifiers(); },
              .pointerSerial = [this] { return m_input.pointerSerial(); },
              .selectedPathsOrdered = [this] { return selectedOperationPaths(); },
              .selectedPath = [this] { return activeTab().selectedPath(); },
              .onClickUnmovedDragItem = [this](
                                            std::size_t index, std::uint32_t clickTime
                                        ) { m_selection.handleUnmovedDragClick(index, clickTime); },
              .onCancelPlaceReorder = [this] { m_places.cancelGesture(); },
              .onClearLastPointerIndex = [this] { m_selection.clearLastPointerIndex(); },
              .onSynthesizeMotion = [this](const PointerEvent& motion) { m_input.handlePointer(motion); },
              .onUpdateNavigationControls = [this] { updateNavigationControls(); },
              .onStatus = [this](std::string text) { setStatus(std::move(text)); },
              .fileDropTabAt = [this](float x, float y) { return m_tabBar.fileDropTabAt(x, y); },
              .paneAt = [this](float x, float y) { return m_workspace.paneAt(x, y); },
              .gridForPane = [this](filemanager::TabId paneId) { return m_workspace.gridForPane(paneId); },
          }
      ) {
  if (const auto stateDir = m_runtimeState.stateDir(); !stateDir.empty()) {
    m_recentActivity.setStoragePath(stateDir / "history/recent_activity.json");
    m_recentActivity.setLockPath(stateDir / "locks/recent_activity.json.lock");
    m_searchHistory.setStoragePath(stateDir / "history/search-history.json");
    m_searchHistory.setLockPath(stateDir / "locks/search-history.json.lock");
  }
  m_recentActivity.setRetention(m_settings.recentRetention());
  (void)m_recentActivity.load();
  m_searchHistory.setRetention(m_settings.searchHistoryRetention());
  (void)m_searchHistory.load();
  m_menus.loadInitialPreference();
  m_alwaysShowTabBar = m_settings.alwaysShowTabBar();
  m_openTabsInBackground = m_settings.openTabsInBackground();
  m_viewPreferences.initialize();
  m_window.updateWindowTitle();
  m_settings.setSearchReloadCallback([this](const filemanager::SearchSettings& previous) {
    refreshSearchSettings(previous);
  });
  m_operations.setConflictResolver(m_modalDialog.makeConflictResolver());
  m_operations.setArchivePasswordResolver(m_modalDialog.makeArchivePasswordResolver());
  m_operations.setAdminConflictResolver(
      m_modalDialog.makeConflictResolver(filemanager::ConflictPathAccess::ExecutorOnly)
  );
  m_networkDeviceLabels = m_runtimeState.loadNetworkDeviceLabels();
  m_networkDiscovery.setPlacesProvider([this] { return m_places.discoverPlaces(); });
  m_networkDiscovery.setOnSnapshotChanged([this](const net::discovery::NetworkDiscoverySnapshot& snap) {
    m_workspace.syncNetworkExplorerViews();
    if (!m_selectedNetworkDeviceId.empty()) {
      std::optional<net::discovery::DiscoveredDevice> selected;
      for (const auto& dev : snap.devices) {
        if (dev.id == m_selectedNetworkDeviceId) {
          selected = dev;
          break;
        }
      }
      m_preview.networkDevicePreview().setDevice(
          std::move(selected), snap.adapters, m_enumeratingNetworkSmb, m_networkPreviewStatus
      );
    }
    if (m_windowOpen && activeSession().browsingNetwork()) {
      updateStatusBar();
      if (m_window.surface()) {
        m_window.surface()->requestLayout();
        m_window.surface()->requestRedraw();
      }
    }
  });
  m_operations.setWastebinLockPath(m_runtimeState.wastebinLockPath());
  installInputHooks();
}

bool FileManager::canChangeSelection() const {
  return m_workspace.activeGrid()
      && !activeSession().loading()
      && !m_inlineEdit.renaming()
      && !m_input.hasActiveGesture();
}

void FileManager::duplicateSelection() {
  auto& tab = activeTab();
  if (!tab.capabilities().canCreate
      || tab.session.browsingTrash()
      || tab.session.loading()
      || !currentDirectoryWritable())
    return;
  auto paths = selectedOperationPaths();
  if (paths.empty())
    return;
  if (const auto id = m_operations.duplicate(
          std::move(paths), tab.session.path().string(),
          filemanager::adminOperationContext(tab.administratorBrowsing ? &tab : nullptr)
      ))
    m_clipboard.registerPasteRequest(id, PasteRequest{tab.id, tab.session.path(), tab.session.navigationGeneration()});
}

void FileManager::createSelectionSymlink() {
  auto& tab = activeTab();
  if (!tab.capabilities().canCreate || tab.session.browsingTrash() || !currentDirectoryWritable())
    return;
  const auto selection = symlinkSelection();
  if (!selection) {
    setStatus("Select one regular file or folder to create a symlink");
    return;
  }
  const auto& [path, directory] = *selection;
  auto name = path.filename().string();
  // Treat compound filename extensions as a unit and retain a leading dot.
  const auto extension = directory ? std::string::npos : name.find('.', 1);
  name.insert(extension == std::string::npos ? name.size() : extension, "-link");
  if (const auto id = m_operations.createSymlink(
          path.string(), (tab.session.path() / name).string(), true,
          filemanager::adminOperationContext(tab.administratorBrowsing ? &tab : nullptr)
      ))
    m_clipboard.registerPasteRequest(id, PasteRequest{tab.id, tab.session.path(), tab.session.navigationGeneration()});
}

FileManager::SymlinkDialogHandlers FileManager::makeSymlinkDialogHandlers() {
  const auto& tab = activeTab();
  const PasteRequest request{tab.id, tab.session.path(), tab.session.navigationGeneration()};
  const bool admin = tab.administratorBrowsing;
  const auto generation = tab.adminSession.sessionGeneration();
  const auto dialogAlive = std::make_shared<bool>(true);
  const auto pickerOwned = std::make_shared<bool>(false);
  return {
      .onSubmit = [this, request, admin, generation](const std::string& name, const std::string& target)
          -> std::optional<filemanager::ModalDialogHost::SymlinkError> {
        using Field = filemanager::ModalDialogHost::SymlinkField;
        using Err = filemanager::ModalDialogHost::SymlinkError;
        if (m_places.hasActiveDeviceOperations() || m_operations.replaying())
          return Err{"Wait for the current operation to finish.", Field::None};
        auto* currentTab = m_tabs.findTab(request.tabId);
        if (currentTab == nullptr
            || request.tabId != m_tabs.activeTabId()
            || request.navigation != currentTab->session.navigationGeneration()
            || currentTab->administratorBrowsing != admin
            || (admin && currentTab->adminSession.sessionGeneration() != generation)
            || currentTab->session.browsingTrash()
            || !currentTab->capabilities().canCreate)
          return Err{"The displayed folder changed. Reopen the dialog in the destination folder.", Field::None};
        if (name.empty())
          return Err{"Enter a symlink name.", Field::Name};
        if (const auto reason = filemanager::invalidFileNameReason(name); !reason.empty())
          return Err{std::string(reason), Field::Name};
        if (target.empty() || target.contains('\0'))
          return Err{"Enter a target path.", Field::Target};
        const auto destination = request.destination / name;
        if (!admin) {
          std::error_code error;
          const auto status = std::filesystem::symlink_status(destination, error);
          if (std::filesystem::exists(status))
            return Err{"An item with that name already exists.", Field::Name};
          if (error && error != std::errc::no_such_file_or_directory)
            return Err{error.message(), Field::Name};
        }
        if (request.destination == currentTab->session.path() && !currentTab->session.currentDirectoryWritable())
          return Err{"The destination folder does not support file creation.", Field::None};
        const auto id = m_operations.createSymlink(
            filemanager::expandHomePath(target, g_get_home_dir()), destination.string(), false,
            filemanager::adminOperationContext(admin ? currentTab : nullptr)
        );
        if (id == 0)
          return Err{"The symlink operation could not be started.", Field::None};
        m_clipboard.registerPasteRequest(id, request);
        return std::nullopt;
      },
      .onBrowseTarget =
          [this, alive = std::weak_ptr<bool>(m_alive), dialogAlive, pickerOwned,
           baseDirectory = request.destination](const std::string& currentTarget) {
            if (!*dialogAlive || m_modalDialog.closeQueued())
              return;
            FileDialogOptions options{
                .mode = FileDialogMode::SelectFileOrFolder,
                .startDirectory = filemanager::resolveSymlinkTargetPickerStartDirectory(
                    currentTarget, baseDirectory, g_get_home_dir()
                ),
                .title = "Choose Symlink Target",
            };
            *pickerOwned = true;
            if (!FileDialog::open(
                    std::move(options),
                    [this, alive, dialogAlive, pickerOwned](std::optional<std::filesystem::path> path) {
                      *pickerOwned = false;
                      const auto locked = alive.lock();
                      if (!locked || !*locked || !*dialogAlive || m_modalDialog.closeQueued() || !path)
                        return;
                      m_modalDialog.setSymlinkTargetPath(path->string());
                    }
                )) {
              *pickerOwned = false;
              m_modalDialog.showSymlinkTargetError("Could not open the target picker.");
            }
          },
      .onDismiss =
          [this, dialogAlive, pickerOwned] {
            *dialogAlive = false;
            if (*pickerOwned) {
              *pickerOwned = false;
              if (m_destinationPicker && m_destinationPicker->isOpen())
                m_destinationPicker->closeFileDialogWithoutResult();
              FileDialog::cancelIfPending();
            }
          },
  };
}

void FileManager::showSymlinkDialog() {
  const auto& tab = activeTab();
  if (!tab.capabilities().canCreate
      || m_modalDialog.isOpen()
      || tab.session.browsingTrash()
      || !currentDirectoryWritable())
    return;
  auto handlers = makeSymlinkDialogHandlers();
  m_modalDialog.showSymlinkDialog(
      std::move(handlers.onSubmit), std::move(handlers.onBrowseTarget), std::move(handlers.onDismiss)
  );
}

void FileManager::installInputHooks() {
  if (!m_textClipboard) {
    m_textClipboard = std::make_unique<NativeTextClipboard>(
        m_transfer, [this, alive = std::weak_ptr<bool>(m_alive)](std::string text) {
          const auto locked = alive.lock();
          if (locked && *locked)
            writeDesktopClipboard(std::move(text), "text/plain;charset=utf-8");
        }
    );
  }
  g_activeInputHooksOwner = this;
  for (const auto action : kManagedKeybindActions) {
    KeybindMatcher::setMatcher(
        action, [this, alive = std::weak_ptr<bool>(m_alive), action](std::uint32_t sym, std::uint32_t modifiers) {
          const auto locked = alive.lock();
          if (!locked || !*locked)
            return false;
          if (action == KeybindAction::TabPrevious) {
            const std::uint32_t mods = modifiers & (KeyMod::Ctrl | KeyMod::Shift | KeyMod::Alt | KeyMod::Super);
            if ((sym == XKB_KEY_ISO_Left_Tab && (mods == 0U || mods == KeyMod::Shift))
                || (sym == XKB_KEY_Tab && mods == KeyMod::Shift))
              return true;
          } else if (action == KeybindAction::TabNext) {
            const std::uint32_t mods = modifiers & (KeyMod::Ctrl | KeyMod::Shift | KeyMod::Alt | KeyMod::Super);
            if (sym == XKB_KEY_Tab && mods == 0U)
              return true;
          }
          return m_configService.matchesKeybind(action, sym, modifiers);
        }
    );
  }
  Input::setValidateKeyMatcher([this,
                                alive = std::weak_ptr<bool>(m_alive)](std::uint32_t sym, std::uint32_t modifiers) {
    const auto locked = alive.lock();
    if (locked && *locked && m_configService.matchesKeybind(KeybindAction::Validate, sym, modifiers))
      return true;
    const std::uint32_t mods = modifiers & (KeyMod::Ctrl | KeyMod::Shift | KeyMod::Alt | KeyMod::Super);
    return mods == 0U && (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter);
  });
  Input::setTextClipboard(m_textClipboard.get());
  Input::setReadlineShortcutsEnabled(m_settings.readlineShortcuts());
}

void FileManager::uninstallInputHooks() {
  if (g_activeInputHooksOwner != this)
    return;
  g_activeInputHooksOwner = nullptr;
  for (const auto action : kManagedKeybindActions)
    KeybindMatcher::setMatcher(action, {});
  Input::setValidateKeyMatcher({});
  Input::setTextClipboard(nullptr);
}

FileManager::~FileManager() {
  m_workspace.resetFolderColumns();
  m_columnMetadata.reset();
  *m_alive = false;
  m_navigation.cancelListing();
  m_wastebinMaintenance.shutdown();
  m_networkDiscovery.shutdown();
  m_shareOpener.shutdown();
  uninstallInputHooks();
  m_operations.shutdown();
  m_checksumDialog.dismiss();
  m_helpDialog.dismiss();
  if (m_patternDropdown)
    m_patternDropdown->closeSelectDropdown();
  m_menuAnimations.cancelAll();
  m_tabBar.detachUi();
  m_menus.closeContextMenu();
  m_transfers.shutdown();
  m_clipboard.shutdown();
  m_customSearches.forceCloseImmediate();
  m_modalDialog.forceCloseImmediate();
  m_launcher.closeApplicationPicker();
  if (m_destinationPicker) {
    m_destinationPicker->closeFileDialogWithoutResult();
    FileDialog::cancelIfPending();
    FileDialog::setPresenter(nullptr);
    m_destinationPicker.reset();
  }
  m_places.shutdown();
  m_protectedFiles.shutdown();
  m_pathCache.cancel();
  m_tabs.shutdownAll();
  m_dispatcher.setTextInputContext(nullptr, nullptr);
  m_dispatcher.setSceneRoot(nullptr);
  if (m_window.surface())
    m_window.surface()->setSceneRoot(nullptr);
  m_selection.shutdown();
  m_status.resetSelectionSize();
  releaseSearchThumbnails();
  m_preview.detach();
  TooltipManager::instance().shutdown();
  m_renderContext.cleanup();
  m_sharedContext.cleanup();
}

int FileManager::run() {
  setDiskLogLevel(m_settings.diskLogLevel());
  Logger("files").info("Nythera Files {} starting (pid={})", NYTHERA_VERSION, static_cast<int>(::getpid()));
  installInputHooks();
  std::setlocale(LC_ALL, "");
  std::setlocale(LC_NUMERIC, "C");
  i18n::Service::instance().init();
  Style::setRtl(i18n::Service::instance().rtl());
  m_configService.addReloadCallback(
      [this] {
        Input::setReadlineShortcutsEnabled(m_settings.readlineShortcuts());
        m_appearance.applyThemeAndAppearance();
        IconResolver::invalidateThemeContent();
        if (auto* grid = m_workspace.activeGrid())
          grid->notifyDataChanged();
        m_places.markDirty(false);
        m_tabBar.updateTheme();
        m_window.updateAdminHeaderUi();
        m_modalDialog.updateTheme();
        m_customSearches.updateTheme();
        if (m_settingsWindow)
          m_settingsWindow->updateTheme();
        if (m_root)
          m_root->setFill(colorSpecFromRole(
              ColorRole::SurfaceContainerLow,
              detachedPanelBackgroundOpacityForTransparencyMode(m_settings.transparencyMode())
          ));
        if (m_window.surface())
          m_window.surface()->requestLayout();
        if (m_modalDialog.isOpen())
          m_modalDialog.requestLayout();
        m_customSearches.requestLayoutIfOpen();
      },
      "file-manager-theme"
  );
  m_settings.setReloadCallback([this](const toml::table& previous) { applyFilesPreferences(previous); });
  applyThumbnailLimits();
  m_operations.setTransferVerification(
      m_settings.verifyTransferChecksums() ? std::optional(m_settings.transferChecksumAlgorithm()) : std::nullopt
  );
  m_operations.setTransferReportAction([this](const auto& operation, auto action) {
    handleTransferReportAction(operation, action);
  });
  m_operations.setUndoRedoEnabled(m_settings.undoRedoEnabled());
  m_operations.setUndoHistoryLimit(static_cast<std::size_t>(m_settings.undoHistoryLimit()));
  syncRelativeTimeRefreshTimer();
  m_wastebinMaintenance.sync(true, false);
  m_themeService.setResolvedCallback([this](const nythera::theme::GeneratedPalette& generated, std::string_view) {
    m_appearance.applyFilesPalette(generated);
  });
  m_appearance.applyThemeAndAppearance();
  m_wayland.setNativeDataTransfer(&m_transfer);
  m_wayland.setTextInputService(&m_textInputService);
  m_input.bindKeyboardFocus();
  m_transfers.setupDragHandlers();
  m_wayland.connect();
  m_transfer.setDragIconResources(m_wayland.compositor(), m_wayland.shm());
  if (!m_wayland.hasXdgShell() || m_wayland.compositor() == nullptr || m_wayland.shm() == nullptr)
    throw std::runtime_error("Wayland compositor, shm, and xdg-shell are required");
  m_sharedContext.initialize(m_wayland.display());
  m_renderContext.initialize(m_sharedContext);
  m_renderContext.setTextFontFamily(m_settings.effectiveFontFamily());
  m_renderContext.setTextBaseDirection(i18n::Service::instance().rtl());
  TooltipManager::instance().initialize(m_wayland, &m_configService, &m_renderContext);
  TooltipManager::instance().setFreshHoverPolicy([this] {
    return m_menus.hasOpenPopup()
        || (m_patternDropdown && m_patternDropdown->isSelectDropdownOpen())
        || m_transfers.isDraggingFiles()
        || m_places.gestureActive()
        || m_transfers.isDragPending()
        || m_tabBar.gestureActive()
        || m_window.resizingSidebar()
        || (m_modalDialog.isOpen()
            && (!activeModalDialog().hoverTooltipsEnabled() || activeModalDialog().pointerCaptured()))
        || (m_destinationPicker && m_destinationPicker->isOpen())
        || (!m_modalDialog.isOpen() && m_dispatcher.pointerCaptured())
        || (m_workspace.activeGrid() && m_workspace.activeGrid()->rubberBandActive());
  });
  m_dispatcher.setHoverChangeCallback([this](InputArea*, InputArea* next) {
    if (m_window.surface() && !activeModalDialog().hoverTooltipsEnabled())
      TooltipManager::instance().onHoverChange(
          next, m_window.surface()->xdgSurface(), m_wayland.outputForSurface(m_window.surface()->wlSurface())
      );
  });
  m_dispatcher.setFocusChangeCallback([this](InputArea* previous, InputArea* next) {
    InputArea* gridArea = m_workspace.activeGrid() ? m_workspace.activeGrid()->focusArea() : nullptr;
    if (next != nullptr && next != gridArea) {
      if (auto* scroll = findEnclosingScrollView(next))
        scrollNodeIntoScrollView(*scroll, nullptr, *next, Style::spaceSm);
    }
    if (m_workspace.activeGrid() != nullptr && (previous == gridArea || next == gridArea)) {
      if (next == gridArea && m_wayland.lastInputSource() == WaylandSeat::InputSource::Keyboard)
        m_selection.setFocusVisible(true);
      else if (next != gridArea)
        m_selection.setFocusVisible(false);
      m_workspace.activeGrid()->notifyDataChanged();
      if (m_window.surface())
        m_window.surface()->requestRedraw();
    }
  });
  m_window.initialize(
      [this] { return handleWindowCloseRequest(); },
      [this] {
        m_networkDiscovery.cancel();
        saveWindowSessionState();
        m_instanceRetryTimer.stop();
        m_instanceCoordinator.stop();
        m_fileManagerBus.stop();
        m_customSearches.forceCloseImmediate();
        if (m_modalDialog.isOpen())
          m_modalDialog.forceCloseImmediate();
        m_windowOpen = false;
        if (!m_operations.active())
          m_tabs.shutdownAll();
        if (m_destinationPicker) {
          m_destinationPicker->closeFileDialogWithoutResult();
          FileDialog::cancelIfPending();
        }
        if (m_propertiesWindow)
          m_propertiesWindow->close();
        if (m_settingsWindow)
          m_settingsWindow->close();
        cancelFileGesture();
        TooltipManager::instance().forceDestroy();
        m_places.cancelCapacityQueries();
        m_menus.closeAll();
        struct MainCloseRequest {
          FileManager* self;
          std::weak_ptr<bool> alive;
        };
        g_idle_add(
            [](gpointer context) -> gboolean {
              std::unique_ptr<MainCloseRequest> request(static_cast<MainCloseRequest*>(context));
              const auto locked = request->alive.lock();
              if (!locked || !*locked)
                return G_SOURCE_REMOVE;
              auto* self = request->self;
              self->m_dispatcher.setSceneRoot(nullptr);
              self->releaseSearchThumbnails();
              self->m_preview.onSurfaceDestroyed();
              if (self->m_window.surface()) {
                self->m_window.surface()->setSceneRoot(nullptr);
                self->m_window.destroySurface();
              }
              self->m_workspace.detachSplitWorkspace();
              self->m_places.detachUi();
              self->m_menus.detachUi();
              self->m_tabBar.detachUi();
              self->m_transfers.detachUi();
              if (self->m_patternDropdown)
                self->m_patternDropdown->closeSelectDropdown();
              self->m_patternBar.detach();
              self->m_status.resetSelectionSize();
              self->m_navigation.detachUi();
              self->m_root.reset();
              self->m_patternDropdown.reset();
              self->syncProgressWindow();
              self->m_window.detachUi();

              self->m_searchBarController.detachUi();
              self->m_status.clearWidgets();
              if (!self->m_operations.active() && self->m_clipboard.pendingClipboardReads() == 0)
                self->m_running = false;
              return G_SOURCE_REMOVE;
            },
            new MainCloseRequest{this, m_alive}
        );
      },
      [this](bool update, bool layout) { prepareFrame(update, layout); }
  );
  m_dispatcher.setTextInputContext(m_window.surface()->wlSurface(), &m_textInputService);

  struct InitialScanRequest {
    FileManager* self;
    std::weak_ptr<bool> alive;
  };
  g_idle_add_full(
      G_PRIORITY_DEFAULT_IDLE,
      +[](gpointer data) -> gboolean {
        std::unique_ptr<InitialScanRequest> req(static_cast<InitialScanRequest*>(data));
        if (const auto locked = req->alive.lock(); locked && *locked && req->self->m_windowOpen)
          (void)req->self->m_networkDiscovery.startInitialScan();
        return G_SOURCE_REMOVE;
      },
      new InitialScanRequest{this, m_alive}, nullptr
  );

  m_preview.subscribeToThumbnails([this] {
    if (m_propertiesWindow)
      m_propertiesWindow->requestThumbnailUpdate();
  });

  m_pickerHosts.registerHost(
      [this](wl_surface* surface) -> std::optional<LayerPopupParentContext> {
        auto* parent = m_window.surface();
        if (m_settingsWindow && m_settingsWindow->wlSurface() == surface)
          parent = m_settingsWindow->surface();
        else if (activeModalDialog().ownsSurface(surface))
          parent = activeModalDialog().surface();
        if (!parent || surface != parent->wlSurface())
          return std::nullopt;
        return LayerPopupParentContext{
            .surface = surface,
            .xdgSurface = parent->xdgSurface(),
            .xdgToplevel = parent->xdgToplevel(),
            .output = m_wayland.outputForSurface(surface),
            .width = parent->width(),
            .height = parent->height()
        };
      },
      {}, {},
      [this] -> std::optional<LayerPopupParentContext> {
        if (activeModalDialog().isOpen())
          return m_pickerHosts.contextForSurface(activeModalDialog().wlSurface());
        return m_window.surface() ? m_pickerHosts.contextForSurface(m_window.surface()->wlSurface()) : std::nullopt;
      }
  );
  m_destinationPicker = std::make_unique<FileDialogPopup>();
  m_destinationPicker->initialize(m_wayland, m_configService, m_renderContext, m_pickerHosts, m_pickerThumbnails);
  FileDialog::setPresenter(m_destinationPicker.get());
  m_menus.initializePopups(m_configService, m_pickerHosts);

  m_input.bindWindowEvents();
  restoreWindowTabs();
  m_navigation.navigate(activeSession().path(), false);
  if (!m_recentActivity.storagePath().empty()) {
    (void)m_settingsFileWatcher.watch(
        m_recentActivity.storagePath(),
        [this] {
          if (m_windowOpen && m_settings.recentActivityEnabled() && activeSession().browsingRecent())
            enumerate(activeSession().path());
        },
        FileWatcher::WatchTrigger::WriteCompleted
    );
  }
  startInstanceCoordinator();
  startFileManagerBus();
  if (!m_instanceCoordinator.listening() && !filemanager::InstanceCoordinator::defaultSocketPath().empty()) {
    m_instanceRetryTimer.startRepeating(std::chrono::seconds(1), [this] {
      startInstanceCoordinator();
      if (m_instanceCoordinator.listening())
        m_instanceRetryTimer.stop();
    });
  }
  m_settings.setProblemCallback(filemanager::notifyInvalidConfiguration);
  m_settings.setManualReloadCallback(filemanager::notifyConfigurationReloaded);
  TimerPollSource timers;
  KeyRepeatPollSource keyRepeat(m_wayland);
  MainLoop loop(
      m_wayland,
      [this, &timers, &keyRepeat] {
        return std::vector<PollSource*>{&m_gioPollSource,
                                        &m_configPollSource,
                                        &m_settings,
                                        &m_pickerThumbnails,
                                        &timers,
                                        &keyRepeat,
                                        &m_transfer,
                                        &m_instanceCoordinator,
                                        &m_settingsFileWatchSource};
      },
      [this] { return !m_running && !m_transfer.ownsSelection() && !m_transfer.busy(); },
      [this] {
        if (m_destinationPicker) {
          m_destinationPicker->closeFileDialogWithoutResult();
          FileDialog::cancelIfPending();
        }
        m_launcher.closeApplicationPicker();
        m_tabBar.detachUi();
        cancelFileGesture();
        TooltipManager::instance().forceDestroy();
        m_dispatcher.setTextInputContext(nullptr, nullptr);
        m_dispatcher.setSceneRoot(nullptr);
        m_customSearches.forceCloseImmediate();
        m_modalDialog.forceCloseImmediate();
        m_progressWindow.close();
        if (m_window.surface()) {
          m_window.surface()->setSceneRoot(nullptr);
          m_window.destroySurface();
        }
      },
      [this] { m_running = false; }
  );
  loop.run();
  Logger("files").info("Nythera Files shutting down cleanly");
  flushLogFile();
  return 0;
}

void FileManager::restoreWastebinSelection(bool chooseDestination) {
  const auto& session = activeSession();
  if (!session.browsingTrash() || !m_windowOpen)
    return;
  if (m_places.hasActiveDeviceOperations()) {
    setStatus("Wait for the device operation to finish");
    return;
  }
  if (std::ranges::any_of(m_operations.operations(), [](const auto& operation) {
        return operation.kind == FileOperationManager::Kind::EmptyWastebin && !operation.finished;
      })) {
    setStatus("Wait for Wastebin emptying to finish");
    return;
  }
  std::vector<std::string> uris;
  for (const auto& path : selectedPaths()) {
    const auto found = session.trashUris().find(path);
    if (found == session.trashUris().end()) {
      setStatus("A selected Wastebin item is no longer available; refresh the view");
      return;
    }
    uris.push_back(found->second);
  }
  if (uris.empty())
    return;
  if (!chooseDestination) {
    m_operations.restore(std::move(uris));
    return;
  }
  FileDialogOptions options{
      .mode = FileDialogMode::SelectFolder, .startDirectory = g_get_home_dir(), .title = "Restore to…"
  };
  const std::weak_ptr<bool> alive = m_alive;
  if (!FileDialog::open(
          std::move(options), [this, alive, tabId = activeTab().id, uris = std::move(uris)](auto destination) mutable {
            const auto locked = alive.lock();
            if (!locked || !*locked || !m_windowOpen || !destination)
              return;
            if (const auto* tab = m_tabs.findTab(tabId); tab && !tab->hasActiveAdminSession())
              m_operations.restore(std::move(uris), destination->string());
          }
      ))
    setStatus("Could not open the destination picker");
}

void FileManager::confirmTrashSelection() {
  const auto& tab = activeTab();
  const auto& session = tab.session;
  if (session.browsingTrash())
    return;
  if (!tab.capabilities().canMutate || !tab.capabilities().canTrash) {
    setStatus(tab.mutationUnavailableMessage());
    return;
  }
  auto targets = selectedOperationPaths();
  if (targets.empty())
    return;
  if (!m_settings.confirmMoveToWastebin()) {
    m_operations.trash(std::move(targets));
    return;
  }
  std::string message;
  if (targets.size() == 1) {
    const auto name = std::filesystem::path(targets.front()).filename().string();
    message = "Move \"" + filemanager::sanitizeFilenameForDisplay(name) + "\" to Wastebin?";
  } else {
    message = std::format("Move {} selected items to Wastebin?", targets.size());
  }
  showDialog(
      "Move to Wastebin?", std::move(message),
      {{"Cancel", 0, filemanager::DialogChoiceStyle::Cancel},
       {"Move to Wastebin", 1, filemanager::DialogChoiceStyle::Destructive}},
      [this, tabId = tab.id, targets = std::move(targets)](int response) mutable {
        const auto* origin = m_tabs.findTab(tabId);
        if (response != 1
            || !origin
            || origin->session.browsingTrash()
            || !origin->capabilities().canMutate
            || !origin->capabilities().canTrash)
          return;
        m_operations.trash(std::move(targets));
      }
  );
}

void FileManager::confirmEmptyWastebin() {
  if (!m_windowOpen)
    return;
  if (m_operations.active() || m_places.hasActiveDeviceOperations()) {
    setStatus("Wait for the current operation to finish before emptying Wastebin");
    return;
  }
  if (!m_settings.confirmEmptyWastebin()) {
    emptyWastebinAfterConfirmation(activeTab().id, 1);
    return;
  }
  showDialog(
      "Empty Wastebin?",
      "Permanently delete all items in Wastebin, including Wastebins on mounted filesystems?\n\n"
      "This cannot be undone. These items cannot be restored from Wastebin afterwards.",
      {{"Cancel", 0, filemanager::DialogChoiceStyle::Cancel},
       {"Empty Wastebin", 1, filemanager::DialogChoiceStyle::Destructive}},
      [this, id = activeTab().id](int response) { emptyWastebinAfterConfirmation(id, response); }, nullptr,
      filemanager::DialogStyle::Warning
  );
}

void FileManager::emptyWastebinAfterConfirmation(filemanager::TabId originatingTab, int response) {
  if (response != 1 || !m_windowOpen || !m_tabs.findTab(originatingTab))
    return;
  if (m_operations.active() || m_places.hasActiveDeviceOperations())
    setStatus("Wait for the current operation to finish before emptying Wastebin");
  else
    m_operations.emptyWastebin(true);
}

void FileManager::pinPlace(const std::filesystem::path& path) {
  auto& tab = activeTab();
  if (!tab.administratorBrowsing) {
    m_places.savePlace(path);
    return;
  }
  const auto generation = tab.adminSession.sessionGeneration();
  (void)tab.adminSession.statInfoAsync(
      path, true,
      [this, alive = std::weak_ptr<bool>(m_alive), path, id = tab.id,
       generation](bool ok, const auto& record, auto, const std::string&) {
        const auto token = alive.lock();
        if (!token || !*token)
          return;
        const auto* origin = m_tabs.findTab(id);
        if (!m_windowOpen
            || !origin
            || !origin->hasActiveAdminSession()
            || origin->adminSession.sessionGeneration() != generation)
          return;
        if (ok && record.exists && record.isDir)
          m_places.savePlace(path, true);
        else if (origin->active)
          setStatus("This folder is unavailable");
      }
  );
}

void FileManager::confirmPermanentDelete() {
  const auto& tab = activeTab();
  const auto& session = tab.session;
  if (!tab.capabilities().canMutate) {
    setStatus(tab.mutationUnavailableMessage());
    return;
  }
  auto targets = selectedOperationPaths();
  if (targets.empty())
    return;
  if (session.browsingTrash()) {
    std::vector<std::string> uris;
    for (const auto& path : targets) {
      const auto item = session.trashUris().find(path);
      if (item == session.trashUris().end()) {
        setStatus("A selected Wastebin item is no longer available; refresh the view");
        return;
      }
      if (!item->second.starts_with("smb://"))
        return;
      uris.push_back(item->second);
    }
    const auto prompt = filemanager::permanentDeletePrompt(targets, targets.size());
    showDialog(
        "Permanently delete?", prompt,
        {{"Cancel", 0, filemanager::DialogChoiceStyle::Cancel},
         {"Delete", 1, filemanager::DialogChoiceStyle::Destructive}},
        [this, uris = std::move(uris)](int response) mutable {
          if (response == 1 && m_windowOpen)
            m_operations.removeWastebinItems(std::move(uris));
        },
        nullptr, filemanager::DialogStyle::Warning
    );
    return;
  }
  const auto prompt = filemanager::permanentDeletePrompt(targets, targets.size());
  showDialog(
      "Permanently delete?", prompt,
      {{"Cancel", 0, filemanager::DialogChoiceStyle::Cancel},
       {"Delete", 1, filemanager::DialogChoiceStyle::Destructive}},
      [this, tabId = tab.id, admin = tab.administratorBrowsing, generation = tab.adminSession.sessionGeneration(),
       navigation = session.navigationGeneration(), targets = std::move(targets)](int response) mutable {
        auto* origin = m_tabs.findTab(tabId);
        if (response != 1 || !origin || origin->administratorBrowsing != admin)
          return;
        if (!admin) {
          if (origin->capabilities().canMutate)
            m_operations.removePermanently(std::move(targets));
          return;
        }
        if (!origin->hasActiveAdminSession()
            || origin->adminSession.sessionGeneration() != generation
            || origin->session.navigationGeneration() != navigation)
          return;
        if (!origin->session.loading()) {
          if (!origin->capabilities().canMutate)
            setStatus("The folder is no longer writable.");
          else if (!m_operations.removePermanently(std::move(targets), filemanager::adminOperationContext(origin)))
            setStatus("Wait for the current Administrator operation to finish");
          return;
        }
        // A refresh temporarily clears the directory writability cache. Ask the
        // authenticated helper for current access before using the confirmed paths.
        const auto directory = origin->session.path();
        const auto alive = std::weak_ptr<bool>(m_alive);
        if (!origin->adminSession.statInfoAsync(
                directory, true,
                [this, alive, tabId, generation, navigation, directory, targets = std::move(targets)](
                    bool ok, const filemanager::AdminStatRecord& record, filemanager::AdminStatusCode,
                    const std::string& reason
                ) mutable {
                  const auto token = alive.lock();
                  if (!token || !*token)
                    return;
                  auto context = filemanager::adminOperationContext(m_tabs.findTab(tabId));
                  if (!context
                      || !context->active
                      || context->origin.sessionGeneration != generation
                      || context->origin.navigation != navigation
                      || context->origin.directory != directory)
                    return;
                  if (!ok || !record.exists || !record.isDir || !record.writable) {
                    setStatus(reason.empty() ? "The folder is no longer writable." : reason);
                    return;
                  }
                  context->canMutate = true;
                  if (!m_operations.removePermanently(std::move(targets), context))
                    setStatus("Wait for the current Administrator operation to finish");
                }
            ))
          setStatus("Could not verify access for the Administrator operation");
      },
      nullptr, filemanager::DialogStyle::Warning
  );
}

filemanager::SettingsWindow& FileManager::settingsWindow() {
  if (!m_settingsWindow) {
    m_settingsWindow = std::make_unique<filemanager::SettingsWindow>(
        m_wayland, m_renderContext, m_configService, m_settings, m_runtimeState,
        filemanager::SettingsWindow::Callbacks{
            .onPreferencesChanged = [this](const toml::table& previous) { applyFilesPreferences(previous); },
            .onSearchSettingsChanged =
                [this](const filemanager::SearchSettings& previous) { refreshSearchSettings(previous); },
            .onManageCustomSearches = [this] { m_customSearches.manageCustomSearches(); },
            .onEditCustomSearch = [this](
                                      std::optional<filemanager::CustomSearch> profile
                                  ) { m_customSearches.editCustomSearch(std::move(profile)); },
            .onManageCache =
                [this](auto cache, bool clear, auto reply) { manageCache(cache, clear, std::move(reply)); },
            .onDependenciesRefreshed =
                [this](const auto&) {
                  m_searchBarController.refreshContentBackends();
                  for (const auto& tab : m_tabs.tabs())
                    configureSearchBackend(tab->session);
                  m_searchBarController.syncUi();
                  m_preview.syncSelectionDependencyHint();
                },
            .onExportTheme =
                [this](const auto& path, std::string& error) { return m_appearance.exportTheme(path, error); },
            .onPickColor = [this](
                               std::string title, Color color, std::function<void(Color)> apply
                           ) { showPreferenceColorPicker(std::move(title), color, std::move(apply)); },
            .onClearRecentHistory =
                [this] {
                  if (!m_recentActivity.update([](auto& store) { return store.clearHistory(); }))
                    return false;
                  m_places.markDirty();
                  if (activeSession().browsingRecent())
                    enumerate(activeSession().path());
                  return true;
                },
            .onClearSearchHistory =
                [this] { return m_searchHistory.update([](auto& store) { return store.clear(); }); },
            .editCustomTool = [this](
                                  auto* parent, auto tool, auto save
                              ) { m_integrationDialogs.editCustomTool(parent, tool, std::move(save)); },
            .manageAssociations =
                [this](auto* parent, auto save) { m_integrationDialogs.manageAssociations(parent, std::move(save)); },
            .editCustomAction = [this](
                                    auto* parent, auto id, auto save
                                ) { m_customActionDialog.edit(parent, std::move(id), std::move(save)); },
            .removeCustomAction = [this](
                                      auto* parent, auto id, auto save
                                  ) { m_customActionDialog.remove(parent, std::move(id), std::move(save)); },
            .editContextMenu =
                [this](auto* parent, auto menu, auto save) { m_contextMenuDialog.edit(parent, menu, std::move(save)); },
            .openDirectory =
                [this](const auto& directory) {
                  if (openFolderInNewTab(directory, true) == filemanager::kInvalidTabId)
                    return false;
                  if (m_window.surface())
                    m_wayland.activateSurface(m_window.surface()->wlSurface());
                  return true;
                },
            .openTemplatesDirectory = [this] -> std::string {
              std::error_code error;
              const auto directory = filemanager::document_templates::ensureUserDirectory(error);
              if (error)
                return "Could not open the Templates folder: " + error.message();
              if (directory.empty())
                return "The XDG Templates folder is disabled.";
              if (openFolderInNewTab(directory, true) == filemanager::kInvalidTabId)
                return "Could not open the Templates folder.";
              if (m_window.surface())
                m_wayland.activateSurface(m_window.surface()->wlSurface());
              return {};
            },
        }
    );
  }
  return *m_settingsWindow;
}

void FileManager::openPreferences() {
  if (!settingsWindow().open(m_window.surface()))
    setStatus("Could not open Settings window");
}

void FileManager::openOptionalDependencies() {
  auto& window = settingsWindow();
  if (window.open(m_window.surface()))
    window.showOptionalDependencies();
  else
    setStatus("Could not open Settings window");
}

void FileManager::openProperties(const std::filesystem::path& path) {
  if (activeSession().browsingArchive()) {
    showArchiveMemberProperties(path);
    return;
  }
  if (!activeTab().capabilities().canOpenProperties) {
    setStatus("Properties is unavailable in Administrator Mode");
    return;
  }
  if (!m_propertiesWindow)
    m_propertiesWindow = std::make_unique<PropertiesWindow>(
        m_wayland, m_renderContext, m_settings, m_runtimeState, m_operations, m_pickerThumbnails,
        [this](std::string text) { writeDesktopClipboard(std::move(text), "text/plain;charset=utf-8"); }
    );
  PropertiesWindow::AdministratorTab administrator;
  if (activeTab().administratorBrowsing)
    administrator = [this, id = activeTab().id] { return m_tabs.findTab(id); };
  const auto selected = activeTab().selectedPathsOrdered();
  std::vector<std::filesystem::path> selection;
  selection.reserve(selected.size());
  for (const auto& item : selected)
    selection.emplace_back(item);
  const bool opened = selection.size() > 1
      ? m_propertiesWindow->openSelection(selection, m_window.surface(), std::move(administrator))
      : m_propertiesWindow->open(path, m_window.surface(), std::move(administrator));
  if (!opened)
    setStatus("Could not open Properties window");
}

void FileManager::applyFilesPreferences(const toml::table& previous) {
  m_integrationDialogs.onPreferencesChanged();
  const auto& current = m_settings.preferences();
  const auto changed = [&](std::string_view key) { return previous["files"][key] != current["files"][key]; };
  if (changed("log_level")) {
    setDiskLogLevel(m_settings.diskLogLevel());
    Logger("files").info("Disk logging level set to {}", logLevelName(m_settings.diskLogLevel()));
  }
  if (changed("fzf_search") || changed("search_default_mode")) {
    for (const auto& tab : m_tabs.tabs()) {
      if (tab->session.searchOpen())
        configureSearchBackend(tab->session);
    }
    syncSearchUi();
  }
  if (changed("search_default_scope") || changed("search_default_custom_scope")) {
    const auto& searchSettings = m_settings.searchSettings();
    const auto [selection, profile] = defaultSearchSelection();
    for (const auto& tab : m_tabs.tabs()) {
      if (tab->session.searchOpen() && !tab->session.search().active()) {
        tab->session.configureSearchScope(
            selection, profile, searchSettings.exclusions, searchSettings.standardOptions,
            m_settings.globalSearchPolicy()
        );
      }
    }
    syncSearchUi();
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
      std::optional<filemanager::CustomSearch> profile;
      if (selection.scope == filemanager::SearchScope::Custom) {
        const auto found =
            std::ranges::find(searchSettings.profiles, selection.profile, &filemanager::CustomSearch::name);
        if (found != searchSettings.profiles.end())
          profile = *found;
      }
      tab->session.configureSearchScope(
          std::move(selection), std::move(profile), searchSettings.exclusions, searchSettings.standardOptions, policy
      );
    }
    syncSearchUi();
  }
  if (changed("search_thumbnail_policy")) {
    m_searchThumbnails.clear();
    if (auto* grid = m_workspace.activeGrid())
      grid->notifyDataChanged();
    if (m_window.surface())
      m_window.surface()->requestLayout();
  }
  if (changed("search_history_enabled"))
    syncSearchUi();
  if (changed("search_history_retention"))
    m_searchHistory.setRetention(m_settings.searchHistoryRetention());
  if (changed("readline_shortcuts"))
    Input::setReadlineShortcutsEnabled(m_settings.readlineShortcuts());
  if (previous["theme"] != current["theme"]
      || changed("font_family")
      || changed("icon_theme")
      || changed("animations_enabled")
      || changed("animation_speed")
      || changed("haze_enabled")
      || changed("branding_mode")) {
    m_appearance.applyThemeAndAppearance();
    m_places.markDirty();
    m_tabBar.updateTheme();
    m_window.updateAdminHeaderUi();
    m_modalDialog.updateTheme();
    if (m_settingsWindow)
      m_settingsWindow->updateTheme();
    if (auto* grid = m_workspace.activeGrid())
      grid->notifyDataChanged();
    if (m_root)
      m_root->setFill(colorSpecFromRole(
          ColorRole::SurfaceContainerLow,
          detachedPanelBackgroundOpacityForTransparencyMode(m_settings.transparencyMode())
      ));
    if (m_window.surface())
      m_window.surface()->requestLayout();
  }
  m_navigation.applyAddressPreferences(changed("address_bar_mode"), changed("address_bar_style"));
  if (changed("recent_retention"))
    m_recentActivity.setRetention(m_settings.recentRetention());
  if (activeSession().browsingRecent() && (changed("recent_activity_enabled") || changed("recent_retention")))
    enumerate(activeSession().path());
  if (changed("show_places_personal")
      || changed("show_places_devices")
      || changed("show_places_network")
      || changed("show_places_capacity")
      || changed("recent_activity_enabled")
      || changed("show_recent_sidebar")
      || changed("show_frequent_locations")
      || changed("frequent_locations_count")
      || changed("recent_retention")) {
    m_places.markDirty(true);
    if (m_window.surface())
      m_window.surface()->requestLayout();
  }
  if (changed("admin_mode_enabled") && !m_settings.adminModeEnabled()) {
    m_menus.closeAll();
    for (const auto& tab : m_tabs.tabs()) {
      if (tab->administratorBrowsing || tab->hasActiveAdminSession()) {
        finishAdministratorMode(tab->id, "Administrator Mode is disabled in Settings.", /*modeDisabled=*/true);
      } else if (tab->adminSession.cancelAuthentication()) {
        constexpr auto message = "Administrator Mode is disabled in Settings.";
        if (tab->active)
          setStatus(message);
        else
          tab->lastStatusMessage = message;
      }
    }
  }
  if (changed("admin_inactivity_timeout_seconds")) {
    const int timeoutSeconds = m_settings.adminInactivityTimeoutSeconds();
    for (const auto& tab : m_tabs.tabs()) {
      if (!tab->adminSession.hasCustomTimeoutForTesting())
        tab->adminSession.setInactivityTimeoutMs(static_cast<std::uint32_t>(timeoutSeconds) * 1000U);
    }
  }
  if (m_settingsWindow)
    m_settingsWindow->onPreferencesReloaded();
  if (changed("show_menu_bar")) {
    m_menus.loadInitialPreference();
    m_menus.syncResponsiveMenuBar(m_window.headerWidth());
  }
  if (changed("window_decorations"))
    m_window.syncWindowDecorations(true);
  if (m_propertiesWindow && (changed("metadata_scope") || changed("metadata_cache")))
    m_propertiesWindow->refreshExtendedMetadata();
  if (m_propertiesWindow && (changed("thumbnail_policy") || changed("thumbnail_max_file_mib")))
    m_propertiesWindow->requestThumbnailUpdate();
  if (changed("metadata_scope") || changed("metadata_cache") || changed("metadata_prefetch")) {
    m_columnMetadata.reset();
    for (const auto& tab : m_tabs.tabs())
      tab->session.clearColumnMetadata();
    if (auto* grid = m_workspace.activeGrid())
      grid->notifyDataChanged();
    if (m_window.surface())
      m_window.surface()->requestLayout();
  }
  if (changed("metadata_cache_mib"))
    m_columnMetadata.applyCacheBudget();
  if (changed("thumbnail_max_file_mib") || changed("thumbnail_cache_mib"))
    applyThumbnailLimits();
  if (changed("preview_mode") || changed("thumbnail_policy") || changed("thumbnail_max_file_mib")) {
    m_preview.rememberMode(m_settings.previewMode());
    if (changed("thumbnail_policy") || changed("thumbnail_max_file_mib")) {
      m_searchThumbnails.clear();
      if (auto* grid = m_workspace.activeGrid())
        grid->notifyDataChanged();
    }
    if (m_window.surface())
      m_window.surface()->requestLayout();
    if (m_preview.quickLookOpen())
      m_modalDialog.requestLayout();
  }
  if (changed("open_tabs_in_background"))
    m_openTabsInBackground = m_settings.openTabsInBackground();
  if (changed("always_show_tab_bar")) {
    m_alwaysShowTabBar = m_settings.alwaysShowTabBar();
    m_tabBar.markDirty();
    if (m_window.surface())
      m_window.surface()->requestLayout();
  }
  if (changed("saved_places") || changed("place_order") || changed("hidden_mounts"))
    m_places.reloadPreferences();
  if (changed("size_format")
      || changed("show_folder_item_count")
      || changed("date_format")
      || changed("date_custom_format")) {
    if (changed("show_folder_item_count") && !m_settings.showFolderItemCount()) {
      for (const auto& tab : m_tabs.tabs())
        tab->session.clearFolderCounts();
    }
    if (changed("date_format"))
      syncRelativeTimeRefreshTimer();
    if (auto* grid = m_workspace.activeGrid())
      grid->notifyDataChanged();
    updateStatusBar();
    if (changed("size_format"))
      m_places.markDirty(true);
    if (m_propertiesWindow && m_propertiesWindow->isOpen())
      m_propertiesWindow->refreshDisplayFormatting();
    if (m_window.surface())
      m_window.surface()->requestLayout();
  }
  if (changed("wastebin_auto_cleanup_enabled") || changed("wastebin_auto_cleanup_days"))
    m_wastebinMaintenance.sync(m_settings.wastebinAutoCleanupEnabled(), true);
  if (changed("verify_transfer_checksums") || changed("transfer_checksum_algorithm"))
    m_operations.setTransferVerification(
        m_settings.verifyTransferChecksums() ? std::optional(m_settings.transferChecksumAlgorithm()) : std::nullopt
    );
  if (changed("undo_redo_enabled"))
    m_operations.setUndoRedoEnabled(m_settings.undoRedoEnabled());
  if (changed("undo_history_limit"))
    m_operations.setUndoHistoryLimit(static_cast<std::size_t>(m_settings.undoHistoryLimit()));
  m_viewPreferences.applyFileViewPreferences(previous);
}

void FileManager::syncRelativeTimeRefreshTimer() {
  if (!nythera::files::dateTimeFormatNeedsPeriodicRefresh(m_settings.dateFormat())) {
    m_relativeTimeRefreshTimer.stop();
    return;
  }
  if (m_relativeTimeRefreshTimer.active())
    return;
  m_relativeTimeRefreshTimer.startRepeating(std::chrono::seconds(30), [this] {
    if (!m_windowOpen || m_quitting)
      return;
    if (m_workspace.activeGrid() && !m_workspace.activeListHeader().gridMode())
      m_workspace.activeGrid()->notifyDataChanged();
    if (m_propertiesWindow && m_propertiesWindow->isOpen())
      m_propertiesWindow->refreshDisplayFormatting();
    if (m_window.surface())
      m_window.surface()->requestLayout();
  });
}

void FileManager::launchNewWindow(const std::filesystem::path& path) {
  std::error_code pathError;
  const auto executable = std::filesystem::read_symlink("/proc/self/exe", pathError);
  if (pathError) {
    setStatus("Could not locate the Files executable");
    return;
  }
  const std::string executableText = executable.string();
  const std::string pathText = path.string();
  gchar* argv[] = {
      const_cast<gchar*>(executableText.c_str()), const_cast<gchar*>("--new-window"),
      const_cast<gchar*>(pathText.c_str()), nullptr
  };
  GError* error = nullptr;
  if (!g_spawn_async(nullptr, argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, &error)) {
    setStatus(error ? error->message : "Could not open a new window");
    g_clear_error(&error);
  }
}

void FileManager::activateSelected() {
  if (m_workspace.activeGrid() == nullptr)
    return;
  const auto& entries = activeSession().entries();
  const auto selected = m_workspace.activeGrid()->selectedIndex();
  if (!selected || *selected >= entries.size())
    return;
  activatePath(entries[*selected].absPath);
}

void FileManager::goToLinkTarget(const std::filesystem::path& link) {
  auto& tab = activeTab();
  if (tab.session.browsingTrash())
    return;
  const auto& entries = tab.session.entries();
  const auto entry = std::ranges::find(entries, link, &FileEntry::absPath);
  if (entry == entries.end() || !entry->isSymlink)
    return;
  const auto target = filemanager::resolveLinkTarget(link);
  if (!target) {
    setStatus("The link target is unavailable");
    return;
  }
  if (target->directory) {
    m_navigation.navigate(target->path);
    return;
  }

  // Navigation clears the prior selection before its asynchronous listing.
  m_navigation.navigate(target->path.parent_path(), true, target->path.filename().native());
  tab.selectSingle(target->path);
  tab.selectionPathToReveal = target->path;
}

void FileManager::activatePath(const std::filesystem::path& path) {
  auto& tab = activeTab();
  const auto& session = tab.session;
  const auto found = std::ranges::find(session.entries(), path, &FileEntry::absPath);
  if (found == session.entries().end())
    return;
  const auto& entry = *found;
  if (session.browsingSmbServer()) {
    m_navigation.openNetworkDestination({
        .protocol = net::discovery::FilesystemProtocol::Smb,
        .label = entry.name,
        .uri = entry.absPath.native(),
        .mountedPath = {},
    });
    return;
  }
  if (session.browsingArchive()) {
    if (entry.isDir)
      m_navigation.navigateLocation({session.path(), entry.absPath.native()});
    else
      openArchiveMember(entry.absPath, false);
    return;
  }
  const bool nativeArchive = filemanager::canBrowseArchive(tab, entry);
  if (m_launcher.openArchiveExternally(tab, entry, nativeArchive))
    return;
  if (nativeArchive) {
    tab.session.navigateLocation({entry.absPath, std::string{}}, true, {}, [this, id = tab.id, entry] {
      return activeTab().id == id && m_launcher.openArchiveExternally(activeTab(), entry, false, true);
    });
    return;
  }
  if (entry.isDir) {
    m_navigation.navigate(entry.absPath);
    return;
  }
  if (tab.administratorBrowsing && !filemanager::userCanReadPath(path)) {
    m_launcher.openProtectedFileWithDefault(tab.id, path);
    return;
  }
  if (session.browsingTrash() && !session.trashUris().contains(entry.absPath.string())) {
    setStatus("This Wastebin item is no longer available; refresh the view");
    return;
  }
  g_autoptr(GFile) file = session.browsingTrash()
      ? g_file_new_for_uri(session.trashUris().at(entry.absPath.string()).c_str())
      : g_file_new_for_path(entry.absPath.c_str());
  std::function<void()> onSuccess;
  if (m_settings.recentActivityEnabled()
      && !session.browsingTrash()
      && !tab.hasActiveAdminSession()
      && !tab.administratorBrowsing)
    onSuccess = [this, path] { recordFileOpen(path); };
  m_launcher.launchFileUri(tab.id, file, {}, std::move(onSuccess));
}

void FileManager::togglePatternSelection() {
  auto& tab = activeTab();
  if (tab.patternSelection.isOpen()) {
    closePatternSelection();
    return;
  }
  if (!tab.canSelectByPattern() || !m_workspace.activeGrid() || m_inlineEdit.renaming() || m_input.hasActiveGesture())
    return;
  if (m_navigation.editingLocation())
    m_navigation.setLocationEditMode(false);
  tab.patternSelection.open(tab.session.path(), tab.selectedPaths(), tab.session.search().active());
  refreshPatternSelection();
  if (auto* input = m_patternBar.inputArea())
    m_dispatcher.setFocus(input);
}

void FileManager::closePatternSelection() {
  auto& pattern = activeTab().patternSelection;
  pattern.close();
  if (m_patternDropdown)
    m_patternDropdown->closeSelectDropdown();
  if (m_workspace.activeGrid() && m_patternBar.ownsFocus(m_dispatcher.focusedArea()))
    m_dispatcher.setFocus(m_workspace.activeGrid()->focusArea());
  m_patternBar.sync(pattern);
}

void FileManager::editPatternSelection(filemanager::PatternSelection::Options options) {
  auto& pattern = activeTab().patternSelection;
  if (!pattern.isOpen())
    return;
  pattern.setOptions(std::move(options));
  refreshPatternSelection();
}

void FileManager::refreshPatternSelection() {
  auto& tab = activeTab();
  m_patternBar.sync(tab.patternSelection);
  if (!tab.patternSelection.canApply())
    return;
  tab.applyPatternSelection();
  restoreSelection();
  if (auto* grid = m_workspace.activeGrid())
    grid->notifyDataChanged();
  updateSelectionSummary();
  if (m_window.surface())
    m_window.surface()->requestLayout();
}

void FileManager::updateSelectionSummary() {
  updateStatusBar();
  if (m_window.surface() && m_preview.paneVisible())
    m_window.surface()->requestLayout();
  if (m_preview.quickLookOpen())
    m_modalDialog.requestLayout();
}

bool FileManager::enterAdministratorMode(
    filemanager::TabId tabId, std::optional<std::filesystem::path> targetDirectory
) {
  auto* tab = m_tabs.findTab(tabId);
  if (tab == nullptr)
    return false;
  if (!m_settings.adminModeEnabled()) {
    if (tab->active)
      setStatus("Administrator Mode is disabled in Settings.");
    return false;
  }
  if (tab->session.browsingArchive()) {
    setStatus("Administrator Mode is unavailable inside archives");
    return false;
  }
  if (tab->session.browsingTrash() || (targetDirectory && filemanager::isTrashTabPath(*targetDirectory))) {
    if (tabId == m_tabs.activeTabId())
      setStatus("Administrator Mode is unavailable in Wastebin");
    return false;
  }
  if (tab->hasActiveAdminSession()) {
    if (targetDirectory && !targetDirectory->empty()) {
      tab->session.navigate(*targetDirectory, true);
      if (tabId == m_tabs.activeTabId()) {
        m_navigation.rebuildBreadcrumbs();
        updateNavigationControls();
        m_window.updateWindowTitle();
      }
      return true;
    }
    return false;
  }
  if (tab->adminSession.isAuthenticating()) {
    if (tabId == m_tabs.activeTabId())
      setStatus("Administrator authentication is already in progress for this tab");
    return false;
  }
  if (!tab->adminSession.hasCustomTimeoutForTesting()) {
    const int timeoutSeconds = m_settings.adminInactivityTimeoutSeconds();
    tab->adminSession.setInactivityTimeoutMs(static_cast<std::uint32_t>(timeoutSeconds) * 1000U);
  }
  const std::weak_ptr<bool> alive = m_alive;
  const bool started = tab->adminSession.startSessionAsync(
      [this, alive, tabId,
       targetDirectory = std::move(targetDirectory)](bool, const filemanager::AdminSessionStatus& status) {
        const auto locked = alive.lock();
        if (!locked || !*locked)
          return;
        const filemanager::TabId completedTabId = status.tabId != filemanager::kInvalidTabId ? status.tabId : tabId;
        auto* currentTab = m_tabs.findTab(completedTabId);
        if (currentTab == nullptr)
          return;
        if (status.state == filemanager::AdminSessionState::Active) {
          currentTab->administratorBrowsing = true;
          if (m_inlineEdit.renaming() && completedTabId == m_tabs.activeTabId())
            m_inlineEdit.cancelRename();
          if (completedTabId == m_tabs.activeTabId()) {
            cancelFileGesture();
            m_menus.closeAll();
            m_menus.setContextMenuTarget(std::nullopt);
          }
          currentTab->cancelStatusFreeSpaceQuery();
          currentTab->cancelSelectionInfoQuery();
          if (targetDirectory && !targetDirectory->empty()) {
            currentTab->session.navigate(*targetDirectory, true);
          } else {
            currentTab->session.enumerate(currentTab->session.path());
          }
          m_tabBar.markDirty();
          if (completedTabId == m_tabs.activeTabId()) {
            m_navigation.rebuildBreadcrumbs();
            m_navigation.syncLocationText(currentTab->session.path());
            updateNavigationControls();
            m_window.updateWindowTitle();
            m_window.updateAdminHeaderUi();
            updateStatusBar();
            setStatus("Administrator Mode active.");
          } else {
            currentTab->lastStatusMessage = "Administrator Mode active.";
          }
          if (m_window.surface())
            m_window.surface()->requestLayout();
          return;
        }
        if (status.state == filemanager::AdminSessionState::Inactive) {
          // Cancelled by user or closed tab.
          if (completedTabId == m_tabs.activeTabId())
            setStatus("Administrator authentication cancelled.");
          else
            currentTab->lastStatusMessage = "Administrator authentication cancelled.";
          return;
        }
        if (status.state == filemanager::AdminSessionState::Failed) {
          const std::string msg = status.message.empty() ? "Administrator authentication failed." : status.message;
          if (completedTabId == m_tabs.activeTabId())
            setStatus(msg);
          else
            currentTab->lastStatusMessage = msg;
        }
      }
  );
  if (started && tabId == m_tabs.activeTabId())
    setStatus("Authenticating Administrator Mode…");
  return started;
}

void FileManager::finishAdministratorMode(
    filemanager::TabId tabId, const std::string& statusMessage, bool modeDisabled
) {
  auto* tab = m_tabs.findTab(tabId);
  if (tab == nullptr)
    return;
  m_protectedFiles.clearThumbnailsForTab(tabId);
  if (m_propertiesWindow && m_propertiesWindow->usesAdministratorTab(*tab))
    m_propertiesWindow->close(/*finishOperation=*/modeDisabled);
  if (tabId == m_tabs.activeTabId()) {
    if (m_preview.quickLookOpen())
      m_modalDialog.closeDialog(0);
    m_inlineEdit.beforeAdministratorModeEnds();
    cancelFileGesture();
    m_menus.closeAll();
    m_menus.setContextMenuTarget(std::nullopt);
    if (auto* grid = m_workspace.activeGrid())
      grid->resetTransientStateForDataSwap();
  }
  tab->leaveAdministratorMode(/*modeDisabled=*/modeDisabled);
  tab->needsRefresh = false;
  if (modeDisabled) {
    tab->operationResultAfterRefresh.reset();
    tab->session.enumerate(tab->session.path());
  }
  m_tabBar.markDirty();
  if (tabId == m_tabs.activeTabId()) {
    if (auto* grid = m_workspace.activeGrid())
      grid->notifyDataChanged();
    m_navigation.rebuildBreadcrumbs();
    m_navigation.syncLocationText(tab->session.path());
    updateNavigationControls();
    m_window.updateWindowTitle();
    m_window.updateAdminHeaderUi();
    updateStatusBar();
    if (!statusMessage.empty())
      setStatus(statusMessage);
  } else if (!statusMessage.empty()) {
    tab->lastStatusMessage = statusMessage;
  }
  if (m_window.surface())
    m_window.surface()->requestLayout();
  if (modeDisabled)
    return;

  struct Recovery {
    FileManager* manager;
    std::weak_ptr<bool> alive;
    filemanager::TabId tabId;
    std::uint64_t enumerationGeneration;
    std::filesystem::path currentPath;
    decltype(m_unprivilegedDirectoryAccessibleHook) accessHook;
    std::string statusMessage;
  };
  GTask* task = g_task_new(
      nullptr, nullptr,
      [](GObject*, GAsyncResult* result, gpointer) {
        auto* completed = G_TASK(result);
        const auto& recovery = *static_cast<Recovery*>(g_task_get_task_data(completed));
        const std::unique_ptr<std::filesystem::path> path(
            static_cast<std::filesystem::path*>(g_task_propagate_pointer(completed, nullptr))
        );
        const auto alive = recovery.alive.lock();
        if (!alive || !*alive || !path)
          return;
        auto& manager = *recovery.manager;
        auto* origin = manager.m_tabs.findTab(recovery.tabId);
        if (!origin
            || origin->session.enumerationGeneration() != recovery.enumerationGeneration
            || origin->hasActiveAdminSession())
          return;
        if (*path == origin->session.path())
          origin->session.enumerate(*path);
        else
          origin->session.navigate(*path, false);
        if (origin->active && !recovery.statusMessage.empty())
          manager.setStatus(recovery.statusMessage);
        else
          origin->lastStatusMessage = recovery.statusMessage;
      },
      nullptr
  );
  g_task_set_task_data(
      task,
      new Recovery{
          this, m_alive, tabId, tab->session.enumerationGeneration(), tab->session.path(),
          m_unprivilegedDirectoryAccessibleHook, statusMessage
      },
      [](gpointer data) { delete static_cast<Recovery*>(data); }
  );
  g_task_run_in_thread(task, [](GTask* worker, gpointer, gpointer data, GCancellable*) {
    const auto& recovery = *static_cast<Recovery*>(data);
    const auto accessible = [&](const std::filesystem::path& path) {
      if (path.empty() || filemanager::isTrashTabPath(path))
        return false;
      if (recovery.accessHook) {
        if (const auto overridden = recovery.accessHook(path); overridden.has_value())
          return *overridden;
      }
      std::error_code ec;
      return std::filesystem::is_directory(path, ec) && ::access(path.c_str(), R_OK | X_OK) == 0;
    };
    auto path = recovery.currentPath;
    if (!accessible(path)) {
      path = defaultTabPath();
      if (!accessible(path)) {
        path = g_get_home_dir();
        if (!accessible(path))
          path = "/";
      }
    }
    g_task_return_pointer(worker, new std::filesystem::path(std::move(path)), [](gpointer value) {
      delete static_cast<std::filesystem::path*>(value);
    });
  });
  g_object_unref(task);
}

void FileManager::recordAdminTabUserActivity(filemanager::BrowserTab& tab) {
  if (tab.hasActiveAdminSession())
    tab.adminSession.renewActivityAsync();
}

void FileManager::updateNavigationControls() {
  syncSearchUi();
  const auto& session = activeSession();
  m_window.syncToolbar(m_navigation.canGoUp(), m_tabs.isSplit(activeTab().id));
  m_places.updateActiveHighlight(session.path(), session.browsingTrash());

  m_viewPreferences.syncSortControls();
  m_viewPreferences.syncViewSelector();
}

void FileManager::prepareFrame(bool needsUpdate, bool needsLayout) {
  (void)needsUpdate;
  if (!m_window.surface() || m_window.surface()->width() == 0 || m_window.surface()->height() == 0)
    return;
  m_renderContext.makeCurrent(m_window.surface()->renderTarget());
  if (m_places.isDirty()) {
    const bool focusInSidebar = m_window.sidebarFocused();
    const auto snapshot = focusInSidebar ? m_dispatcher.captureTabFocus() : InputDispatcher::TabFocusSnapshot{};
    m_places.rebuild();
    if (focusInSidebar)
      m_dispatcher.restoreTabFocus(snapshot);
  }
  Renderer& renderer = m_window.surface()->renderTarget().renderer();
  if (m_pickerThumbnails.uploadPending(renderer.textureManager())) {
    m_workspace.notifyPaneGrids(filemanager::WorkspaceController::PaneGridScope::Administrator);
  }
  m_workspace.setPaneAdapterRenderers(&renderer);
  if (!m_root) {
    m_root = std::make_unique<Flex>();
    m_root->setDirection(FlexDirection::Vertical);
    m_root->setAlign(FlexAlign::Stretch);
    m_root->setGap(Style::spaceXs);
    m_root->setPadding(kWindowPadding);
    m_root->setFill(colorSpecFromRole(
        ColorRole::SurfaceContainerLow, detachedPanelBackgroundOpacityForTransparencyMode(m_settings.transparencyMode())
    ));
    m_root->setSurfaceBackground();
    m_root->setBorder(
        colorSpecFromRole(
            ColorRole::OutlineVariant, 0.72F /* palette-alpha-exception: This rim is part of the approved Files window
                                                glass and has no matching opaque role. */
        ),
        Style::borderWidth
    );
    m_root->setRadius(Style::scaledRadiusLg(1.0F));
    m_root->addChild(m_window.buildWindowDecorationStrip());

    auto contentRow = std::make_unique<Flex>();
    contentRow->setAlign(FlexAlign::Stretch);
    contentRow->setGap(kPaneGap);
    contentRow->setFlexGrow(1.0F);

    m_window.buildSidebar(*contentRow, m_places);

    auto mainColumn = std::make_unique<Flex>();
    mainColumn->setDirection(FlexDirection::Vertical);
    mainColumn->setAlign(FlexAlign::Stretch);
    constexpr float toolbarGap = Style::spaceSm;
    constexpr float paneGap = 2.0F;
    mainColumn->setGap(toolbarGap);
    mainColumn->setFlexGrow(1.0F);
    mainColumn->addChild(m_window.buildHeaderAppBar());

    auto mainPane = std::make_unique<Flex>();
    mainPane->setDirection(FlexDirection::Vertical);
    mainPane->setAlign(FlexAlign::Stretch);
    mainPane->setGap(paneGap);
    mainPane->setFlexGrow(1.0F);

    mainPane->addChild(m_window.buildToolbar(
        m_navigation, m_viewPreferences, m_menus, m_searchBarController, m_tabs.isSplit(activeTab().id),
        [this] { toggleSearch(); }
    ));
    mainPane->addChild(m_tabBar.buildUi());
    m_searchBarController.buildSearchBar(*mainPane, toolbarGap - paneGap);

    auto fileViewRow = std::make_unique<Flex>();
    fileViewRow->setAlign(FlexAlign::Stretch);
    fileViewRow->setGap(kPaneGap);
    fileViewRow->setFlexGrow(1.0F);
    m_workspace.buildSplitWorkspace(*fileViewRow);
    m_preview.attachPreviewPane(
        *fileViewRow, kSidebarDividerWidth, colorSpecFromRole(ColorRole::Surface, filemanager::chrome::kPreviewOpacity)
    );
    mainPane->addChild(std::move(fileViewRow));
    m_status.setSelectionDependencyHint(
        static_cast<filemanager::InlineSettingsHint*>(mainPane->addChild(
            std::make_unique<filemanager::InlineSettingsHint>([this] { openOptionalDependencies(); })
        ))
    );
    m_status.attachStatusStrip(*mainPane, m_patternBar);
    mainColumn->addChild(std::move(mainPane));
    contentRow->addChild(std::move(mainColumn));
    m_root->addChild(std::move(contentRow));
    m_window.syncWindowDecorations(false);
    m_patternDropdown = std::make_unique<SelectDropdownPopup>(m_wayland, m_renderContext);
    m_patternDropdown->setParent(
        m_window.surface()->xdgSurface(), m_window.surface()->wlSurface(),
        m_wayland.outputForSurface(m_window.surface()->wlSurface())
    );
    m_patternDropdown->setShadowConfig(m_configService.config().shell.shadow);
    m_root->setPopupContext(m_patternDropdown.get());
    m_window.addWindowResizeAreas(*m_root);
    m_dispatcher.setSceneRoot(m_root.get());
    m_dispatcher.setFocus(m_workspace.activeGrid()->focusArea());
    m_root->setAnimationManager(&m_menuAnimations);
    m_window.surface()->setSceneRoot(m_root.get());
    m_navigation.rebuildBreadcrumbs();
    updateNavigationControls();
    m_navigation.setLocationEditMode(false);
    needsLayout = true;
  }
  m_workspace.setPaneAdapterRenderers(&renderer);
  if (m_tabBar.rebuildIfDirty())
    needsLayout = true;
  if (m_transfers.applyDragScroll())
    needsLayout = true;
  if (m_transfers.isDraggingFiles() || m_transfers.hasDragPreview()) {
    UiPhaseScope layoutPhase(UiPhase::Layout);
    m_transfers.updateDragPreview(renderer);
  }
  if (needsLayout) {
    UiPhaseScope layoutPhase(UiPhase::Layout);
    const bool showSidebar = m_window.surface()->width() >= 760;
    const float effectiveSidebar = m_window.layoutSidebar(m_places, showSidebar);
    const float sidebarSpace = showSidebar ? effectiveSidebar + kSidebarDividerWidth + 2.0F * kPaneGap : 0.0F;
    const float available = static_cast<float>(m_window.surface()->width()) - 2.0F * kWindowPadding - sidebarSpace;
    m_preview.layoutPreviewPane(available, kSidebarDividerWidth + 2.0F * kPaneGap);
    const int headerWidth = static_cast<int>(available);
    m_menus.syncResponsiveMenuBar(headerWidth);
    m_window.updateAdminHeaderUi(headerWidth);
    const float statusWidth = m_status.availableWidth(static_cast<float>(headerWidth));
    float summaryWidth = statusWidth;
    m_searchBarController.layoutForFrame(
        static_cast<float>(headerWidth),
        static_cast<float>(m_window.surface()->width()) - (showSidebar ? effectiveSidebar : 0.0F), statusWidth,
        renderer, summaryWidth
    );
    m_status.updateStatusWidth(summaryWidth);
    m_window.sizeNavigationButtons(renderer);
    m_window.syncWindowDecorations(false);
    m_root->setSize(static_cast<float>(m_window.surface()->width()), static_cast<float>(m_window.surface()->height()));
    m_root->layout(renderer);
    m_window.centerRefreshLabel(renderer);
    m_window.layoutWindowDragAreas(renderer, m_root->width(), m_root->height());
    m_tabBar.syncLayout(renderer);
    m_workspace.syncSplitLayout(renderer);
    finishPendingTransferReveal(renderer);
    m_input.syncTooltipHover();
  }
  {
    UiPhaseScope layoutPhase(UiPhase::Layout);
    updateSearchThumbnails(renderer);
    updateSearchFolderCounts();
    const auto& header = m_workspace.activeListHeader();
    const std::span<const filemanager::ViewColumn> metadataColumns = (header.gridMode() || header.columnMode())
        ? std::span<const filemanager::ViewColumn>{}
        : std::span<const filemanager::ViewColumn>(header.visibleColumns());
    m_columnMetadata.update(m_workspace.activeGrid(), metadataColumns, header.sortOrder());
    m_preview.renderPreviewPane(renderer);
  }
  if (m_transfers.refreshDropTargetAfterScroll() && (m_transfers.isDraggingFiles() || m_transfers.hasDragPreview())) {
    UiPhaseScope layoutPhase(UiPhase::Layout);
    m_transfers.updateDragPreview(renderer);
  }
  m_inlineEdit.retryPendingRename();
}

void FileManager::syncProgressWindow() {
  m_progressWindow.sync(m_window.surface(), m_modalDialog.backgroundConflictPending());
}

void FileManager::requestQuit(ToplevelSurface* parent) {
  if (!m_operations.active()) {
    m_quitting = true;
    if (m_window.surface() && m_windowOpen)
      performWindowClose();
    if (m_clipboard.pendingClipboardReads() == 0)
      m_running = false;
    return;
  }
  const auto activeCount =
      std::ranges::count_if(m_operations.operations(), [](const auto& operation) { return !operation.finished; });
  showDialog(
      "Quit Nythera Files?",
      "Quitting will stop "
          + std::to_string(activeCount)
          + (activeCount == 1 ? " active file operation. Incomplete staged copies will be removed."
                              : " active file operations. Incomplete staged copies will be removed."),
      {{"Cancel", 0, filemanager::DialogChoiceStyle::Cancel}, {"Quit", 1, filemanager::DialogChoiceStyle::Destructive}},
      [this](int choice) {
        if (choice != 1)
          return;
        for (const auto& operation : m_operations.operations())
          if (!operation.finished)
            m_operations.cancel(operation.id);
        m_quitting = true;
        if (m_window.surface() && m_windowOpen)
          performWindowClose();
        if (!m_operations.active() && m_clipboard.pendingClipboardReads() == 0)
          m_running = false;
      },
      parent
  );
}

std::optional<std::filesystem::path> FileManager::checksumTarget() const {
  const auto& tab = activeTab();
  if (!tab.capabilities().canChecksum
      || !tab.selectedPath()
      || !tab.isPathSelected(tab.selectedPath()->string())
      || tab.selectionCount() != 1
      || tab.session.loading()
      || tab.session.browsingTrash())
    return std::nullopt;
  if (tab.hasActiveAdminSession() && !filemanager::userCanReadPath(*tab.selectedPath())) {
    const auto entry = std::ranges::find(tab.session.entries(), *tab.selectedPath(), &FileEntry::absPath);
    if (entry != tab.session.entries().end()
        && !entry->isDir
        && !entry->isSymlink
        && !entry->type.starts_with("inode/"))
      return tab.selectedPath();
    return std::nullopt;
  }
  return filemanager::checksum::eligibleSelection(*tab.selectedPath(), 1, true) ? tab.selectedPath() : std::nullopt;
}

ContextMenuControlEntry FileManager::checksumMenuEntry() const {
  return filemanager::ChecksumDialogController::menuEntry(checksumTarget().has_value());
}

void FileManager::showChecksumDialog() {
  const auto target = checksumTarget();
  if (!target)
    return;
  auto& tab = activeTab();
  filemanager::ChecksumDialogController::ProtectedChecksum protectedChecksum;
  if (tab.hasActiveAdminSession() && !filemanager::userCanReadPath(*target)) {
    protectedChecksum = [this, id = tab.id, generation = tab.adminSession.sessionGeneration(), path = *target](
                            auto algorithm
                        ) -> std::optional<filemanager::AdminSessionClient::OperationTransport> {
      auto* origin = m_tabs.findTab(id);
      if (!origin || !origin->hasActiveAdminSession() || origin->adminSession.sessionGeneration() != generation)
        return std::nullopt;
      return origin->adminSession.runOperation(
          {.kind = filemanager::file_operation_engine::Kind::ProtectedChecksum,
           .destination = path.string(),
           .contentRevision = std::to_string(static_cast<unsigned>(algorithm))},
          generation
      );
    };
  }
  m_checksumDialog.show(*target, std::move(protectedChecksum));
}

void FileManager::showDialog(
    std::string title, std::string message, std::vector<filemanager::DialogChoice> choices,
    std::function<void(int)> response, ToplevelSurface* parent, filemanager::DialogStyle style
) {
  m_modalDialog.showDialog(
      std::move(title), std::move(message), std::move(choices), std::move(response), parent, std::nullopt, style
  );
}

void FileManager::closeDialog(int response) { m_modalDialog.closeDialog(response); }

bool FileManager::dispatchApplicationShortcut(
    const filemanager::shortcuts::Definition& shortcut, const KeyboardEvent& event, bool gridFocused
) {
  using namespace filemanager::shortcuts;
  using namespace filemanager::menu_id;
  const int command = shortcut.command;
  const bool gridAction = command == kFileOpen
      || command == kQuickLook
      || command == SelectSpace
      || command == AddSelectionRange
      || isSelectionMovement(command);
  if (gridAction && (!gridFocused || !m_workspace.activeGrid()))
    return false;
  if (event.repeat && !shortcut.repeat)
    return true;

  if (shortcut.route == Route::ExternalTool || shortcut.route == Route::Custom) {
    m_menus.activateShortcut(shortcut);
    return true;
  }

  if (shortcut.route == Route::Places) {
    const auto& rows = m_places.placeRows();
    const auto* focused = m_dispatcher.focusedArea();
    const auto found = std::ranges::find_if(rows, [focused](const auto& row) {
      return row.first && row.first->inputArea() == focused;
    });
    m_menus.activatePlaceShortcut(command, found == rows.end() ? nullptr : &found->second);
    return true;
  }

  if (isSelectionMovement(command)) {
    constexpr std::array keys{XKB_KEY_Up,   XKB_KEY_Down, XKB_KEY_Left,    XKB_KEY_Right,
                              XKB_KEY_Home, XKB_KEY_End,  XKB_KEY_Page_Up, XKB_KEY_Page_Down};
    const auto mods = event.modifiers & (KeyMod::Ctrl | KeyMod::Shift);
    const bool inherited =
        resolve(m_settings.shortcutActions(), m_settings.shortcutOverrides(), {event.sym, event.modifiers})
        != &shortcut;
    (void)m_selection.navigateByKeyboard(keys[static_cast<std::size_t>(command - SelectionUp)], inherited ? mods : 0);
    return true;
  }

  if (command >= Tab1 && command <= LastTab) {
    if (m_inlineEdit.renaming())
      m_inlineEdit.cancelRename();
    const auto index = static_cast<std::size_t>(command - Tab1);
    if (command == LastTab && !m_tabs.tabs().empty())
      (void)activateTab(m_tabs.tabs().back()->id);
    else if (index < m_tabs.tabs().size())
      (void)activateTab(m_tabs.tabs()[index]->id);
    return true;
  }

  if (command >= MenuBar && command <= HelpMenu) {
    m_wayland.stopKeyRepeat();
    (void)m_menus.openApplicationMenuFromKeyboard(
        command == MenuBar ? 0 : static_cast<std::size_t>(command - FileMenu)
    );
    return true;
  }

  switch (command) {
  case Location:
    m_navigation.setLocationEditMode(true);
    return true;
  case ContextMenu:
    m_input.openFocusedContextMenu();
    return true;
  case Parent:
    m_navigation.navigateUp();
    return true;
  case Back:
    m_navigation.navigateBack();
    return true;
  case Forward:
    m_navigation.navigateForward();
    return true;
  case Home:
    m_navigation.navigate(std::filesystem::path(g_get_home_dir()));
    return true;
  case Preview:
    m_preview.togglePreviewPane();
    return true;
  case DuplicateTab:
    (void)duplicateTab(activeTab().id);
    return true;
  case CloseOtherTabs:
    (void)closeOtherTabs(activeTab().id);
    return true;
  case CloseTabsRight:
    (void)closeTabsToRight(activeTab().id);
    return true;
  case CopyPath: {
    const auto paths = selectedPaths();
    if (paths.size() == 1)
      writeDesktopClipboard(paths.front(), "text/plain;charset=utf-8");
    else if (paths.empty())
      writeDesktopClipboard(activeSession().path().string(), "text/plain;charset=utf-8");
    return true;
  }
  case kQuickLook: {
    const auto chord = normalize({event.sym, event.modifiers});
    if (chord == KeyChord{XKB_KEY_space, 0} && m_selection.isTypeaheadActive(std::chrono::milliseconds(800)))
      (void)m_selection.handleTypeahead(' ');
    else if (!m_preview.openQuickLook() && chord == KeyChord{XKB_KEY_space, 0})
      (void)m_selection.handleSpaceSelection(0);
    return true;
  }
  case SearchScopeMenu:
    m_searchBarController.openScopeMenu();
    return true;
  case SearchModeMenu:
    m_searchBarController.openModeMenu();
    return true;
  case SearchHistoryMenu:
    m_searchBarController.openHistoryMenu();
    return true;
  case AddSelectionRange:
    (void)m_selection.handleSpaceSelection(KeyMod::Ctrl | KeyMod::Shift);
    return true;
  case SelectSpace: {
    // The two legacy bindings have different selection semantics. Alternate
    // chords inherit the semantics of the slot they replace.
    const auto& keys = effective(shortcut, m_settings.shortcutOverrides());
    const auto chord = normalize({event.sym, event.modifiers});
    (void)m_selection.handleSpaceSelection(keys[0] == chord ? KeyMod::Ctrl : KeyMod::Shift);
    return true;
  }
  case kNewTab:
  case kReopenClosedTab:
  case kCloseTab:
    if (m_inlineEdit.renaming())
      m_inlineEdit.cancelRename();
    break;
  case kFileNewWindow:
    if (m_places.hasActiveDeviceOperations()) {
      setStatus("Wait for the device operation to finish");
      return true;
    }
    break;
  case kTrash:
    if (activeTab().administratorBrowsing) {
      activateContextMenuEntry({.id = kDeletePermanently});
      return true;
    }
    break;
  default:
    break;
  }
  // Existing commands already validate eligibility in their dispatchers.
  // Keep their established keyboard feedback and archive behaviour.
  switch (command) {
  case kFileOpen:
  case kFileProperties:
  case kCopy:
  case kCut:
  case kPaste:
  case kRename:
  case kDeletePermanently:
  case kTrash:
  case kCreateFolder:
  case kRefresh:
  case kShowHidden:
  case kZoomIn:
  case kZoomOut:
  case kResetZoom:
  case kToggleViewMode:
    activateContextMenuEntry({.id = command});
    return true;
  default:
    break;
  }
  m_menus.activateShortcut(shortcut);
  return true;
}

std::filesystem::path FileManager::defaultTabPath() {
  try {
    return std::filesystem::path(filemanager::startupPath(""));
  } catch (const std::exception&) {
    std::error_code error;
    const auto cwd = std::filesystem::current_path(error);
    return error ? std::filesystem::path("/") : cwd;
  }
}

filemanager::TabId FileManager::openNewTab() {
  return openFolderInNewTab(resolveNewTabPath(), !m_openTabsInBackground);
}

filemanager::TabId FileManager::openFolderInNewTab(const std::filesystem::path& path, bool activate) {
  if (path.empty())
    return filemanager::kInvalidTabId;
  return m_tabs.openTab(path, m_viewPreferences.directoryViewForPath(path), activate, newTabInsertIndex());
}

filemanager::TabId FileManager::duplicateTab(filemanager::TabId tabId) { return m_tabs.duplicateTab(tabId); }

bool FileManager::activateTab(filemanager::TabId tabId) { return m_tabs.activateTab(tabId); }

bool FileManager::activateRelativeTab(int delta) { return m_tabs.activateRelative(delta); }

bool FileManager::closeTab(filemanager::TabId tabId) {
  const auto* tab = m_tabs.findTab(tabId);
  const bool closesProperties = m_propertiesWindow && tab && m_propertiesWindow->usesAdministratorTab(*tab);
  if (!m_tabs.closeTab(tabId))
    return false;
  if (closesProperties)
    m_propertiesWindow->close();
  return true;
}

bool FileManager::closeOtherTabs(filemanager::TabId keepTabId) { return m_tabs.closeOtherTabs(keepTabId); }

bool FileManager::closeTabsToRight(filemanager::TabId pivotTabId) { return m_tabs.closeTabsToRight(pivotTabId); }

filemanager::TabId FileManager::reopenClosedTab() { return m_tabs.reopenClosedTab(); }

void FileManager::setAlwaysShowTabBar(bool show) {
  m_alwaysShowTabBar = show;
  if (!m_settings.setAlwaysShowTabBar(show))
    setStatus("Unable to save tab preferences");
  m_tabBar.markDirty();
  if (m_window.surface())
    m_window.surface()->requestLayout();
}

void FileManager::setOpenTabsInBackground(bool background) {
  m_openTabsInBackground = background;
  if (!m_settings.setOpenTabsInBackground(background))
    setStatus("Unable to save tab preferences");
}

void FileManager::activatePointerMiddleItem(std::size_t index) {
  const auto& session = activeSession();
  const auto& entries = session.entries();
  if (index >= entries.size())
    return;
  if (m_inlineEdit.renaming() || m_places.hasActiveDeviceOperations())
    return;
  const auto& entry = entries[index];
  if (!entry.isDir || session.browsingTrash() || session.browsingSmbServer())
    return;
  openFolderWithMiddleClick(
      session.browsingArchive() ? filemanager::BrowserLocation(session.path(), entry.absPath.native())
                                : filemanager::BrowserLocation(entry.absPath)
  );
}

void FileManager::openNetworkDeviceMenu(const std::string& deviceId, float x, float y) {
  using namespace filemanager::menu_id;
  const auto& devices = m_networkDiscovery.snapshot().devices;
  const auto device = std::ranges::find(devices, deviceId, &net::discovery::DiscoveredDevice::id);
  if (device == devices.end())
    return;
  const std::string key(filemanager::network::deviceLabelKey(*device));
  if (key.empty())
    return;

  std::vector<ContextMenuControlEntry> entries{{.id = kRenameNetworkDevice, .label = "Rename Device…"}};
  if (m_networkDeviceLabels.contains(key))
    entries.push_back({.id = kClearNetworkDeviceLabel, .label = "Clear Custom Label"});
  auto save = [this, key](std::string_view label) {
    if (!m_runtimeState.saveNetworkDeviceLabel(key, label)) {
      setStatus("Unable to save the network device label");
      return;
    }
    m_networkDeviceLabels = m_runtimeState.loadNetworkDeviceLabels();
    m_workspace.syncNetworkExplorerViews();
    if (m_window.surface()) {
      m_window.surface()->requestLayout();
      m_window.surface()->requestRedraw();
    }
  };
  m_menus.openNetworkDeviceMenu(
      std::move(entries), x, y,
      [this, name = std::string(filemanager::network::presentedDeviceName(*device, m_networkDeviceLabels)),
       save](int id) {
        if (id == kClearNetworkDeviceLabel) {
          save({});
        } else if (id == kRenameNetworkDevice) {
          m_modalDialog.textPrompt(
              "Rename Network Device",
              "Enter a custom label for " + name + ". Leave it blank to use the discovered name.", false,
              [save](std::optional<std::string> response) {
                if (response)
                  save(StringUtils::trim(*response));
              }
          );
        }
      }
  );
}

void FileManager::handleNetworkDeviceSelected(const std::string& deviceId) {
  m_selectedNetworkDeviceId = deviceId;
  m_enumeratingNetworkSmb = false;
  m_networkPreviewStatus.clear();

  const auto& snap = m_networkDiscovery.snapshot();
  std::optional<net::discovery::DiscoveredDevice> selected;
  for (const auto& dev : snap.devices) {
    if (dev.id == deviceId) {
      selected = dev;
      break;
    }
  }
  m_preview.networkDevicePreview().setDevice(std::move(selected), snap.adapters, false, {});
  m_workspace.selectNetworkDevice(deviceId);

  if (m_settings.previewMode() == filemanager::PreviewMode::Hidden) {
    m_preview.setPreviewMode(m_preview.lastVisibleMode());
  } else if (m_window.surface()) {
    m_window.surface()->requestLayout();
    m_window.surface()->requestRedraw();
  }
}

void FileManager::handleNetworkDeviceActivated(const std::string& deviceId) {
  const auto& snap = m_networkDiscovery.snapshot();
  for (const auto& dev : snap.devices) {
    if (dev.id != deviceId)
      continue;
    switch (filemanager::network::decideDeviceActivation(dev)) {
    case filemanager::network::DeviceActivationAction::OpenSingleDestination:
      m_navigation.openNetworkDestination(dev.destinations.front());
      return;
    case filemanager::network::DeviceActivationAction::ShowMultipleDestinationsInPreview:
    case filemanager::network::DeviceActivationAction::ShowInfrastructureInPreview:
    case filemanager::network::DeviceActivationAction::ShowInfoInPreview:
      handleNetworkDeviceSelected(deviceId);
      return;
    }
  }
}

void FileManager::browseNetworkDeviceSmbShares(const net::discovery::DiscoveredDevice& device) {
  std::string host;
  if (!device.ipv4Addresses.empty()) {
    host = device.ipv4Addresses.front();
  } else if (!device.hostnames.empty()) {
    host = device.hostnames.front();
  }
  if (host.empty())
    return;

  m_enumeratingNetworkSmb = true;
  m_networkPreviewStatus.clear();
  const auto& snap = m_networkDiscovery.snapshot();
  m_preview.networkDevicePreview().setDevice(device, snap.adapters, true, {});

  m_shareOpener.enumerateSmbShares(
      "smb://" + host + "/",
      [this,
       deviceId = device.id](std::vector<net::discovery::FilesystemDestination> shares, const std::string& error) {
        m_enumeratingNetworkSmb = false;
        const auto& currentSnap = m_networkDiscovery.snapshot();
        std::optional<net::discovery::DiscoveredDevice> target;
        for (const auto& d : currentSnap.devices) {
          if (d.id == deviceId) {
            target = d;
            break;
          }
        }
        if (target.has_value() && error.empty() && !shares.empty()) {
          for (auto& s : shares) {
            const bool exists =
                std::ranges::any_of(target->destinations, [&s](const auto& existing) { return existing.uri == s.uri; });
            if (!exists) {
              target->destinations.push_back(std::move(s));
            }
          }
          m_networkPreviewStatus.clear();
        } else if (!error.empty()) {
          m_networkPreviewStatus = error;
        } else if (shares.empty()) {
          m_networkPreviewStatus = "No SMB shares advertised";
        }
        if (m_selectedNetworkDeviceId == deviceId) {
          m_preview.networkDevicePreview().setDevice(
              std::move(target), currentSnap.adapters, false, m_networkPreviewStatus
          );
        }
        if (m_window.surface()) {
          m_window.surface()->requestLayout();
          m_window.surface()->requestRedraw();
        }
      }
  );
}

filemanager::StatusBarController::Callbacks FileManager::makeStatusCallbacks() {
  return {
      .activeTab = [this] -> filemanager::BrowserTab& { return activeTab(); },
      .surface = [this] { return m_window.surface(); },
      .syncSelectionDependencyHint = [this] { m_preview.syncSelectionDependencyHint(); },
      .setResizeCursor =
          [this] {
            if (m_input.pointerSerial())
              m_wayland.setCursorShape(m_input.pointerSerial(), WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE);
          },
      .pointerLeave = [this] { m_dispatcher.pointerLeave(); },
      .cancelPointerCapture = [this] { m_dispatcher.cancelPointerCapture(); },
  };
}

filemanager::PreviewController::Callbacks FileManager::makePreviewCallbacks() {
  return {
      .surface = [this] { return m_window.surface(); },
      .requestLayout =
          [this] {
            if (m_window.surface())
              m_window.surface()->requestLayout();
          },
      .requestRedraw =
          [this] {
            if (m_window.surface())
              m_window.surface()->requestRedraw();
          },
      .setStatus = [this](std::string message) { setStatus(std::move(message)); },
      .setDependencyHint =
          [this](std::string_view message) {
            auto* hint = m_status.selectionDependencyHint();
            return hint && hint->setMessage(message);
          },
      .activatePath = [this](const auto& path) { activatePath(path); },
      .openWith =
          [this](const auto& path) {
            m_menus.setContextMenuTarget(path);
            m_launcher.openApplicationChooser(path);
          },
      .openNetworkDestination = [this](const auto& dest) { m_navigation.openNetworkDestination(dest); },
      .browseSmbShares = [this](const auto& device) { browseNetworkDeviceSmbShares(device); },
      .cancelPointerCapture = [this] { m_dispatcher.cancelPointerCapture(); },
      .pointerLeave = [this] { m_dispatcher.pointerLeave(); },
      .setResizeCursor =
          [this] {
            if (m_input.pointerSerial())
              m_wayland.setCursorShape(m_input.pointerSerial(), WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE);
          },
  };
}

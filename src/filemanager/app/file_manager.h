#pragma once

#include "app/main_loop.h"
#include "config/config_poll_source.h"
#include "config/config_service.h"
#include "core/files/directory_scanner.h"
#include "core/files/file_watcher.h"
#include "core/timer_manager.h"
#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/admin/protected_file_manager.h"
#include "filemanager/app/file_manager_bus.h"
#include "filemanager/app/gio_poll_source.h"
#include "filemanager/app/instance_coordinator.h"
#include "filemanager/checksum/checksum.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/config/recent_activity_store.h"
#include "filemanager/dialogs/checksum_dialog.h"
#include "filemanager/dialogs/context_menu_dialog_controller.h"
#include "filemanager/dialogs/custom_action_dialog_controller.h"
#include "filemanager/dialogs/custom_search_dialog_controller.h"
#include "filemanager/dialogs/help_dialog.h"
#include "filemanager/dialogs/integration_dialog_controller.h"
#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/dialogs/progress_window.h"
#include "filemanager/dialogs/trash_fallback_dialog.h"
#include "filemanager/directory/path_resolution_cache.h"
#include "filemanager/integrations/external_tools.h"
#include "filemanager/interaction/file_selection_controller.h"
#include "filemanager/interaction/pattern_selection_bar.h"
#include "filemanager/interaction/status_selection_size.h"
#include "filemanager/menus/file_menu_controller.h"
#include "filemanager/navigation/address_bar.h"
#include "filemanager/navigation/address_bar_menu_controller.h"
#include "filemanager/navigation/file_breadcrumbs.h"
#include "filemanager/network/gvfs_share_opener.h"
#include "filemanager/network/network_device_preview.h"
#include "filemanager/network/network_discovery_controller.h"
#include "filemanager/operations/file_operation_manager.h"
#include "filemanager/places/places_model.h"
#include "filemanager/places/places_sidebar.h"
#include "filemanager/preview/file_preview.h"
#include "filemanager/preview/thumbnail_provider.h"
#include "filemanager/properties/properties_window.h"
#include "filemanager/search/search_bar_controller.h"
#include "filemanager/search/search_history_store.h"
#include "filemanager/search/search_thumbnails.h"
#include "filemanager/settings/settings_window.h"
#include "filemanager/transfer/file_clipboard_controller.h"
#include "filemanager/transfer/file_transfer_controller.h"
#include "filemanager/views/column_metadata_controller.h"
#include "filemanager/views/file_list_columns.h"
#include "filemanager/views/file_list_header.h"
#include "filemanager/views/folder_columns.h"
#include "filemanager/views/view_columns.h"
#include "filemanager/wastebin/wastebin_maintenance_controller.h"
#include "filemanager/window/files_appearance_controller.h"
#include "filemanager/window/window_decorations.h"
#include "filemanager/workspace/split_layout.h"
#include "filemanager/workspace/tab_bar_controller.h"
#include "filemanager/workspace/tab_manager.h"
#include "net/http_client.h"
#include "render/animation/animation_manager.h"
#include "render/core/thumbnail_service.h"
#include "render/gl_shared_context.h"
#include "render/render_context.h"
#include "render/scene/input_dispatcher.h"
#include "theme/theme_service.h"
#include "ui/controls/context_menu_popup.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/dialogs/file_dialog_popup.h"
#include "ui/dialogs/search_picker_popup.h"
#include "wayland/native_data_transfer.h"
#include "wayland/text_input_service.h"
#include "wayland/toplevel_surface.h"
#include "wayland/wayland_connection.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <gio/gio.h>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

class ActionReveal;
class Button;
class Checkbox;
class Box;
class Separator;
class Flex;
class Glyph;
class Input;
class InputArea;
class Label;
class ProgressBar;
class Spinner;
class ScrollView;
class Image;

class SelectDropdownPopup;
namespace filemanager::network {
  class NetworkExplorerView;
} // namespace filemanager::network
class FileManager {
public:
  struct StartupOptions {
    std::optional<std::filesystem::path> explicitPath;
    bool forceNewWindow = false;
    bool fileManagerActivation = false;
  };

  explicit FileManager(std::string initialPath);
  explicit FileManager(StartupOptions options);
  ~FileManager();
  int run();

private:
  friend class FileManagerTestAccess;
  class NativeTextClipboard;
  void installInputHooks();
  void uninstallInputHooks();
  void activateContextMenuEntry(const ContextMenuControlEntry& entry) { m_menus.activateEntry(entry); }
  class Adapter;
  [[nodiscard]] filemanager::BrowserTab& activeTab() noexcept { return m_tabs.activeTab(); }
  [[nodiscard]] const filemanager::BrowserTab& activeTab() const noexcept { return m_tabs.activeTab(); }
  [[nodiscard]] filemanager::DirectorySession& activeSession() noexcept { return activeTab().session; }
  [[nodiscard]] const filemanager::DirectorySession& activeSession() const noexcept { return activeTab().session; }
  void navigate(const std::filesystem::path& path, bool recordHistory = true, std::string_view revealName = {}) {
    auto& tab = activeTab();
    if (tab.hasActiveAdminSession()
        && (filemanager::isTrashTabPath(path)
            || filemanager::isNetworkTabPath(path)
            || !filemanager::smbServerHost(path.native()).empty())) {
      setStatus(
          filemanager::isTrashTabPath(path) ? "Wastebin is unavailable in Administrator Mode"
                                            : "Network browsing is unavailable in Administrator Mode"
      );
      return;
    }
    tab.session.setNextEnumerateUserInitiated(tab.hasActiveAdminSession());
    tab.session.navigate(path, recordHistory, revealName);
  }
  void navigateLocation(filemanager::BrowserLocation location, bool recordHistory = true);
  void navigateBack();
  void navigateForward();
  void navigateUp();
  void jumpBackHistory(std::size_t steps);
  void jumpForwardHistory(std::size_t steps);
  void openHistoryMenu(bool forward, float x, float y);
  [[nodiscard]] std::filesystem::path initialWindowLocation() const;
  [[nodiscard]] std::filesystem::path resolveStartupLocationPath() const;
  [[nodiscard]] std::filesystem::path resolveNewTabPath() const;
  [[nodiscard]] std::optional<std::size_t> newTabInsertIndex() const;
  [[nodiscard]] bool handleWindowCloseRequest();
  [[nodiscard]] bool confirmCloseWithOperations();
  void performWindowClose();
  void saveWindowSessionState();
  void restoreWindowTabs();
  void startInstanceCoordinator();
  void startFileManagerBus();
  void activateWindow(std::string_view activationToken);
  bool openExternalPaths(bool reveal, const std::vector<std::filesystem::path>& paths);
  void recordLocationVisit(filemanager::BrowserTab& tab);
  void recordFileOpen(const std::filesystem::path& path);
  void closeLocationAutocomplete();
  bool acceptLocationAutocompleteTab();
  void openArchiveMember(const std::filesystem::path& member, bool withApplication);
  void copyArchiveMembers();
  void extractArchiveMembersTo();
  void showArchiveMemberProperties(const std::filesystem::path& member);
  void materialiseArchiveSelection(
      std::vector<std::string> members, std::function<void(const FileOperationManager::Operation&)> ready
  );
  void enumerate(const std::filesystem::path& path) {
    auto& tab = activeTab();
    recordAdminTabUserActivity(tab);
    tab.session.enumerate(path);
  }
  void navigateTrash() {
    if (activeTab().hasActiveAdminSession()) {
      setStatus("Wastebin is unavailable in Administrator Mode");
      return;
    }
    activeSession().navigateTrash();
  }
  void restoreWastebinSelection(bool chooseDestination);
  void confirmTrashSelection();
  void confirmEmptyWastebin();
  void emptyWastebinAfterConfirmation(filemanager::TabId originatingTab, int response);
  void pinPlace(const std::filesystem::path& path);
  void sortEntries() { activeSession().sortEntries(); }
  void persistFileViewState();
  void persistFileViewStateForTab(filemanager::BrowserTab& tab, filemanager::FileListHeaderController& header);
  void cancelAllListHeaderGestures();
  void saveCurrentFolderView(bool reset);
  void applyFileViewPreferences(const toml::table& previous, bool resetActiveFolder = false);
  [[nodiscard]] filemanager::TabViewState directoryViewForPath(const std::filesystem::path& path) const;
  [[nodiscard]] bool hasSavedDirectoryViewMode(const std::filesystem::path& path) const;
  void updateWindowTitle();
  [[nodiscard]] std::unique_ptr<Flex> buildHeaderAppBar();
  [[nodiscard]] std::unique_ptr<Flex> buildWindowDecorationStrip();
  void syncWindowDecorations(bool sendPreference);
  void minimizeMainWindow();
  void toggleMaximizeMainWindow();
  void closeMainWindowFromDecoration();
  void addWindowResizeAreas(Flex& root);
  void layoutWindowDragAreas(Renderer& renderer, float width, float height);
  void updateAdminHeaderUi(int headerWidth = 0);
  bool
  enterAdministratorMode(filemanager::TabId tabId, std::optional<std::filesystem::path> targetDirectory = std::nullopt);
  void
  finishAdministratorMode(filemanager::TabId tabId, const std::string& statusMessage = {}, bool modeDisabled = false);
  void recordAdminTabUserActivity(filemanager::BrowserTab& tab);
  [[nodiscard]] filemanager::TabManager::Callbacks makeTabManagerCallbacks();
  [[nodiscard]] static std::filesystem::path defaultTabPath();
  filemanager::TabId openNewTab();
  filemanager::TabId openFolderInNewTab(const std::filesystem::path& path, bool activate);
  filemanager::TabId duplicateTab(filemanager::TabId tabId);
  bool activateTab(filemanager::TabId tabId);
  bool activateRelativeTab(int delta);
  bool closeTab(filemanager::TabId tabId);
  bool closeOtherTabs(filemanager::TabId keepTabId);
  bool closeTabsToRight(filemanager::TabId pivotTabId);
  filemanager::TabId reopenClosedTab();
  void setAlwaysShowTabBar(bool show);
  void setOpenTabsInBackground(bool background);
  bool openApplicationMenu(float x, float y, std::size_t menuIndex = 0) {
    return m_menus.openApplicationMenu(x, y, menuIndex);
  }
  [[nodiscard]] std::vector<ContextMenuControlEntry> fileMenuEntries() const { return m_menus.fileMenuEntries(); }
  [[nodiscard]] std::vector<ContextMenuControlEntry> editMenuEntries() const { return m_menus.editMenuEntries(); }
  [[nodiscard]] std::vector<ContextMenuControlEntry> viewMenuEntries() const { return m_menus.viewMenuEntries(); }
  [[nodiscard]] std::vector<ContextMenuControlEntry> toolsMenuEntries() { return m_menus.toolsMenuEntries(); }
  [[nodiscard]] std::vector<ContextMenuControlEntry> helpMenuEntries() const { return m_menus.helpMenuEntries(); }
  void launchNewWindow(const std::filesystem::path& path);
  void restoreSelection(bool chooseFirst = false) { m_selection.restoreSelection(chooseFirst); }
  using SelectionChange = filemanager::SelectionChange;
  [[nodiscard]] bool
  hasActiveGesture(bool includeStatusResize = true, bool includeListHeader = true, bool includeTabBar = true) const;
  [[nodiscard]] bool canChangeSelection() const;
  void changeSelection(SelectionChange change) { m_selection.changeSelection(change); }
  void activateSelected();
  void handleTransferReportAction(const FileOperationManager::Operation& operation, std::string_view action);
  void openProperties(const std::filesystem::path& path);
  filemanager::SettingsWindow& settingsWindow();
  void openPreferences();
  void openOptionalDependencies();
  void showPreferenceColorPicker(std::string title, Color initial, std::function<void(Color)> apply);
  void goToLinkTarget(const std::filesystem::path& link);
  void activatePath(const std::filesystem::path& path);
  void activatePointerItem(std::size_t index) { m_selection.activatePointerItem(index); }
  void activatePointerMiddleItem(std::size_t index);
  void openFolderWithMiddleClick(filemanager::BrowserLocation target);
  void setStatus(std::string text);
  void updateNavigationControls();
  void updateSelectionSummary();
  static std::string formatCount(std::size_t count);
  void updateStatusBar();
  void togglePatternSelection();
  void closePatternSelection();
  void editPatternSelection(filemanager::PatternSelection::Options options);
  void refreshPatternSelection();
  void updateSearchStatus() { m_searchBarController.updateStatus(); }
  std::unique_ptr<Flex> buildStatusRow(float fontSize);
  void cancelFileGesture() {
    if (!m_transfers.switchingDragTab())
      m_transfers.cancelFileGesture();
  }
  void textPrompt(
      std::string title, std::string message, bool password, std::function<void(std::optional<std::string>)> response
  );
  void applyViewScale();
  void adjustViewScale(float value);
  void setGridMode(bool gridMode);
  void setViewMode(filemanager::BrowseViewMode mode);
  void syncViewSelector();
  void selectColumnEntry(std::size_t slot, const std::filesystem::path& directory, const std::filesystem::path& entry);
  void
  selectColumnEntryNow(std::size_t slot, const std::filesystem::path& directory, const std::filesystem::path& entry);
  std::optional<std::filesystem::path> dropDestination(float x, float y, bool incoming = false) const {
    return m_transfers.dropDestination(x, y, incoming);
  }
  using SavedPlace = filemanager::SavedPlace;
  using PlacePathResolution = filemanager::PlacePathResolution;
  using SelectionInfo = filemanager::SelectionInfo;
  using PasteRequest = filemanager::PasteRequest;
  using PasteSelection = filemanager::PasteSelection;
  using DropValidation = filemanager::FileTransferController::DropValidation;
  struct CreateRequest {
    filemanager::TabId tabId = filemanager::kInvalidTabId;
    std::uint64_t navigation = 0;
    std::filesystem::path destination;
  };
  struct InlineRenameTarget {
    std::uint64_t operationId = 0;
    filemanager::TabId tabId = filemanager::kInvalidTabId;
    std::filesystem::path source;
  };
  std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
  void confirmPermanentDelete();
  void createNewItem(int id);
  void handleLocationInputAction(int id);
  void submitLocationInput(std::string value);
  void rebuildBreadcrumbs();
  [[nodiscard]] filemanager::AddressBarMenuController::Callbacks makeAddressBarMenuCallbacks();
  void refreshSearchQuery(std::string query);
  void focusSearch();
  void toggleSearch();
  void closeSearch();
  void resetSearchSelection();
  void syncSearchUi() { m_searchBarController.syncUi(); }
  void applyActiveView();
  void loadSearchView();
  void configureSearchBackend(filemanager::DirectorySession& session);
  void toggleSearchOption(bool filemanager::SearchOptions::* option);
  void selectSearchScope(filemanager::SearchSelection selection);
  [[nodiscard]] std::pair<filemanager::SearchSelection, std::optional<filemanager::CustomSearch>>
  defaultSearchSelection() const;
  void refreshSearchSettings(const filemanager::SearchSettings& previous);
  [[nodiscard]] filemanager::ModalDialogHost& activeModalDialog() {
    return m_customSearches.isChildOpen() ? m_customSearches.childHost() : m_modalDialog;
  }
  bool activateArchiveAction(int id);
  void showCompressDialog(std::vector<std::string> sources, const std::string& baseName, bool canGzip);
  void selectSearchMode(filemanager::SearchMode mode);
  void updateSearchThumbnails(Renderer& renderer);
  void updateSearchFolderCounts();
  void releaseSearchThumbnails();
  void setLocationEditMode(bool editing, bool preserveOutsideClickFocus = false);
  void deferCancelLocationEdit();
  void pasteLocationFromClipboard();
  void setSortField(FileDialogSortField field);
  void toggleSortOrder();
  void prepareFrame(bool needsUpdate, bool needsLayout);
  void handlePointer(const PointerEvent& event);
  void dispatchPointer(const PointerEvent& event);
  void syncTooltipHover();
  void handleKeyboard(const KeyboardEvent& event);
  void handleWindowKeyEvent(const KeyboardEvent& event);
  bool dispatchApplicationShortcut(
      const filemanager::shortcuts::Definition& shortcut, const KeyboardEvent& event, bool gridFocused
  );
  [[nodiscard]] const FileEntry* selectedPreviewEntry();
  void syncFilePreview(filemanager::FilePreview& preview, filemanager::PreviewMode mode, int side);
  void setPreviewMode(filemanager::PreviewMode mode);
  void togglePreviewPane();
  void applyThumbnailLimits();
  void syncRelativeTimeRefreshTimer();
  void syncSelectionDependencyHint();
  void inspectThumbnailCache(bool clear);
  void manageCache(filemanager::FilesCache cache, bool clear, std::function<void(std::string)> onResult);
  void setThumbnailPolicy(filemanager::ThumbnailPolicy policy);
  [[nodiscard]] bool openQuickLook();
  void attachPreviewPane(Flex& host, float dividerWidth, const ColorSpec& fill);
  [[nodiscard]] bool canOpenPreviewed(const FileEntry* entry, bool with);
  void openPreviewed(bool with);
  void layoutPreviewPane(float available, float dividerSpace);
  void renderPreviewPane(Renderer& renderer);
  [[nodiscard]] bool handlePreviewDivider(const PointerEvent& event, float x, float y);
  void syncNetworkExplorerViews();
  void openNetworkDeviceMenu(const std::string& deviceId, float x, float y);
  void syncPreviewPaneMode();
  void handleNetworkDeviceSelected(const std::string& deviceId);
  void handleNetworkDeviceActivated(const std::string& deviceId);
  void openNetworkDestination(const net::discovery::FilesystemDestination& dest);
  void browseNetworkDeviceSmbShares(const net::discovery::DiscoveredDevice& device);
  [[nodiscard]] bool handleSidebarKeyboardNavigation(std::uint32_t sym, std::uint32_t mods);

  void openLocationContextMenu(float x, float y, bool highlightOnOpen);
  void openFocusedContextMenu();
  void syncProgressWindow();
  [[nodiscard]] std::optional<std::filesystem::path> checksumTarget() const;
  [[nodiscard]] ContextMenuControlEntry checksumMenuEntry() const;
  void showChecksumDialog();

  void requestQuit(ToplevelSurface* parent = nullptr);
  void showDialog(
      std::string title, std::string message, std::vector<filemanager::DialogChoice> choices,
      std::function<void(int)> response, ToplevelSurface* parent = nullptr,
      filemanager::DialogStyle style = filemanager::DialogStyle::Standard
  );
  void closeDialog(int response);
  void cancelStatusFreeSpaceQuery() { activeTab().cancelStatusFreeSpaceQuery(); }
  void queryStatusFreeSpaceAsync(const std::filesystem::path& path) { activeTab().queryStatusFreeSpaceAsync(path); }
  void cancelSelectionInfoQuery() { activeTab().cancelSelectionInfoQuery(); }
  void querySelectionInfoAsync(const std::filesystem::path& path) { activeTab().querySelectionInfoAsync(path); }
  [[nodiscard]] bool currentDirectoryWritable() const { return activeSession().currentDirectoryWritable(); }
  [[nodiscard]] std::vector<std::string> selectedPaths() const { return activeTab().selectedPathsOrdered(); }
  [[nodiscard]] std::vector<std::string> selectedOperationPaths() const;
  [[nodiscard]] std::optional<std::pair<std::filesystem::path, bool>> symlinkSelection() const {
    return activeTab().symlinkSelection();
  }
  struct SymlinkDialogHandlers {
    std::function<std::optional<filemanager::ModalDialogHost::SymlinkError>(const std::string&, const std::string&)>
        onSubmit;
    std::function<void(const std::string&)> onBrowseTarget;
    std::function<void()> onDismiss;
  };
  [[nodiscard]] SymlinkDialogHandlers makeSymlinkDialogHandlers();
  void duplicateSelection();
  void createSelectionSymlink();
  void showSymlinkDialog();
  void pasteClipboard() { m_clipboard.pasteClipboard(); }
  bool recordPasteCompletion(const FileOperationManager::Operation& operation) {
    return m_clipboard.recordPasteCompletion(operation);
  }
  void applyPendingPasteSelection() { m_clipboard.applyPendingPasteSelection(); }
  void finishPendingTransferReveal(Renderer& renderer) { m_clipboard.finishPendingTransferReveal(renderer); }
  void copyToDesktopClipboard(bool cut) {
    if (activeSession().browsingArchive()) {
      if (!cut)
        copyArchiveMembers();
      return;
    }
    m_clipboard.copyToDesktopClipboard(cut);
  }
  void writeDesktopClipboard(std::string payload, const char* mime) {
    m_clipboard.writeDesktopClipboard(std::move(payload), mime);
  }
  void beginRename();
  void beginRenamePath(const std::filesystem::path& path);
  void cancelRename();
  void syncSortControls();
  void applyFilesPreferences(const toml::table& previous);

  ConfigService m_configService{ConfigService::SettingsAccess::InheritanceOnly};
  filemanager::FileManagerSettings m_settings{m_configService};
  filemanager::FilesRuntimeState m_runtimeState;
  float m_networkGridZoom{m_runtimeState.loadNetworkGridZoom()};
  float m_networkListZoom{m_runtimeState.loadNetworkListZoom()};
  filemanager::RecentActivityStore m_recentActivity;
  filemanager::SearchHistoryStore m_searchHistory;
  filemanager::InstanceCoordinator m_instanceCoordinator;
  filemanager::FileManagerBus m_fileManagerBus;
  Timer m_instanceRetryTimer;
  std::optional<std::pair<filemanager::TabId, std::filesystem::path>> m_lastRecordedLocation;
  bool m_showingLocationSuggestions = false;
  StartupOptions m_startupOptions;
  HttpClient m_httpClient;
  nythera::theme::ThemeService m_themeService{m_configService, m_httpClient};
  FileWatcher m_settingsFileWatcher;
  FileWatchPollSource m_settingsFileWatchSource{m_settingsFileWatcher};
  filemanager::FilesAppearanceController m_appearance{
      m_configService,
      m_settings,
      m_themeService,
      m_renderContext,
      m_settingsFileWatcher,
      [this] {
        if (m_settingsWindow)
          m_settingsWindow->updateTheme();
        if (m_surface)
          m_surface->requestLayout();
      },
  };
  ConfigPollSource m_configPollSource{m_configService};
  NativeDataTransfer m_transfer;
  std::unique_ptr<NativeTextClipboard> m_textClipboard;
  TextInputService m_textInputService;
  WaylandConnection m_wayland;
  GlSharedContext m_sharedContext;
  RenderContext m_renderContext;
  AnimationManager m_menuAnimations;
  filemanager::PatternSelectionBar m_patternBar{
      m_menuAnimations,
      {
          .edit = [this](auto options) { editPatternSelection(std::move(options)); },
          .close = [this] { closePatternSelection(); },
          .layout =
              [this] {
                if (m_surface)
                  m_surface->requestLayout();
              },
      },
  };
  std::unique_ptr<SelectDropdownPopup> m_patternDropdown;
  filemanager::StatusSelectionSize m_statusSelectionSize{[this] { updateStatusBar(); }};
  GioPollSource m_gioPollSource;
  FileOperationManager m_operations;
  ThumbnailService m_pickerThumbnails{
      ThumbnailService::CacheBackend::FreedesktopPng, filemanager::preview::provideThumbnail, "Nythera Files"
  };
  filemanager::SearchThumbnails m_searchThumbnails{m_pickerThumbnails, [this] {
                                                     if (m_surface)
                                                       m_surface->requestUpdate();
                                                   }};
  filemanager::FilePreview m_selectionPreview{m_pickerThumbnails, [this] {
                                                if (m_surface)
                                                  m_surface->requestLayout();
                                              }};
  filemanager::network::NetworkDevicePreview m_networkDevicePreview;
  filemanager::FilePreview m_quickLook{m_pickerThumbnails, [this] { m_modalDialog.requestLayout(); }};
  ThumbnailService::Subscription m_thumbnailPendingSub;
  LayerPopupHostRegistry m_pickerHosts;
  std::unique_ptr<FileDialogPopup> m_destinationPicker;
  std::unique_ptr<ToplevelSurface> m_surface;
  std::unique_ptr<PropertiesWindow> m_propertiesWindow;
  std::unique_ptr<filemanager::SettingsWindow> m_settingsWindow;
  filemanager::ProgressWindow m_progressWindow{
      m_wayland, m_renderContext, m_settings, m_operations, [this](ToplevelSurface* parent) { requestQuit(parent); }
  };
  filemanager::ModalDialogHost m_modalDialog{
      m_wayland,
      m_renderContext,
      m_settings,
      m_runtimeState,
      {
          .defaultParent = [this] { return m_surface ? m_surface.get() : m_progressWindow.surface(); },
          .isMainWindowOpen = [this] { return m_windowOpen; },
          .mainSurface = [this] { return m_surface.get(); },
          .progressSurface = [this] { return m_progressWindow.surface(); },
          .syncProgressWindow = [this] { syncProgressWindow(); },
          .setStatus = [this](std::string text) { setStatus(std::move(text)); },
      },
  };
  filemanager::IntegrationDialogController m_integrationDialogs{m_modalDialog, m_settings};
  filemanager::CustomActionDialogController m_customActionDialog{m_modalDialog, m_settings};
  filemanager::ContextMenuDialogController m_contextMenuDialog{m_modalDialog, m_settings};
  filemanager::CustomSearchDialogController m_customSearches{
      m_wayland,
      m_renderContext,
      m_configService,
      m_settings,
      m_runtimeState,
      m_modalDialog,
      {
          .activeTabId = [this] { return activeTab().id; },
          .currentPath = [this] { return activeSession().path(); },
          .activeCustomProfile = [this] -> std::optional<std::string> {
            const auto& selection = activeSession().searchSelection();
            if (selection.scope == filemanager::SearchScope::Custom)
              return selection.profile;
            return std::nullopt;
          },
          .isWindowOpen = [this] { return m_windowOpen; },
          .selectCustomSearch =
              [this](std::string name) {
                selectSearchScope({.scope = filemanager::SearchScope::Custom, .profile = std::move(name)});
              },
          .closeDestinationPicker =
              [this] {
                if (m_destinationPicker && m_destinationPicker->isOpen())
                  m_destinationPicker->closeFileDialogWithoutResult();
                FileDialog::cancelIfPending();
              },
          .onStatus = [this](std::string text) { setStatus(std::move(text)); },
      },
  };
  filemanager::ChecksumDialogController m_checksumDialog{
      m_modalDialog,
      m_transfer,
      m_wayland,
      {
          .writeClipboardText =
              [this](std::string text) { writeDesktopClipboard(std::move(text), "text/plain;charset=utf-8"); },
          .isPickerOpen = [this] { return m_destinationPicker && m_destinationPicker->isOpen(); },
          .closePicker =
              [this] {
                if (m_destinationPicker && m_destinationPicker->isOpen()) {
                  m_destinationPicker->closeFileDialogWithoutResult();
                  FileDialog::cancelIfPending();
                }
              },
      },
  };
  filemanager::HelpDialogController m_helpDialog{
      m_modalDialog,
      m_wayland,
      {
          .mainSurface = [this] { return m_surface.get(); },
          .onStatus = [this](std::string text) { setStatus(std::move(text)); },
          .copyText =
              [this](const std::string& text) {
                return m_transfer.setSelection({{"text/plain;charset=utf-8", text}}, m_wayland.lastInputSerial());
              },
          .shortcutActions =
              [this] { return std::span<const filemanager::shortcuts::Definition>(m_settings.shortcutActions()); },
          .shortcutOverrides = [this] -> const filemanager::shortcuts::Overrides& {
            return m_settings.shortcutOverrides();
          },
      },
  };
  InputDispatcher m_dispatcher;
  filemanager::FileListHeaderController m_listHeader{
      m_settings,
      m_wayland,
      m_dispatcher,
      makeListHeaderCallbacks(0),
  };
  filemanager::PathResolutionCache m_pathCache;
  filemanager::PlacesSidebarController m_places{
      m_settings,
      m_runtimeState,
      m_operations,
      m_pathCache,
      {
          .currentPath = [this] { return activeSession().path(); },
          .isBrowsingTrash = [this] { return activeSession().browsingTrash(); },
          .isQuitting = [this] { return m_quitting; },
          .sidebarWidth = [this] { return m_sidebarWidth; },
          .hasPendingClipboardOrRename =
              [this] {
                return m_clipboard.pendingClipboardReads() > 0
                    || m_renamePath.has_value()
                    || m_pendingInlineRenamePath.has_value();
              },
          .onNavigate =
              [this](const std::filesystem::path& path, bool recordHistory) { navigate(path, recordHistory); },
          .onShowMenu = [this](
                            std::vector<ContextMenuControlEntry> entries, float x, float y
                        ) { m_menus.showPlacesMenu(std::move(entries), x, y); },
          .onInputSerial = [this](std::uint32_t serial) { m_lastInputSerial = serial; },
          .onTextPrompt = [this](
                              std::string title, std::string message, bool password,
                              std::function<void(std::optional<std::string>)> response
                          ) { textPrompt(std::move(title), std::move(message), password, std::move(response)); },
          .onShowDialog =
              [this](
                  std::string title, std::string message, std::vector<std::pair<std::string, int>> choices,
                  std::function<void(int)> response
              ) {
                std::vector<filemanager::DialogChoice> actions;
                actions.reserve(choices.size());
                // GMountOperation supplies labels and indices without action roles.
                // Translate those provider choices at the boundary for compatibility.
                for (auto& [label, result] : choices) {
                  const bool destructive = result != 0
                      && (label.contains("Delete")
                          || label == "Quit"
                          || label == "Empty Wastebin"
                          || label.starts_with("Replace"));
                  const auto style = destructive ? filemanager::DialogChoiceStyle::Destructive
                      : label == "Cancel"        ? filemanager::DialogChoiceStyle::Cancel
                                                 : filemanager::DialogChoiceStyle::Normal;
                  actions.push_back({std::move(label), result, style});
                }
                showDialog(std::move(title), std::move(message), std::move(actions), std::move(response));
              },
          .onStatus = [this](std::string text) { setStatus(std::move(text)); },
          .onUpdateNavigationControls = [this] { updateNavigationControls(); },
          .onRequestLayout =
              [this] {
                if (m_surface)
                  m_surface->requestLayout();
              },
          .onRequestRedraw =
              [this] {
                if (m_surface)
                  m_surface->requestRedraw();
              },
          .onSetCursorShape =
              [this](std::uint32_t serial, std::uint32_t shape) {
                m_wayland.setCursorShape(serial, static_cast<wp_cursor_shape_device_v1_shape>(shape));
              },
          .onCancelPointerCapture = [this] { m_dispatcher.cancelPointerCapture(); },
          .onPointerAxis =
              [this](const PointerEvent& event, float x, float y) {
                m_dispatcher.pointerAxis(
                    x, y, event.axis, event.axisSource, event.axisValue, event.axisDiscrete, event.axisValue120,
                    event.axisLines, event.axisGestureSerial
                );
              },
          .onClearDropPlace = [this] { m_transfers.clearDropPlace(); },
          .onMountRemoved = [this](
                                const std::filesystem::path& mountPath
                            ) { m_tabs.handleMountRemoved(mountPath, defaultTabPath()); },
          .onMiddleClickPlace =
              [this](const filemanager::Place& place) {
                if (place.identity == "personal:trash")
                  openFolderInNewTab(std::filesystem::path("trash:/"), false);
                else if (place.identity == "network:browse")
                  openFolderInNewTab(std::filesystem::path("network:/"), false);
                else if (place.mounted && !place.path.empty())
                  openFolderWithMiddleClick(place.path);
              },
          .isBrowsingRecent = [this] { return activeSession().browsingRecent(); },
          .frequentLocations =
              [this] {
                (void)m_recentActivity.load();
                return m_recentActivity.frequentLocations(
                    static_cast<std::size_t>(m_settings.frequentLocationsCount())
                );
              },
          .onTogglePinFrequentLocation =
              [this](const std::filesystem::path& path, bool pin) {
                (void)m_recentActivity.update([&](auto& store) { return store.setPinned(path, pin); });
              },
          .onShowFrequentMenu = [this](
                                    auto entries, const Node& trigger, auto activate
                                ) { m_menus.openFrequentMenu(std::move(entries), trigger, std::move(activate)); },
          .onRemoveFrequentLocation =
              [this](const std::filesystem::path& path) {
                (void)m_recentActivity.update([&](auto& store) { return store.removeLocation(path); });
              },
          .onExcludeFrequentLocation =
              [this](const std::filesystem::path& path) {
                (void)m_recentActivity.update([&](auto& store) { return store.excludeLocation(path); });
              },
      },
  };
  Timer m_statusMessageTimer;
  Timer m_relativeTimeRefreshTimer;

  filemanager::ColumnMetadataController m_columnMetadata{
      m_settings,
      {
          .activeTab = [this] -> filemanager::BrowserTab& { return activeTab(); },
          .sortField = [this] { return activeListHeader().sortField(); },
          .canReorder = [this] { return !hasActiveGesture() && !m_renamePath; },
          .rowsChanged =
              [this](bool reordered) {
                if (m_grid) {
                  m_grid->notifyDataChanged();
                  if (reordered)
                    restoreSelection(false);
                }
                if (m_surface)
                  m_surface->requestLayout();
              },
      },
  };
  filemanager::NetworkDiscoveryController m_networkDiscovery;
  std::unordered_map<std::string, std::string> m_networkDeviceLabels;
  filemanager::GvfsShareOpener m_shareOpener{filemanager::MountPromptCallbacks{
      .onTextPrompt = [this](
                          std::string title, std::string message, bool password,
                          std::function<void(std::optional<std::string>)> cb
                      ) { m_modalDialog.textPrompt(std::move(title), std::move(message), password, std::move(cb)); },
      .onShowDialog =
          [this](
              std::string title, std::string message, std::vector<std::pair<std::string, int>> choices,
              std::function<void(int)> response
          ) {
            std::vector<filemanager::DialogChoice> actions;
            actions.reserve(choices.size());
            for (auto& [label, result] : choices) {
              const auto style =
                  label == "Cancel" ? filemanager::DialogChoiceStyle::Cancel : filemanager::DialogChoiceStyle::Normal;
              actions.push_back({std::move(label), result, style});
            }
            showDialog(std::move(title), std::move(message), std::move(actions), std::move(response));
          },
  }};
  filemanager::WastebinMaintenanceController m_wastebinMaintenance{
      m_settings,
      m_runtimeState,
      m_operations,
      {
          .isWindowOpen = [this] { return m_windowOpen; },
          .isQuitting = [this] { return m_quitting; },
          .hasActiveDeviceOperations = [this] { return m_places.hasActiveDeviceOperations(); },
          .onItemsRemoved =
              [this] {
                for (const auto& tab : m_tabs.tabs()) {
                  if (tab->session.browsingTrash())
                    tab->session.refreshPreservingSelection(false);
                }
              },
      },
  };
  struct PaneSlot {
    filemanager::TabId paneId = filemanager::kInvalidTabId;
    Flex* container = nullptr;
    Flex* activeBar = nullptr;
    Flex* adminBadge = nullptr;
    Glyph* adminShield = nullptr;
    Button* closeButton = nullptr;
    float closeButtonOpacity = 0.0F;
    bool closeButtonTargetVisible = false;
    AnimationManager::Id closeButtonAnimId = 0;
    std::unique_ptr<filemanager::FileListHeaderController> ownedListHeader;
    filemanager::FileListHeaderController* listHeader = nullptr;
    Node* listHeaderNode = nullptr;
    Node* listHeaderSeparator = nullptr;
    Flex* listingRow = nullptr;
    Node* horizontalScrollbar = nullptr;
    VirtualGridView* grid = nullptr;
    std::unique_ptr<VirtualGridAdapter> adapter;
    std::unique_ptr<filemanager::FolderColumns> folderColumns;
    filemanager::network::NetworkExplorerView* networkExplorer = nullptr;
  };

  struct SplitDividerSlot {
    filemanager::SplitNode* node = nullptr;
    InputArea* area = nullptr;
    Box* line = nullptr;
    LayoutRect bounds{};
  };

  struct ActiveSplitResize {
    std::size_t dividerIndex = 0;
    filemanager::SplitNode* node = nullptr;
    LayoutRect bounds{};
  };

  struct SplitDividerClick {
    std::size_t dividerIndex = 0;
    std::uint32_t timeMs = 0;
    float x = 0.0F;
    float y = 0.0F;
  };

  [[nodiscard]] std::unique_ptr<VirtualGridAdapter> makeAdapter(std::size_t slotIndex);
  void setPaneAdapterRenderers(Renderer* renderer);
  [[nodiscard]] filemanager::FileListHeaderController::Callbacks makeListHeaderCallbacks(std::size_t slotIndex);
  [[nodiscard]] std::unique_ptr<filemanager::FileListHeaderController>
  makeAuxListHeaderController(std::size_t slotIndex);
  void buildSplitWorkspace(Flex& fileViewRow);
  void detachSplitWorkspace();
  void syncPaneBindings();
  void syncPaneNetworkMode(std::size_t slotIndex);
  void syncSplitLayout(Renderer& renderer);
  void updateSplitPaneHeaderStyles();
  void updateSplitPaneHover(filemanager::TabId hoveredPaneId);
  void setPaneCloseButtonVisible(std::size_t slotIndex, bool show, bool animate);
  [[nodiscard]] bool isPointOverSplitCloseButton(float x, float y) const;
  void applyPaneViewState(std::size_t slotIndex);
  bool handleSplitPointer(const PointerEvent& event, float x, float y);
  [[nodiscard]] std::pair<filemanager::TabId, VirtualGridView*> paneAt(float x, float y) const;
  [[nodiscard]] std::size_t activePaneSlotIndex() const noexcept;
  [[nodiscard]] filemanager::FileListHeaderController& activeListHeader() noexcept;
  [[nodiscard]] const filemanager::FileListHeaderController& activeListHeader() const noexcept;
  [[nodiscard]] PaneSlot* findPaneSlot(filemanager::TabId paneId) noexcept;
  [[nodiscard]] const PaneSlot* findPaneSlot(filemanager::TabId paneId) const noexcept;
  [[nodiscard]] filemanager::BrowserTab* paneForSlot(std::size_t slotIndex) const noexcept;
  void splitActivePane(filemanager::SplitDirection direction);
  void openLocationInSplit(const filemanager::BrowserLocation& location, filemanager::SplitDirection direction);
  void moveTabToActiveSplit(filemanager::TabId sourceTabId, filemanager::SplitDirection direction);
  void closeSplitPane(filemanager::TabId paneId);
  void focusNextSplitPane();

  Flex* m_splitContainer = nullptr;
  std::array<PaneSlot, filemanager::kMaxPanesPerTab> m_paneSlots{};
  std::array<SplitDividerSlot, filemanager::kMaxPanesPerTab - 1> m_splitDividers{};
  std::optional<ActiveSplitResize> m_activeSplitResize;
  std::optional<SplitDividerClick> m_lastSplitDividerClick;
  std::size_t m_activePaneSlot = 0;
  filemanager::TabId m_hoveredSplitPaneId = filemanager::kInvalidTabId;
  filemanager::TabId m_preserveColumnModeTabId = filemanager::kInvalidTabId;
  std::uint64_t m_splitLayoutRevision = 0;

  std::unique_ptr<Flex> m_root;
  filemanager::DesktopDecorationPolicy m_desktopDecorationPolicy = filemanager::DesktopDecorationPolicy::Frameless;
  Flex* m_decorationStrip = nullptr;
  InputArea* m_decorationMoveArea = nullptr;
  Button* m_minimizeButton = nullptr;
  Button* m_maximizeButton = nullptr;
  Button* m_closeButton = nullptr;
  Flex* m_appBar = nullptr;
  InputArea* m_windowMoveArea = nullptr;
  std::array<InputArea*, 8> m_windowResizeAreas{};
  Flex* m_appBrandContainer = nullptr;
  Flex* m_adminHeaderContainer = nullptr;
  Box* m_adminHeaderSeparator = nullptr;
  Glyph* m_adminHeaderShield = nullptr;
  Label* m_adminHeaderLabel = nullptr;
  Button* m_adminFinishButton = nullptr;
  int m_lastHeaderWidth = 1120;
  std::function<std::optional<bool>(const std::filesystem::path&)> m_unprivilegedDirectoryAccessibleHook;
  filemanager::AddressBar* m_addressBar = nullptr;
  filemanager::AddressBarMenuController m_addressBarMenu{makeAddressBarMenuCallbacks()};
  Flex* m_sidebar = nullptr;
  Flex* m_sidebarDivider = nullptr;
  Flex* m_previewPane = nullptr;
  Flex* m_filePreviewRoot = nullptr;
  Flex* m_networkPreviewRoot = nullptr;
  Flex* m_previewDivider = nullptr;
  std::string m_selectedNetworkDeviceId;
  bool m_enumeratingNetworkSmb = false;
  std::string m_networkPreviewStatus;
  Flex* m_quickLookContent = nullptr;
  filemanager::PreviewMode m_lastVisiblePreviewMode = filemanager::PreviewMode::Full;
  float m_previewWidth = 320.0F;
  float m_previewWidthLimit = 800.0F;
  std::optional<float> m_previewResize;
  bool m_quickLookOpen = false;
  Flex* m_statusDivider = nullptr;
  Flex* m_statusStrip = nullptr;
  bool m_resizingStatus = false;
  float m_statusDragY = 0.0F;
  float m_statusDragHeight = 42.0F;
  float m_statusHeight = 42.0F;
  std::chrono::steady_clock::time_point m_statusMessageUntil;
  std::string m_statusMessage;
  float m_sidebarWidth = 220.0F;
  bool m_resizingSidebar = false;
  float m_sidebarDragOffset = 0.0F;
  float m_sidebarDragWidth = 0.0F;
  std::uint32_t m_pointerSerial = 0;
  VirtualGridView* m_grid = nullptr;
  Input* m_locationInput = nullptr;
  Label* m_statusLabel = nullptr;
  Label* m_statusDetailLabel = nullptr;
  Label* m_networkCoverageLabel = nullptr;
  Flex* m_statusSummary = nullptr;
  filemanager::InlineSettingsHint* m_selectionDependencyHint = nullptr;
  Flex* m_transferStatusRow = nullptr;
  Glyph* m_transferStatusIcon = nullptr;
  Label* m_transferStatusOpLabel = nullptr;
  ProgressBar* m_transferStatusProgress = nullptr;
  Label* m_transferStatusPercentLabel = nullptr;
  Label* m_transferStatusBytesLabel = nullptr;
  Label* m_transferStatusSpeedLabel = nullptr;
  struct TransferStatusThrottleState {
    bool active = false;
    std::size_t count = 0;
    bool anyVerifying = false;
    std::size_t pausedCount = 0;
    std::size_t queuedCount = 0;
    std::string opLabel;
    std::chrono::steady_clock::time_point lastUpdated;
  } m_transferStatusThrottle;
  Button* m_backButton = nullptr;
  Button* m_forwardButton = nullptr;
  Button* m_upButton = nullptr;
  Button* m_refreshButton = nullptr;
  ActionReveal* m_fileControlsReveal = nullptr;
  Button* m_splitButton = nullptr;
  std::array<Button*, 3> m_viewButtons{};
  std::unique_ptr<Adapter> m_adapter;
  filemanager::TabManager m_tabs;
  filemanager::ProtectedFileManager m_protectedFiles{
      m_tabs,
      {
          .grid = [this] { return m_grid; },
          .onStatus = [this](std::string text) { setStatus(std::move(text)); },
          .onThumbnailReady =
              [this] {
                bool anyNotified = false;
                for (const auto& slot : m_paneSlots) {
                  if (slot.paneId != filemanager::kInvalidTabId && slot.grid != nullptr) {
                    slot.grid->notifyDataChanged();
                    anyNotified = true;
                  }
                }
                if (!anyNotified && m_grid != nullptr)
                  m_grid->notifyDataChanged();
                if (m_grid != nullptr)
                  restoreSelection();
              },
      },
  };
  filemanager::FileSelectionController m_selection{
      m_tabs,
      m_dispatcher,
      {
          .grid = [this] { return m_grid; },
          .mainSurface = [this] { return m_surface.get(); },
          .canChangeSelection = [this] { return canChangeSelection(); },
          .keyboardModifiers = [this] { return m_keyboardModifiers; },
          .isRenaming = [this] { return m_renamePath.has_value(); },
          .hasActiveDeviceOperations = [this] { return m_places.hasActiveDeviceOperations(); },
          .isSingleClickActivation =
              [this] { return m_settings.clickActivation() == filemanager::ClickActivation::Single; },
          .onManualSelection =
              [this] {
                if (activeTab().patternSelection.isOpen())
                  closePatternSelection();
              },
          .onUpdateSelectionSummary = [this] { updateSelectionSummary(); },
          .onAdminActivity = [this](filemanager::BrowserTab& tab) { recordAdminTabUserActivity(tab); },
          .onActivatePath = [this](const std::filesystem::path& path) { activatePath(path); },
          .onBeginFileDragPress = [this](
                                      std::size_t index, float x, float y, std::uint32_t serial
                                  ) { m_transfers.beginFileDragPress(index, x, y, serial); },
      },
  };
  std::vector<std::shared_ptr<const std::filesystem::path>> m_archiveTemporary;
  std::uint64_t m_archiveCopyGeneration = 0;
  filemanager::FileLaunchController m_launcher{
      m_wayland,
      m_renderContext,
      m_tabs,
      m_protectedFiles,
      m_settings,
      {
          .mainSurface = [this] { return m_surface.get(); },
          .selectedPaths = [this] -> const std::unordered_set<std::string>& { return activeTab().selectedPaths(); },
          .selectedPathsOrdered = [this] { return selectedPaths(); },
          .onStatus = [this](std::string text) { setStatus(std::move(text)); },
          .onFileOpened = [this](const auto& path) { recordFileOpen(path); },
      },
  };
  filemanager::FileClipboardController m_clipboard{
      m_wayland,
      m_transfer,
      m_operations,
      m_tabs,
      m_places,
      m_pathCache,
      {
          .mainSurface = [this] { return m_surface.get(); },
          .grid = [this] { return m_grid; },
          .isWindowOpen = [this] { return m_windowOpen; },
          .isQuitting = [this] { return m_quitting; },
          .selectedPathsOrdered = [this] { return selectedOperationPaths(); },
          .onApplyPasteSelection = [this](
                                       filemanager::TabId tabId, std::unordered_set<std::string> paths,
                                       const std::filesystem::path& primary
                                   ) { m_selection.applyPasteSelection(tabId, std::move(paths), primary); },
          .onUpdateSelectionSummary = [this] { updateSelectionSummary(); },
          .onCutStateChanged =
              [this] {
                bool anyNotified = false;
                for (const auto& slot : m_paneSlots) {
                  if (slot.paneId != filemanager::kInvalidTabId && slot.grid != nullptr) {
                    slot.grid->notifyDataChanged();
                    anyNotified = true;
                  }
                }
                if (!anyNotified && m_grid != nullptr)
                  m_grid->notifyDataChanged();
                if (m_surface)
                  m_surface->requestRedraw();
              },
          .onStatus = [this](std::string text) { setStatus(std::move(text)); },
          .onMaybeStopMainLoop =
              [this] {
                if ((!m_windowOpen || m_quitting) && !m_operations.active() && m_clipboard.pendingClipboardReads() == 0)
                  m_running = false;
              },
      },
  };
  filemanager::FileMenuController m_menus;
  filemanager::SearchBarController m_searchBarController{
      m_wayland,
      m_menuAnimations,
      m_dispatcher,
      m_settings,
      m_searchHistory,
      m_tabs,
      m_listHeader,
      m_menus,
      m_modalDialog,
      m_customSearches,
      {
          .mainSurface = [this] { return m_surface.get(); },
          .gridFocusArea = [this] -> InputArea* { return m_grid ? m_grid->focusArea() : nullptr; },
          .isWindowOpen = [this] { return m_windowOpen; },
          .applyActiveView = [this] { applyActiveView(); },
          .refreshSearchQuery = [this](std::string query) { refreshSearchQuery(std::move(query)); },
          .resetSearchSelection = [this] { resetSearchSelection(); },
          .closeSearch = [this] { closeSearch(); },
          .selectSearchScope =
              [this](filemanager::SearchSelection selection) { selectSearchScope(std::move(selection)); },
          .toggleSearchOption = [this](bool filemanager::SearchOptions::* option) { toggleSearchOption(option); },
          .formatCount = [](std::size_t count) { return formatCount(count); },
          .openOptionalDependencies = [this] { openOptionalDependencies(); },
          .activeListHeader = [this] -> filemanager::FileListHeaderController& { return activeListHeader(); },
      },
  };
  filemanager::TabBarController m_tabBar;
  filemanager::FileTransferController m_transfers;
  filemanager::TrashFallbackDialogController m_trashFallbackDialog{m_modalDialog};
  std::uint32_t m_keyboardModifiers = 0;
  std::uint32_t m_lastInputSerial = 0;
  std::optional<InlineRenameTarget> m_inlineRenameTarget;
  std::unordered_map<std::uint64_t, CreateRequest> m_createRequests;
  std::optional<std::filesystem::path> m_renamePath;
  std::optional<std::filesystem::path> m_pendingInlineRenamePath;
  InputArea* m_inlineEditArea = nullptr;
  std::string m_windowTitle = "Nythera Files";
  bool m_alwaysShowTabBar = false;
  bool m_openTabsInBackground = false;
  bool m_applyingTheme = false;
  bool m_deleteConfirmation = false;
  bool m_deletePermanentConfirmation = false;
  bool m_windowOpen = true;
  bool m_quitConfirmation = false;
  bool m_quitting = false;
  bool m_closeConfirmedBypass = false;
  std::unique_ptr<SelectDropdownPopup> m_locationAutocompletePopup;
  std::vector<std::string> m_locationAutocompleteItems;
  Label* m_appBrandNythera = nullptr;
  Label* m_appBrandFiles = nullptr;
  using ConflictDialogKind = filemanager::ConflictDialogKind;
  using ConflictItemInfo = filemanager::ConflictItemInfo;
  using ConflictDialogData = filemanager::ConflictDialogData;
  [[nodiscard]] static std::string sanitizeConflictDisplayText(std::string_view text) {
    return filemanager::ModalDialogHost::sanitizeConflictDisplayText(text);
  }
  bool m_editingLocation = false;
  std::uint64_t m_locationEditGeneration = 0;
  std::function<void(std::function<void(std::optional<std::string>)>)> m_readLocationClipboardForTesting;
  bool m_refreshAfterRename = false;
  std::optional<filemanager::ViewColumn> m_hoveredFileColumn;
  std::optional<float> m_filePointerX;
  bool m_running = true;
};

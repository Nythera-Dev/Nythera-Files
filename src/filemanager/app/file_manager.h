#pragma once
#include "app/main_loop.h"
#include "config/config_poll_source.h"
#include "core/files/directory_scanner.h"
#include "core/files/file_watcher.h"
#include "core/timer_manager.h"
#include "filemanager/admin/admin_mode_controller.h"
#include "filemanager/app/session_controller.h"
#include "filemanager/archive/archive_controller.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/config/inherited_preferences.h"
#include "filemanager/config/recent_activity_store.h"
#include "filemanager/dialogs/checksum_dialog.h"
#include "filemanager/dialogs/compression_dialog_controller.h"
#include "filemanager/dialogs/custom_search_dialog_controller.h"
#include "filemanager/dialogs/help_dialog.h"
#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/dialogs/trash_fallback_dialog.h"
#include "filemanager/directory/path_resolution_cache.h"
#include "filemanager/interaction/file_selection_controller.h"
#include "filemanager/interaction/inline_edit_controller.h"
#include "filemanager/interaction/input_router.h"
#include "filemanager/interaction/pattern_selection_bar.h"
#include "filemanager/menus/file_menu_controller.h"
#include "filemanager/navigation/navigation_controller.h"
#include "filemanager/network/network_browser_controller.h"
#include "filemanager/operations/file_operation_manager.h"
#include "filemanager/operations/transfer_report_controller.h"
#include "filemanager/places/places_sidebar.h"
#include "filemanager/preview/preview_controller.h"
#include "filemanager/search/search_bar_controller.h"
#include "filemanager/search/search_controller.h"
#include "filemanager/search/search_history_store.h"
#include "filemanager/transfer/file_clipboard_controller.h"
#include "filemanager/transfer/file_transfer_controller.h"
#include "filemanager/views/column_metadata_controller.h"
#include "filemanager/views/view_preferences_controller.h"
#include "filemanager/window/files_appearance_controller.h"
#include "filemanager/window/main_window_controller.h"
#include "filemanager/window/status_bar_controller.h"
#include "filemanager/workspace/tab_bar_controller.h"
#include "filemanager/workspace/tab_manager.h"
#include "filemanager/workspace/workspace_controller.h"
#include "net/http_client.h"
#include "net/http_client_poll_source.h"
#include "render/animation/animation_manager.h"
#include "render/core/thumbnail_service.h"
#include "render/gl_shared_context.h"
#include "render/render_context.h"
#include "render/scene/input_dispatcher.h"
#include "theme/application_theme.h"
#include "theme/theme_service.h"
#include "ui/controls/context_menu_popup.h"
#include "ui/controls/virtual_grid_view.h"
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

class FileDialogPopup;
class GioPollSource;
class PropertiesWindow;
class SelectDropdownPopup;
namespace filemanager {
  class ContextMenuDialogController;
  class CustomActionDialogController;
  class GvfsShareOpener;
  class IntegrationDialogController;
  class NetworkDiscoveryController;
  class ProgressWindow;
  class ProtectedFileManager;
  class SettingsWindow;
  class WastebinMaintenanceController;
} // namespace filemanager
namespace filemanager::network {
  class NetworkExplorerView;
} // namespace filemanager::network
namespace filemanager::folder_icons {
  class FolderIconService;
}
class FileManager {
public:
  struct StartupOptions {
    std::optional<std::filesystem::path> explicitPath;
    bool forceNewWindow = false;
    bool fileManagerActivation = false;
  };

  explicit FileManager(std::string initialPath);
  explicit FileManager(
      StartupOptions options,
      std::shared_ptr<filemanager::folder_icons::FolderIconService> folderIcons = {}
  );
  ~FileManager();
  int run();

private:
  friend class FileManagerTestAccess;
  class NativeTextClipboard;
  void installInputHooks();
  void uninstallInputHooks();
  void activateContextMenuEntry(const ContextMenuControlEntry& entry) {
    m_menus.activateEntry(entry);
  }
  [[nodiscard]] filemanager::BrowserTab& activeTab() noexcept { return m_tabs.activeTab(); }
  [[nodiscard]] const filemanager::BrowserTab& activeTab() const noexcept {
    return m_tabs.activeTab();
  }
  [[nodiscard]] filemanager::DirectorySession& activeSession() noexcept {
    return activeTab().session;
  }
  [[nodiscard]] const filemanager::DirectorySession& activeSession() const noexcept {
    return activeTab().session;
  }
  void enumerate(const std::filesystem::path& path) {
    auto& tab = activeTab();
    m_adminMode.recordUserActivity(tab);
    tab.session.enumerate(path);
  }
  void restoreWastebinSelection(bool chooseDestination);
  void confirmTrashSelection();
  void confirmEmptyWastebin();
  void emptyWastebinAfterConfirmation(filemanager::TabId originatingTab, int response);
  void pinPlace(const std::filesystem::path& path);
  [[nodiscard]] filemanager::TabManager::Callbacks makeTabManagerCallbacks();
  [[nodiscard]] static std::filesystem::path defaultTabPath() {
    return filemanager::SessionController::defaultTabPath();
  }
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
  [[nodiscard]] std::vector<ContextMenuControlEntry> fileMenuEntries() const {
    return m_menus.fileMenuEntries();
  }
  [[nodiscard]] std::vector<ContextMenuControlEntry> editMenuEntries() const {
    return m_menus.editMenuEntries();
  }
  [[nodiscard]] std::vector<ContextMenuControlEntry> viewMenuEntries() const {
    return m_menus.viewMenuEntries();
  }
  [[nodiscard]] std::vector<ContextMenuControlEntry> toolsMenuEntries() {
    return m_menus.toolsMenuEntries();
  }
  [[nodiscard]] std::vector<ContextMenuControlEntry> helpMenuEntries() const {
    return m_menus.helpMenuEntries();
  }
  void restoreSelection(bool chooseFirst = false) { m_selection.restoreSelection(chooseFirst); }
  using SelectionChange = filemanager::SelectionChange;
  [[nodiscard]] bool canChangeSelection() const;
  void changeSelection(SelectionChange change) { m_selection.changeSelection(change); }
  void activateSelected();
  void openProperties(const std::filesystem::path& path);
  PropertiesWindow& propertiesWindow();
  filemanager::SettingsWindow& settingsWindow();
  void openPreferences();
  void openOptionalDependencies();
  void goToLinkTarget(const std::filesystem::path& link);
  void activatePath(const std::filesystem::path& path);
  void activatePointerItem(std::size_t index) { m_selection.activatePointerItem(index); }
  void activatePointerMiddleItem(std::size_t index);
  void setStatus(std::string text) { m_status.setStatus(std::move(text)); }
  void updateNavigationControls();
  void updateSelectionSummary();
  void updateStatusBar() { m_status.updateStatusBar(); }
  void togglePatternSelection();
  void closePatternSelection();
  void editPatternSelection(filemanager::PatternSelection::Options options);
  void refreshPatternSelection();
  void updateSearchStatus() { m_searchBarController.updateStatus(); }
  void cancelFileGesture() {
    if (!m_transfers.switchingDragTab())
      m_transfers.cancelFileGesture();
  }
  std::optional<std::filesystem::path>
  dropDestination(float x, float y, bool incoming = false) const {
    return m_transfers.dropDestination(x, y, incoming);
  }
  using PlacePathResolution = filemanager::PlacePathResolution;
  using SelectionInfo = filemanager::SelectionInfo;
  using PasteRequest = filemanager::PasteRequest;
  using PasteSelection = filemanager::PasteSelection;
  using DropValidation = filemanager::FileTransferController::DropValidation;
  std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
  void confirmPermanentDelete();
  void syncSearchUi() { m_searchBarController.syncUi(); }
  [[nodiscard]] filemanager::ModalDialogHost& activeModalDialog() {
    return m_customSearches.isChildOpen() ? m_customSearches.childHost() : m_modalDialog;
  }
  filemanager::FileMenuController::Callbacks makeMenuCallbacks();
  void initializeHistory();
  void onOperationChanged(const FileOperationManager::Operation& operation);
  void stopBackgroundWork();
  void closeTransientUi();
  void releaseWindowResources();
  void prepareFrame(bool needsUpdate, bool needsLayout);

  void syncRelativeTimeRefreshTimer();
  void syncProgressWindow();
  void showDialog(
      std::string title,
      std::string message,
      std::vector<filemanager::DialogChoice> choices,
      std::function<void(int)> response,
      ToplevelSurface* parent = nullptr,
      filemanager::DialogStyle style = filemanager::DialogStyle::Standard
  );
  void closeDialog(int response);
  void cancelStatusFreeSpaceQuery() { activeTab().cancelStatusFreeSpaceQuery(); }
  [[nodiscard]] bool currentDirectoryWritable() const {
    return activeSession().currentDirectoryWritable();
  }
  [[nodiscard]] std::vector<std::string> selectedPaths() const {
    return activeTab().selectedPathsOrdered();
  }
  [[nodiscard]] std::optional<std::pair<std::filesystem::path, bool>> symlinkSelection() const {
    return activeTab().symlinkSelection();
  }
  void duplicateSelection();
  void createSelectionSymlink();
  void pasteClipboard() { m_clipboard.pasteClipboard(); }
  bool recordPasteCompletion(const FileOperationManager::Operation& operation) {
    return m_clipboard.recordPasteCompletion(operation);
  }
  void applyPendingPasteSelection() { m_clipboard.applyPendingPasteSelection(); }
  void finishPendingTransferReveal(Renderer& renderer) {
    m_clipboard.finishPendingTransferReveal(renderer);
  }
  void copyToDesktopClipboard(bool cut) {
    if (activeSession().browsingArchive()) {
      if (!cut)
        m_archive.copyArchiveMembers();
      return;
    }
    m_clipboard.copyToDesktopClipboard(cut);
  }
  void writeDesktopClipboard(std::string payload, const char* mime) {
    m_clipboard.writeDesktopClipboard(std::move(payload), mime);
  }
  void applyFilesPreferences(const toml::table& previous);

  HttpClient m_httpClient;
  HttpClientPollSource m_httpPollSource{m_httpClient};
  nythera::theme::ApplicationTheme m_applicationTheme;
  filemanager::InheritedPreferences m_inheritedPreferences{m_applicationTheme.appearance()};
  filemanager::FileManagerSettings m_settings{m_inheritedPreferences};
  filemanager::FilesRuntimeState m_runtimeState;
  std::shared_ptr<filemanager::folder_icons::FolderIconService> m_folderIcons;
  filemanager::RecentActivityStore m_recentActivity;
  filemanager::SearchHistoryStore m_searchHistory;
  FileWatcher m_settingsFileWatcher;
  FileWatchPollSource m_settingsFileWatchSource{m_settingsFileWatcher};
  filemanager::FilesAppearanceController m_appearance;
  NativeDataTransfer m_transfer;
  std::unique_ptr<NativeTextClipboard> m_textClipboard;
  TextInputService m_textInputService;
  WaylandConnection m_wayland;
  GlSharedContext m_sharedContext;
  RenderContext m_renderContext;
  AnimationManager m_menuAnimations;
  filemanager::PatternSelectionBar m_patternBar;
  std::unique_ptr<SelectDropdownPopup> m_patternDropdown;
  std::unique_ptr<GioPollSource> m_gioPollSource;
  FileOperationManager m_operations;
  ThumbnailService m_pickerThumbnails;
  LayerPopupHostRegistry m_pickerHosts;
  std::unique_ptr<FileDialogPopup> m_destinationPicker;
  InputDispatcher m_dispatcher;
  filemanager::MainWindowController m_window;
  std::unique_ptr<PropertiesWindow> m_propertiesWindow;
  std::unique_ptr<filemanager::SettingsWindow> m_settingsWindow;
  std::unique_ptr<filemanager::ProgressWindow> m_progressWindow;
  filemanager::ModalDialogHost m_modalDialog;
  std::unique_ptr<filemanager::IntegrationDialogController> m_integrationDialogs;
  std::unique_ptr<filemanager::CustomActionDialogController> m_customActionDialog;
  std::unique_ptr<filemanager::ContextMenuDialogController> m_contextMenuDialog;
  filemanager::CustomSearchDialogController m_customSearches;
  filemanager::ChecksumDialogController m_checksumDialog;
  filemanager::HelpDialogController m_helpDialog;
  filemanager::PathResolutionCache m_pathCache;
  filemanager::PlacesSidebarController m_places;
  Timer m_relativeTimeRefreshTimer;

  filemanager::ColumnMetadataController m_columnMetadata;
  std::unique_ptr<filemanager::NetworkDiscoveryController> m_networkDiscovery;
  std::unique_ptr<filemanager::GvfsShareOpener> m_shareOpener;
  std::unique_ptr<filemanager::WastebinMaintenanceController> m_wastebinMaintenance;
  [[nodiscard]] filemanager::WorkspaceController::Callbacks makeWorkspaceCallbacks();

  std::unique_ptr<Flex> m_root;

  filemanager::TabManager m_tabs;
  filemanager::WorkspaceController m_workspace;
  std::unique_ptr<filemanager::ProtectedFileManager> m_protectedFiles;
  filemanager::FileSelectionController m_selection;
  filemanager::FileLaunchController m_launcher;
  filemanager::FileClipboardController m_clipboard;
  std::uint32_t m_lastInputSerial = 0;
  filemanager::FileMenuController m_menus;
  filemanager::NavigationController m_navigation;
  filemanager::ViewPreferencesController m_viewPreferences;
  filemanager::SearchBarController m_searchBarController;
  filemanager::TabBarController m_tabBar;
  filemanager::FileTransferController m_transfers;
  filemanager::TrashFallbackDialogController m_trashFallbackDialog;
  bool m_alwaysShowTabBar = false;
  bool m_openTabsInBackground = false;
  bool m_windowOpen = true;
  bool m_quitting = false;
  using ConflictDialogKind = filemanager::ConflictDialogKind;
  using ConflictDialogData = filemanager::ConflictDialogData;
  [[nodiscard]] static std::string sanitizeConflictDisplayText(std::string_view text) {
    return filemanager::ModalDialogHost::sanitizeConflictDisplayText(text);
  }
  bool m_running = true;
  filemanager::StatusBarController::Callbacks makeStatusCallbacks();
  filemanager::PreviewController::Callbacks makePreviewCallbacks();
  filemanager::StatusBarController m_status;
  filemanager::PreviewController m_preview;
  filemanager::InlineEditController m_inlineEdit;
  filemanager::NetworkBrowserController m_network;
  filemanager::TransferReportController m_reports;
  filemanager::CompressionDialogController m_compression;
  filemanager::ArchiveController m_archive;
  filemanager::SearchController m_search;
  filemanager::AdminModeController::Callbacks makeAdminModeCallbacks();
  filemanager::AdminModeController m_adminMode;

  filemanager::SessionController m_session;
  filemanager::InputRouter m_input;
};

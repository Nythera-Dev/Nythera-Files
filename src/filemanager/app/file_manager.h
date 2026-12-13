#pragma once
#include "app/main_loop.h"
#include "config/config_poll_source.h"
#include "config/config_service.h"
#include "core/files/directory_scanner.h"
#include "core/files/file_watcher.h"
#include "core/timer_manager.h"
#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/admin/admin_mode_controller.h"
#include "filemanager/admin/protected_file_manager.h"
#include "filemanager/app/file_manager_bus.h"
#include "filemanager/app/gio_poll_source.h"
#include "filemanager/app/instance_coordinator.h"
#include "filemanager/archive/archive_controller.h"
#include "filemanager/checksum/checksum.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/config/recent_activity_store.h"
#include "filemanager/dialogs/checksum_dialog.h"
#include "filemanager/dialogs/compression_dialog_controller.h"
#include "filemanager/dialogs/context_menu_dialog_controller.h"
#include "filemanager/dialogs/custom_action_dialog_controller.h"
#include "filemanager/dialogs/custom_search_dialog_controller.h"
#include "filemanager/dialogs/help_dialog.h"
#include "filemanager/dialogs/integration_dialog_controller.h"
#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/dialogs/mount_prompt_dialog.h"
#include "filemanager/dialogs/progress_window.h"
#include "filemanager/dialogs/trash_fallback_dialog.h"
#include "filemanager/directory/path_resolution_cache.h"
#include "filemanager/integrations/external_tools.h"
#include "filemanager/interaction/file_selection_controller.h"
#include "filemanager/interaction/inline_edit_controller.h"
#include "filemanager/interaction/input_router.h"
#include "filemanager/interaction/pattern_selection_bar.h"
#include "filemanager/interaction/status_selection_size.h"
#include "filemanager/menus/file_menu_controller.h"
#include "filemanager/navigation/file_breadcrumbs.h"
#include "filemanager/navigation/navigation_controller.h"
#include "filemanager/network/gvfs_share_opener.h"
#include "filemanager/network/network_browser_controller.h"
#include "filemanager/network/network_device_preview.h"
#include "filemanager/network/network_discovery_controller.h"
#include "filemanager/operations/file_operation_manager.h"
#include "filemanager/operations/transfer_report_controller.h"
#include "filemanager/places/places_model.h"
#include "filemanager/places/places_sidebar.h"
#include "filemanager/preview/file_preview.h"
#include "filemanager/preview/preview_controller.h"
#include "filemanager/preview/thumbnail_provider.h"
#include "filemanager/properties/properties_window.h"
#include "filemanager/search/search_bar_controller.h"
#include "filemanager/search/search_controller.h"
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
#include "filemanager/views/view_preferences_controller.h"
#include "filemanager/wastebin/wastebin_maintenance_controller.h"
#include "filemanager/window/files_appearance_controller.h"
#include "filemanager/window/main_window_controller.h"
#include "filemanager/window/status_bar_controller.h"
#include "filemanager/window/window_decorations.h"
#include "filemanager/workspace/split_layout.h"
#include "filemanager/workspace/tab_bar_controller.h"
#include "filemanager/workspace/tab_manager.h"
#include "filemanager/workspace/workspace_controller.h"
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
  [[nodiscard]] filemanager::BrowserTab& activeTab() noexcept { return m_tabs.activeTab(); }
  [[nodiscard]] const filemanager::BrowserTab& activeTab() const noexcept { return m_tabs.activeTab(); }
  [[nodiscard]] filemanager::DirectorySession& activeSession() noexcept { return activeTab().session; }
  [[nodiscard]] const filemanager::DirectorySession& activeSession() const noexcept { return activeTab().session; }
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
  [[nodiscard]] bool canChangeSelection() const;
  void changeSelection(SelectionChange change) { m_selection.changeSelection(change); }
  void activateSelected();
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
  std::optional<std::filesystem::path> dropDestination(float x, float y, bool incoming = false) const {
    return m_transfers.dropDestination(x, y, incoming);
  }
  using SavedPlace = filemanager::SavedPlace;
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
  void prepareFrame(bool needsUpdate, bool needsLayout);
  bool dispatchApplicationShortcut(
      const filemanager::shortcuts::Definition& shortcut, const KeyboardEvent& event, bool gridFocused
  );
  void applyThumbnailLimits();
  void syncRelativeTimeRefreshTimer();
  void inspectThumbnailCache(bool clear);
  void manageCache(filemanager::FilesCache cache, bool clear, std::function<void(std::string)> onResult);
  void setThumbnailPolicy(filemanager::ThumbnailPolicy policy);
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
        m_archive.copyArchiveMembers();
      return;
    }
    m_clipboard.copyToDesktopClipboard(cut);
  }
  void writeDesktopClipboard(std::string payload, const char* mime) {
    m_clipboard.writeDesktopClipboard(std::move(payload), mime);
  }
  void applyFilesPreferences(const toml::table& previous);

  ConfigService m_configService{ConfigService::SettingsAccess::InheritanceOnly};
  filemanager::FileManagerSettings m_settings{m_configService};
  filemanager::FilesRuntimeState m_runtimeState;
  filemanager::RecentActivityStore m_recentActivity;
  filemanager::SearchHistoryStore m_searchHistory;
  filemanager::InstanceCoordinator m_instanceCoordinator;
  filemanager::FileManagerBus m_fileManagerBus;
  Timer m_instanceRetryTimer;
  std::optional<std::pair<filemanager::TabId, std::filesystem::path>> m_lastRecordedLocation;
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
        if (m_window.surface())
          m_window.surface()->requestLayout();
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
                if (m_window.surface())
                  m_window.surface()->requestLayout();
              },
      },
  };
  std::unique_ptr<SelectDropdownPopup> m_patternDropdown;
  GioPollSource m_gioPollSource;
  FileOperationManager m_operations;
  ThumbnailService m_pickerThumbnails{
      ThumbnailService::CacheBackend::FreedesktopPng, filemanager::preview::provideThumbnail, "Nythera Files"
  };
  LayerPopupHostRegistry m_pickerHosts;
  std::unique_ptr<FileDialogPopup> m_destinationPicker;
  InputDispatcher m_dispatcher;
  filemanager::MainWindowController m_window{
      m_wayland,
      m_renderContext,
      m_menuAnimations,
      m_dispatcher,
      m_settings,
      m_runtimeState,
      {
          .activeTab = [this] -> filemanager::BrowserTab& { return activeTab(); },
          .windowOpen = [this] { return m_windowOpen; },
          .finishAdministrator =
              [this] { m_adminMode.finishAdministratorMode(activeTab().id, "Exited Administrator Mode."); },
          .attachMenuBar = [this](Flex& bar, float height) { m_menus.attachMenuBarUi(bar, height); },
      }
  };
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
          .defaultParent = [this] { return m_window.surface() ? m_window.surface() : m_progressWindow.surface(); },
          .isMainWindowOpen = [this] { return m_windowOpen; },
          .mainSurface = [this] { return m_window.surface(); },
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
                m_search.selectSearchScope({.scope = filemanager::SearchScope::Custom, .profile = std::move(name)});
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
          .mainSurface = [this] { return m_window.surface(); },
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
          .sidebarWidth = [this] { return m_window.sidebarWidth(); },
          .hasPendingClipboardOrRename =
              [this] {
                return m_clipboard.pendingClipboardReads() > 0
                    || m_inlineEdit.renaming()
                    || m_inlineEdit.hasPendingRename();
              },
          .onNavigate = [this](
                            const std::filesystem::path& path, bool recordHistory
                        ) { m_navigation.navigate(path, recordHistory); },
          .onShowMenu = [this](
                            std::vector<ContextMenuControlEntry> entries, float x, float y
                        ) { m_menus.showPlacesMenu(std::move(entries), x, y); },
          .onInputSerial = [this](std::uint32_t serial) { m_lastInputSerial = serial; },
          .mountPrompts = filemanager::makeMountPrompts(m_modalDialog, filemanager::MountPromptSource::Places),
          .onStatus = [this](std::string text) { setStatus(std::move(text)); },
          .onUpdateNavigationControls = [this] { updateNavigationControls(); },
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
  Timer m_relativeTimeRefreshTimer;

  filemanager::ColumnMetadataController m_columnMetadata{
      m_settings,
      {
          .activeTab = [this] -> filemanager::BrowserTab& { return activeTab(); },
          .sortField = [this] { return m_workspace.activeListHeader().sortField(); },
          .canReorder = [this] { return !m_input.hasActiveGesture() && !m_inlineEdit.renaming(); },
          .rowsChanged =
              [this](bool reordered) {
                if (auto* grid = m_workspace.activeGrid()) {
                  grid->notifyDataChanged();
                  if (reordered)
                    restoreSelection(false);
                }
                if (m_window.surface())
                  m_window.surface()->requestLayout();
              },
      },
  };
  filemanager::NetworkDiscoveryController m_networkDiscovery;
  filemanager::GvfsShareOpener m_shareOpener{
      filemanager::makeMountPrompts(m_modalDialog, filemanager::MountPromptSource::Network)
  };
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
  [[nodiscard]] filemanager::WorkspaceController::Callbacks makeWorkspaceCallbacks();

  std::unique_ptr<Flex> m_root;

  filemanager::TabManager m_tabs;
  filemanager::WorkspaceController m_workspace;
  filemanager::ProtectedFileManager m_protectedFiles{
      m_tabs,
      {
          .grid = [this] { return m_workspace.activeGrid(); },
          .onStatus = [this](std::string text) { setStatus(std::move(text)); },
          .onThumbnailReady =
              [this] {
                m_workspace.notifyPaneGrids(filemanager::WorkspaceController::PaneGridScope::Bound);
                if (m_workspace.activeGrid() != nullptr)
                  restoreSelection();
              },
      },
  };
  filemanager::FileSelectionController m_selection{
      m_tabs,
      m_dispatcher,
      {
          .grid = [this] { return m_workspace.activeGrid(); },
          .mainSurface = [this] { return m_window.surface(); },
          .canChangeSelection = [this] { return canChangeSelection(); },
          .keyboardModifiers = [this] { return m_input.keyboardModifiers(); },
          .isRenaming = [this] { return m_inlineEdit.renaming(); },
          .hasActiveDeviceOperations = [this] { return m_places.hasActiveDeviceOperations(); },
          .isSingleClickActivation =
              [this] { return m_settings.clickActivation() == filemanager::ClickActivation::Single; },
          .onManualSelection =
              [this] {
                if (activeTab().patternSelection.isOpen())
                  closePatternSelection();
              },
          .onUpdateSelectionSummary = [this] { updateSelectionSummary(); },
          .onAdminActivity = [this](filemanager::BrowserTab& tab) { m_adminMode.recordUserActivity(tab); },
          .onActivatePath = [this](const std::filesystem::path& path) { activatePath(path); },
          .onBeginFileDragPress = [this](
                                      std::size_t index, float x, float y, std::uint32_t serial
                                  ) { m_transfers.beginFileDragPress(index, x, y, serial); },
      },
  };
  filemanager::FileLaunchController m_launcher{
      m_wayland,
      m_renderContext,
      m_tabs,
      m_protectedFiles,
      m_settings,
      {
          .mainSurface = [this] { return m_window.surface(); },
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
          .mainSurface = [this] { return m_window.surface(); },
          .grid = [this] { return m_workspace.activeGrid(); },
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
                m_workspace.notifyPaneGrids(filemanager::WorkspaceController::PaneGridScope::Bound);
                if (m_window.surface())
                  m_window.surface()->requestRedraw();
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
  filemanager::NavigationController m_navigation;
  filemanager::ViewPreferencesController m_viewPreferences;
  filemanager::SearchBarController m_searchBarController{
      m_wayland,
      m_menuAnimations,
      m_dispatcher,
      m_settings,
      m_searchHistory,
      m_tabs,
      m_menus,
      m_modalDialog,
      m_customSearches,
      {
          .mainSurface = [this] { return m_window.surface(); },
          .gridFocusArea = [this] -> InputArea* {
            return m_workspace.activeGrid() ? m_workspace.activeGrid()->focusArea() : nullptr;
          },
          .isWindowOpen = [this] { return m_windowOpen; },
          .applyActiveView = [this] { m_viewPreferences.applyActiveView(); },
          .refreshSearchQuery = [this](std::string query) { m_search.refreshSearchQuery(std::move(query)); },
          .resetSearchSelection = [this] { m_search.resetSearchSelection(); },
          .closeSearch = [this] { m_search.closeSearch(); },
          .selectSearchScope =
              [this](filemanager::SearchSelection selection) { m_search.selectSearchScope(std::move(selection)); },
          .toggleSearchOption =
              [this](bool filemanager::SearchOptions::* option) { m_search.toggleSearchOption(option); },
          .formatCount = [](std::size_t count) { return filemanager::StatusBarController::formatCount(count); },
          .openOptionalDependencies = [this] { openOptionalDependencies(); },
          .activeListHeader = [this] -> filemanager::FileListHeaderController& {
            return m_workspace.activeListHeader();
          },
      },
  };
  filemanager::TabBarController m_tabBar;
  filemanager::FileTransferController m_transfers;
  filemanager::TrashFallbackDialogController m_trashFallbackDialog{m_modalDialog};
  std::uint32_t m_lastInputSerial = 0;
  bool m_alwaysShowTabBar = false;
  bool m_openTabsInBackground = false;
  bool m_applyingTheme = false;
  bool m_deleteConfirmation = false;
  bool m_deletePermanentConfirmation = false;
  bool m_windowOpen = true;
  bool m_quitConfirmation = false;
  bool m_quitting = false;
  bool m_closeConfirmedBypass = false;
  using ConflictDialogKind = filemanager::ConflictDialogKind;
  using ConflictItemInfo = filemanager::ConflictItemInfo;
  using ConflictDialogData = filemanager::ConflictDialogData;
  [[nodiscard]] static std::string sanitizeConflictDisplayText(std::string_view text) {
    return filemanager::ModalDialogHost::sanitizeConflictDisplayText(text);
  }
  bool m_running = true;
  filemanager::StatusBarController::Callbacks makeStatusCallbacks();
  filemanager::PreviewController::Callbacks makePreviewCallbacks();
  filemanager::StatusBarController m_status{m_settings,         m_runtimeState,        m_operations,
                                            m_networkDiscovery, m_searchBarController, makeStatusCallbacks()};
  filemanager::PreviewController m_preview{m_settings,    m_runtimeState,   m_tabs,
                                           m_workspace,   m_protectedFiles, m_pickerThumbnails,
                                           m_modalDialog, m_renderContext,  makePreviewCallbacks()};
  filemanager::InlineEditController m_inlineEdit{
      m_tabs,
      m_workspace,
      m_operations,
      m_dispatcher,
      m_wayland,
      {
          .surface = [this] { return m_window.surface(); },
          .currentDirectoryWritable = [this] { return currentDirectoryWritable(); },
          .selectedPaths = [this] { return selectedPaths(); },
          .status = [this](std::string message) { setStatus(std::move(message)); },
          .clearTypeahead = [this] { m_selection.clearTypeahead(); },
          .documentTemplate = [this](int id) { return m_menus.documentTemplate(id); },
          .enumerate = [this](const auto& path) { enumerate(path); },
      }
  };
  filemanager::NetworkBrowserController m_network{
      m_tabs,
      m_workspace,
      m_settings,
      m_runtimeState,
      m_menus,
      m_modalDialog,
      m_navigation,
      m_preview,
      m_networkDiscovery,
      {
          .windowOpen = [this] { return m_windowOpen; },
          .updateStatus = [this] { updateStatusBar(); },
          .status = [this](std::string message) { setStatus(std::move(message)); },
          .refreshWindow =
              [this] {
                if (auto* surface = m_window.surface()) {
                  surface->requestLayout();
                  surface->requestRedraw();
                }
              },
          .enumerateShares = [this](
                                 std::string uri, auto reply
                             ) { m_shareOpener.enumerateSmbShares(std::move(uri), std::move(reply)); },
      }
  };
  filemanager::TransferReportController m_reports{
      m_operations,
      m_tabs,
      m_navigation,
      m_modalDialog,
      {
          .openNewTab = [this](const auto& path) { openFolderInNewTab(path, true); },
          .status = [this](std::string message) { setStatus(std::move(message)); },
      }
  };
  filemanager::CompressionDialogController m_compression{
      m_modalDialog,
      m_tabs,
      m_operations,
      {
          .isWindowOpen = [this] { return m_windowOpen; },
          .mainSurface = [this] { return m_window.surface(); },
          .openOptionalDependencies = [this] { openOptionalDependencies(); },
          .isDestinationPickerOpen = [this] { return m_destinationPicker && m_destinationPicker->isOpen(); },
          .closeDestinationPicker =
              [this] {
                if (m_destinationPicker)
                  m_destinationPicker->closeFileDialogWithoutResult();
              },
          .onStatus = [this](std::string message) { setStatus(std::move(message)); },
      }
  };
  filemanager::ArchiveController m_archive{
      m_operations,
      m_tabs,
      m_transfer,
      m_wayland,
      m_settings,
      m_places,
      m_menus,
      m_launcher,
      m_modalDialog,
      m_compression,
      {
          .alive = m_alive,
          .isWindowOpen = [this] { return m_windowOpen; },
          .selectedPaths = [this] { return selectedPaths(); },
          .onStatus = [this](std::string message) { setStatus(std::move(message)); },
      }
  };
  filemanager::SearchController m_search{
      m_settings,
      m_searchHistory,
      m_tabs,
      m_workspace,
      m_searchBarController,
      m_pickerThumbnails,
      [this] {
        if (auto* surface = m_window.surface())
          surface->requestUpdate();
      },
      {
          .onStatus = [this](std::string message) { setStatus(std::move(message)); },
          .onUpdateStatusBar = [this] { updateStatusBar(); },
          .onPreferencesReloaded =
              [this] {
                if (m_settingsWindow)
                  m_settingsWindow->onPreferencesReloaded();
              },
          .mainSurface = [this] { return m_window.surface(); },
          .onCancelEditModes =
              [this] {
                if (m_inlineEdit.renaming())
                  m_inlineEdit.cancelRename();
                if (m_navigation.editingLocation())
                  m_navigation.setLocationEditMode(false);
              },
          .onLoadSearchView = [this] { m_viewPreferences.loadSearchView(); },
          .onResetApplicationSelection =
              [this] {
                cancelFileGesture();
                m_launcher.closeApplicationPicker();
                m_selection.clearLastPointerIndex();
                m_selection.clearTypeahead();
              },
          .onMakeRenderContextCurrent =
              [this] {
                if (auto* surface = m_window.surface())
                  m_renderContext.makeCurrent(surface->renderTarget());
              },
      }
  };
  filemanager::AdminModeController::Callbacks makeAdminModeCallbacks();
  filemanager::AdminModeController m_adminMode{m_tabs, makeAdminModeCallbacks()};

  filemanager::InputRouter m_input{
      {
          .wayland = m_wayland,
          .dispatcher = m_dispatcher,
          .transfer = m_transfer,
          .window = m_window,
          .tabs = m_tabs,
          .workspace = m_workspace,
          .tabBar = m_tabBar,
          .places = m_places,
          .selection = m_selection,
          .transfers = m_transfers,
          .clipboard = m_clipboard,
          .menus = m_menus,
          .modalDialog = m_modalDialog,
          .progressWindow = m_progressWindow,
          .settings = m_settings,
          .navigation = m_navigation,
          .viewPreferences = m_viewPreferences,
          .searchBarController = m_searchBarController,
          .status = m_status,
          .preview = m_preview,
          .inlineEdit = m_inlineEdit,
          .patternDropdown = m_patternDropdown,
          .launcher = m_launcher,
          .destinationPicker = m_destinationPicker,
          .propertiesWindow = m_propertiesWindow,
          .settingsWindow = m_settingsWindow,
          .lastInputSerial = m_lastInputSerial,
      },
      {
          .activeModalDialog = [this] -> filemanager::ModalDialogHost& { return activeModalDialog(); },
          .recordActivity = [this] { m_adminMode.recordUserActivity(activeTab()); },
          .cancelQuitConfirmation = [this] { m_quitConfirmation = false; },
          .closePatternSelection = [this] { closePatternSelection(); },
          .togglePatternSelection = [this] { togglePatternSelection(); },
          .focusSearch = [this] { m_search.focusSearch(); },
          .closeSearch = [this] { m_search.closeSearch(); },
          .dispatchApplicationShortcut = [this](
                                             const auto& shortcut, const auto& event, bool gridFocused
                                         ) { return dispatchApplicationShortcut(shortcut, event, gridFocused); },
      }
  };
};

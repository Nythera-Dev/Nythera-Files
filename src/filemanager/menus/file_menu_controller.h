#pragma once

#include "filemanager/admin/protected_file_manager.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/dialogs/checksum_dialog.h"
#include "filemanager/dialogs/help_dialog.h"
#include "filemanager/integrations/document_templates.h"
#include "filemanager/integrations/file_launch_controller.h"
#include "filemanager/interaction/file_selection_controller.h"
#include "filemanager/menus/menu_ids.h"
#include "filemanager/operations/file_operation_manager.h"
#include "filemanager/places/places_sidebar.h"
#include "filemanager/transfer/file_clipboard_controller.h"
#include "filemanager/views/file_list_header.h"
#include "filemanager/workspace/tab_manager.h"
#include "render/animation/animation_manager.h"
#include "render/scene/input_dispatcher.h"
#include "ui/controls/context_menu_popup.h"
#include "wayland/native_data_transfer.h"
#include "wayland/toplevel_surface.h"
#include "wayland/wayland_connection.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

class Box;
class Button;
class ConfigService;
class FileManagerTestAccess;
class Flex;
class LayerPopupHostRegistry;
class RenderContext;

namespace filemanager {

  class FileMenuController {
  public:
    struct Callbacks {
      std::function<ToplevelSurface*()> mainSurface;
      std::function<std::uint32_t()> lastInputSerial;
      std::function<void(std::uint32_t)> setLastInputSerial;
      std::function<bool()> isModalOpen;
      std::function<bool()> isRenaming;
      std::function<bool()> alwaysShowTabBar;
      std::function<bool()> openTabsInBackground;
      std::function<bool()> canChangeSelection;
      std::function<std::optional<std::filesystem::path>()> selectedPath;
      std::function<const std::unordered_set<std::string>&()> selectedPaths;
      std::function<std::vector<std::string>()> selectedPathsOrdered;
      std::function<std::optional<std::pair<std::filesystem::path, bool>>()> symlinkSelection;
      std::function<ContextMenuControlEntry()> checksumMenuEntry;
      std::function<void(std::size_t index)> onSelectSingleForContextMenu;
      std::function<void()> onClearSelectionForEmptyMenu;
      std::function<void(std::string)> onStatus;
      std::function<void()> onRequestLayout;

      std::function<bool(int)> activateArchiveAction;
      std::function<bool(const ContextMenuControlEntry&)> activateSearchScopeEntry;
      std::function<bool(const ContextMenuControlEntry&)> activateSearchFilterEntry;
      std::function<bool(const ContextMenuControlEntry&)> activateSearchHistoryEntry;
      std::function<void(SearchMode)> selectSearchMode;
      std::function<void(TabId, std::optional<std::filesystem::path>)> enterAdministratorMode;
      std::function<void()> showChecksumDialog;
      std::function<void(const std::filesystem::path&)> launchNewWindow;
      std::function<void()> activateSelected;
      std::function<void(const std::filesystem::path&)> activatePath;
      std::function<void(const std::filesystem::path&)> browseArchive;
      std::function<void(const std::filesystem::path&, bool withApp)> openArchiveMember;
      std::function<void(const std::filesystem::path&)> pinPlace;
      std::function<void(const std::filesystem::path&)> openProperties;
      std::function<void(const Place&)> openVolumeProperties;
      std::function<void()> requestQuit;
      std::function<void()> openNewTab;
      std::function<void()> reopenClosedTab;
      std::function<void(TabId)> closeTab;
      std::function<void(TabId)> duplicateTab;
      std::function<void(TabId)> closeOtherTabs;
      std::function<void(TabId)> closeTabsToRight;
      std::function<TabId()> contextMenuTabId;
      std::function<void(const std::filesystem::path&, bool activate)> openFolderInNewTab;
      std::function<void()> openQuickLook;
      std::function<void()> openPreferences;
      std::function<void(PreviewMode)> setPreviewMode;
      std::function<void(ThumbnailPolicy)> setThumbnailPolicy;
      std::function<void(bool clear)> inspectThumbnailCache;
      std::function<void(const std::filesystem::path&)> goToLinkTarget;
      std::function<void(const std::filesystem::path&)> navigate;
      std::function<void()> navigateTrash;
      std::function<void(const std::filesystem::path&)> enumerate;
      std::function<void(bool)> setAlwaysShowTabBar;
      std::function<void(bool)> setOpenTabsInBackground;
      std::function<void(int)> handleLocationInputAction;
      std::function<void(BrowserTab&)> recordAdminTabUserActivity;
      std::function<void(SelectionChange)> changeSelection;
      std::function<void()> togglePatternSelection;
      std::function<void()> duplicateSelection;
      std::function<void()> createSelectionSymlink;
      std::function<void()> showSymlinkDialog;
      std::function<void(bool chooseDestination)> restoreWastebinSelection;
      std::function<void()> confirmEmptyWastebin;
      std::function<void(bool cut)> copyToDesktopClipboard;
      std::function<void()> beginRename;
      std::function<void()> trashSelection;
      std::function<void()> confirmPermanentDelete;
      std::function<void(int id)> createNewItem;
      std::function<void(BrowseViewMode)> setViewMode;
      std::function<void(float scale)> adjustViewScale;
      std::function<void(FileDialogSortField)> setSortField;
      std::function<void()> toggleSortOrder;
      std::function<void()> toggleSearchHidden;
      std::function<void()> persistFileViewState;
      std::function<void(bool reset)> saveFolderView;
      std::function<void()> syncSortOrHiddenEntries;
      std::function<FileListHeaderController&()> activeListHeader;
      std::function<void(SplitDirection direction)> splitPane;
      std::function<void(const BrowserLocation& location, SplitDirection direction)> openLocationInSplit;
      std::function<void(TabId sourceTabId, SplitDirection direction)> moveTabToSplit;
      std::function<void()> closeSplitPane;
      std::function<void()> focusNextPane;
      std::function<void()> refreshNetwork;
    };

    FileMenuController(
        WaylandConnection& wayland, RenderContext& renderContext, AnimationManager& menuAnimations,
        InputDispatcher& dispatcher, FileManagerSettings& settings, FileOperationManager& operations, TabManager& tabs,
        FileListHeaderController& listHeader, PlacesSidebarController& places, ChecksumDialogController& checksumDialog,
        HelpDialogController& helpDialog, ProtectedFileManager& protectedFiles, FileLaunchController& launcher,
        FileClipboardController& clipboard, NativeDataTransfer& transfer, Callbacks callbacks
    );
    ~FileMenuController();

    void loadInitialPreference();
    void initializePopups(ConfigService& configService, LayerPopupHostRegistry& pickerHosts);
    void attachMenuBarUi(Flex& appBar, float toolbarHeight);
    void detachUi();
    void closeAll();
    void closeContextMenu();

    [[nodiscard]] bool isContextMenuOpen() const;
    [[nodiscard]] bool hasOpenPopup() const;

    bool handlePointer(const PointerEvent& event);
    bool handleKeyboard(const KeyboardEvent& event);

    void activateEntry(const ContextMenuControlEntry& entry);
    void activateShortcut(const shortcuts::Definition& shortcut);
    void activatePlaceShortcut(int id, const Place* target);
    void applyShortcutLabels(std::vector<ContextMenuControlEntry>& entries) const;

    void syncResponsiveMenuBar(int surfaceWidth);
    void toggleMenuBarVisibility();
    void updateApplicationMenuUnderline();

    bool openApplicationMenu(float x, float y, std::size_t menuIndex = 0, bool highlightOnOpen = false);
    bool openApplicationMenuFromKeyboard(std::size_t menuIndex = 0);
    void openContextMenu(std::size_t index, float x, float y, bool highlightOnOpen = false);
    void openEmptyContextMenu(float x, float y, bool highlightOnOpen = false);
    void showPlacesMenu(
        std::vector<ContextMenuControlEntry> entries, float x, float y, bool highlightOnOpen = false,
        std::function<void(int)> activate = {}
    );
    void openAddressBarMenu(
        std::vector<ContextMenuControlEntry> entries, const Node& trigger, std::uint32_t serial, bool keyboard,
        std::function<void(int)> activate
    );
    void closeAddressBarMenu();
    void openFrequentMenu(
        std::vector<ContextMenuControlEntry> entries, const Node& trigger, std::function<void(int)> activate
    );
    [[nodiscard]] std::vector<ContextMenuControlEntry> columnVisibilityEntries(bool keepOpen = false) const;
    void
    openColumnHeaderMenu(std::vector<ContextMenuControlEntry> entries, float x, float y, bool highlightOnOpen = false);
    void
    openTabContextMenu(std::vector<ContextMenuControlEntry> entries, float x, float y, bool highlightOnOpen = false);
    void openNetworkDeviceMenu(
        std::vector<ContextMenuControlEntry> entries, float x, float y, std::function<void(int)> activate
    );
    void openSearchDropdown(std::vector<ContextMenuControlEntry> entries, const Node& trigger, bool highlightOnOpen);
    void setNextPlacesHighlightOnOpen(bool highlight) noexcept { m_nextPlacesHighlightOnOpen = highlight; }
    [[nodiscard]] bool applicationMenuCollapsed() const noexcept { return m_applicationMenuCollapsed; }

    [[nodiscard]] ContextMenuControlEntry newItemMenu() const;
    [[nodiscard]] std::optional<document_templates::Entry> documentTemplate(int id) const;
    [[nodiscard]] std::vector<ContextMenuControlEntry> fileMenuEntries() const;
    [[nodiscard]] std::vector<ContextMenuControlEntry> editMenuEntries() const;
    [[nodiscard]] std::vector<ContextMenuControlEntry> viewMenuEntries() const;
    [[nodiscard]] std::vector<ContextMenuControlEntry> toolsMenuEntries();
    [[nodiscard]] std::vector<ContextMenuControlEntry> archiveMenuEntries() const;
    [[nodiscard]] std::vector<ContextMenuControlEntry> helpMenuEntries() const;
    [[nodiscard]] std::vector<ContextMenuControlEntry> splitViewMenuEntries() const;
    [[nodiscard]] std::optional<std::vector<ContextMenuControlEntry>> applicationMenuEntries(std::size_t menuIndex);

    [[nodiscard]] const std::optional<std::filesystem::path>& contextMenuTarget() const noexcept {
      return m_contextMenuTarget;
    }
    void setContextMenuTarget(std::optional<std::filesystem::path> target) { m_contextMenuTarget = std::move(target); }

  private:
    void openMainContextMenu(
        ContextMenuPopupRequest request, bool highlightOnOpen, bool preferSurfaceOutput, bool showShortcuts = true
    );
    [[nodiscard]] std::vector<ContextMenuControlEntry>
    itemContextMenuEntries(std::size_t index, bool applyLayout = true);
    [[nodiscard]] std::vector<ContextMenuControlEntry> emptyContextMenuEntries(bool applyLayout = true) const;
    void appendCustomActions(std::vector<ContextMenuControlEntry>& entries, custom_actions::Placement placement);
    bool dispatchCustomAction(int id);
    bool dispatchSearchAndArchiveAction(const ContextMenuControlEntry& entry);
    bool dispatchToolsAndAdminAction(const ContextMenuControlEntry& entry);
    bool dispatchFileAndLaunchAction(const ContextMenuControlEntry& entry);
    bool dispatchTabAndPreviewAction(const ContextMenuControlEntry& entry);
    bool dispatchPlacesAction(const ContextMenuControlEntry& entry, const Place* target);
    bool dispatchSelectionAndClipboardAction(const ContextMenuControlEntry& entry);
    bool dispatchFileMutationAction(const ContextMenuControlEntry& entry);
    bool dispatchViewAndSortAction(const ContextMenuControlEntry& entry);

    friend class ::FileManagerTestAccess;

    void persistApplicationMenuPreference();

    WaylandConnection& m_wayland;
    RenderContext& m_renderContext;
    AnimationManager& m_menuAnimations;
    InputDispatcher& m_dispatcher;
    FileManagerSettings& m_settings;
    FileOperationManager& m_operations;
    TabManager& m_tabs;
    [[nodiscard]] FileListHeaderController& listHeader() const noexcept {
      return m_callbacks.activeListHeader ? m_callbacks.activeListHeader() : m_listHeader;
    }
    FileListHeaderController& m_listHeader;
    PlacesSidebarController& m_places;
    ChecksumDialogController& m_checksumDialog;
    HelpDialogController& m_helpDialog;
    ProtectedFileManager& m_protectedFiles;
    FileLaunchController& m_launcher;
    FileClipboardController& m_clipboard;
    NativeDataTransfer& m_transfer;
    Callbacks m_callbacks;

    std::unique_ptr<ContextMenuPopup> m_contextMenuPopup;
    bool m_addressBarMenuOpen = false;

    Flex* m_appMenuItems = nullptr;
    Button* m_fileMenuButton = nullptr;
    std::array<Button*, 5> m_applicationMenuButtons{};
    Box* m_applicationMenuUnderline = nullptr;
    AnimationManager::Id m_menuUnderlineAnimation = 0;
    float m_menuUnderlineStartX = 0.0F;
    float m_menuUnderlineStartWidth = 0.0F;
    std::optional<std::size_t> m_applicationMenuOpen;
    std::optional<std::size_t> m_applicationMenuHovered;
    Button* m_compactMenuButton = nullptr;
    bool m_showApplicationMenuBar = true;
    bool m_applicationMenuCollapsed = false;
    bool m_nextPlacesHighlightOnOpen = false;

    mutable std::vector<document_templates::Entry> m_userTemplates;
    std::vector<std::string> m_customActionIds;
    struct CustomActionMenu {
      TabId tab = kInvalidTabId;
      std::uint64_t navigation = 0;
      std::vector<std::string> selection;
      std::map<int, CustomAction> actions;
    };
    std::array<CustomActionMenu, 2> m_customActionMenus;
    std::optional<std::filesystem::path> m_contextMenuTarget;
  };

} // namespace filemanager

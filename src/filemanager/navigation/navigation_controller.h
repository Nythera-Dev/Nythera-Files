#pragma once

#include "filemanager/navigation/address_bar_menu_controller.h"
#include "filemanager/workspace/tab_manager.h"
#include "net/discovery/types.h"

#include <functional>
#include <memory>

class FileManagerTestAccess;
class Input;
class InputDispatcher;
class NativeDataTransfer;
class ToplevelSurface;
class WaylandConnection;
struct PointerEvent;
struct KeyboardEvent;
struct KeyChord;

namespace filemanager {
  class FileManagerSettings;
  class WorkspaceController;
  class FileMenuController;
  class NavigationController {
  public:
    using DestinationReply = std::function<void(std::optional<std::filesystem::path>, std::string)>;
    struct Callbacks {
      std::function<bool()> windowOpen;
      std::function<ToplevelSurface*()> surface;
      std::function<bool()> modalOpen;
      std::function<void(std::string)> status;
      std::function<void()> clearTypeahead;
      std::function<void(std::string)> copyText;
      std::function<void(const net::discovery::FilesystemDestination&, DestinationReply)>
          openDestination;
      std::function<TabViewState(const std::filesystem::path&)> directoryView;
      std::function<void(const std::filesystem::path&)> launchNewWindow;
      std::function<TabId(const std::filesystem::path&, bool)> openFolderInNewTab;
      std::function<std::optional<std::size_t>()> newTabInsertIndex;
    };
    NavigationController(
        TabManager& tabs,
        WorkspaceController& workspace,
        FileManagerSettings& settings,
        FileMenuController& menus,
        WaylandConnection& wayland,
        InputDispatcher& dispatcher,
        NativeDataTransfer& transfer,
        std::uint32_t& inputSerial,
        std::weak_ptr<bool> alive,
        Callbacks callbacks
    );
    NavigationController(const NavigationController&) = delete;
    NavigationController& operator=(const NavigationController&) = delete;
    void navigate(
        const std::filesystem::path& path,
        bool recordHistory = true,
        std::string_view revealName = {}
    );
    void navigateLocation(BrowserLocation location, bool recordHistory = true);
    void navigateTrash();
    void navigateBack();
    void navigateForward();
    void navigateUp();
    void jumpBackHistory(std::size_t steps);
    void jumpForwardHistory(std::size_t steps);
    void openHistoryMenu(bool forward, float x, float y);
    bool openExternalPaths(
        bool reveal,
        const std::vector<std::filesystem::path>& paths,
        bool& reuseInitialTab,
        std::optional<std::size_t> index
    );
    void openNetworkDestination(
        const net::discovery::FilesystemDestination& dest,
        std::function<bool()> stillSelected = {}
    );
    void openFolderWithMiddleClick(BrowserLocation target);
    [[nodiscard]] bool canGoUp() const;
    [[nodiscard]] bool editingLocation() const { return m_editingLocation; }
    [[nodiscard]] bool editorFocused() const;
    [[nodiscard]] std::unique_ptr<AddressBar> buildAddressBar();
    void detachUi();
    void cancelListing() { m_addressBarMenu.cancelListing(); }
    void closeAddressMenu() { m_addressBarMenu.close(); }
    void rebuildBreadcrumbs();
    void syncLocationText(const std::filesystem::path& path);
    void applyAddressPreferences(bool modeChanged, bool styleChanged);
    void setLocationEditMode(bool editing, bool preserveOutsideClickFocus = false);
    void handleLocationInputAction(int id);
    bool handleEditorPointer(const PointerEvent& event);
    void handleEditorKey(
        const KeyboardEvent& event,
        std::uint32_t mods,
        KeyChord chord,
        bool locationShortcut
    );

  private:
    friend class ::FileManagerTestAccess;
    BrowserTab& activeTab() const { return m_tabs.activeTab(); }
    DirectorySession& activeSession() const { return activeTab().session; }
    [[nodiscard]] AddressBarMenuController::Callbacks makeAddressBarMenuCallbacks();
    void closeLocationAutocomplete();
    bool acceptLocationAutocompleteTab();
    void submitLocationInput(std::string value);
    void deferCancelLocationEdit();
    void pasteLocationFromClipboard();
    void openLocationContextMenu(float x, float y, bool highlightOnOpen);
    TabManager& m_tabs;
    WorkspaceController& m_workspace;
    FileManagerSettings& m_settings;
    FileMenuController& m_menus;
    WaylandConnection& m_wayland;
    InputDispatcher& m_dispatcher;
    NativeDataTransfer& m_transfer;
    std::uint32_t& m_lastInputSerial;
    std::weak_ptr<bool> m_alive;
    Callbacks m_callbacks;
    AddressBarMenuController m_addressBarMenu{makeAddressBarMenuCallbacks()};
    AddressBar* m_addressBar = nullptr;
    Input* m_locationInput = nullptr;
    bool m_showingLocationSuggestions = false;
    bool m_editingLocation = false;
    std::uint64_t m_locationEditGeneration = 0;
    std::uint64_t m_destinationGeneration = 0;
    std::function<void(std::function<void(std::optional<std::string>)>)>
        m_readLocationClipboardForTesting;
  };
} // namespace filemanager

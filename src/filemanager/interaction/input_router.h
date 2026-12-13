#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
class FileDialogPopup;
class PropertiesWindow;
class FileManagerTestAccess;
class SelectDropdownPopup;
struct PointerEvent;
struct KeyboardEvent;
class WaylandConnection;
class InputDispatcher;
class NativeDataTransfer;

namespace filemanager {
  namespace shortcuts {
    struct Definition;
  }
  enum class ViewColumn;
  class MainWindowController;
  class TabManager;
  class WorkspaceController;
  class TabBarController;
  class PlacesSidebarController;
  class FileSelectionController;
  class FileTransferController;
  class FileClipboardController;
  class FileMenuController;
  class ModalDialogHost;
  class ProgressWindow;
  class FileManagerSettings;
  class NavigationController;
  class ViewPreferencesController;
  class SearchBarController;
  class StatusBarController;
  class PreviewController;
  class InlineEditController;
  class FileLaunchController;
  class SettingsWindow;
  class InputRouter {
  public:
    struct Dependencies {
      WaylandConnection& wayland;
      InputDispatcher& dispatcher;
      NativeDataTransfer& transfer;
      MainWindowController& window;
      TabManager& tabs;
      WorkspaceController& workspace;
      TabBarController& tabBar;
      PlacesSidebarController& places;
      FileSelectionController& selection;
      FileTransferController& transfers;
      FileClipboardController& clipboard;
      FileMenuController& menus;
      ModalDialogHost& modalDialog;
      ProgressWindow& progressWindow;
      FileManagerSettings& settings;
      NavigationController& navigation;
      ViewPreferencesController& viewPreferences;
      SearchBarController& searchBarController;
      StatusBarController& status;
      PreviewController& preview;
      InlineEditController& inlineEdit;
      const std::unique_ptr<SelectDropdownPopup>& patternDropdown;
      FileLaunchController& launcher;
      const std::unique_ptr<FileDialogPopup>& destinationPicker;
      const std::unique_ptr<PropertiesWindow>& propertiesWindow;
      const std::unique_ptr<SettingsWindow>& settingsWindow;
      std::uint32_t& lastInputSerial;
    };
    struct Callbacks {
      std::function<ModalDialogHost&()> activeModalDialog;
      std::function<void()> recordActivity;
      std::function<void()> cancelQuitConfirmation;
      std::function<void()> closePatternSelection;
      std::function<void()> togglePatternSelection;
      std::function<void()> focusSearch;
      std::function<void()> closeSearch;
    };
    InputRouter(Dependencies services, Callbacks callbacks) : m_services(services), m_callbacks(std::move(callbacks)) {}
    void bindKeyboardFocus();
    void bindWindowEvents();
    [[nodiscard]] std::uint32_t keyboardModifiers() const { return m_keyboardModifiers; }
    [[nodiscard]] std::uint32_t pointerSerial() const { return m_pointerSerial; }
    [[nodiscard]] auto hoveredColumn() const { return m_hoveredFileColumn; }
    [[nodiscard]] bool
    hasActiveGesture(bool includeStatusResize = true, bool includeListHeader = true, bool includeTabBar = true) const;
    void handlePointer(const PointerEvent& event);
    void dispatchPointer(const PointerEvent& event);
    void syncTooltipHover();
    void handleKeyboard(const KeyboardEvent& event);
    void handleWindowKeyEvent(const KeyboardEvent& event);
    [[nodiscard]] bool handleSidebarKeyboardNavigation(std::uint32_t sym, std::uint32_t mods);

    void openFocusedContextMenu();

  private:
    friend class ::FileManagerTestAccess;
    bool dispatchApplicationShortcut(
        const filemanager::shortcuts::Definition& shortcut, const KeyboardEvent& event, bool gridFocused
    );
    std::uint32_t m_keyboardModifiers = 0;
    std::uint32_t m_pointerSerial = 0;
    Dependencies m_services;
    Callbacks m_callbacks;
    std::optional<filemanager::ViewColumn> m_hoveredFileColumn;
    std::optional<float> m_filePointerX;
  };
} // namespace filemanager

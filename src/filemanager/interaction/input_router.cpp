#include "filemanager/interaction/input_router.h"

#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "core/input/keybind_matcher.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/dialogs/progress_window.h"
#include "filemanager/integrations/file_launch_controller.h"
#include "filemanager/interaction/application_shortcuts.h"
#include "filemanager/interaction/file_interaction.h"
#include "filemanager/interaction/file_selection_controller.h"
#include "filemanager/interaction/inline_edit_controller.h"
#include "filemanager/menus/file_menu_controller.h"
#include "filemanager/menus/menu_ids.h"
#include "filemanager/navigation/navigation_controller.h"
#include "filemanager/places/places_sidebar.h"
#include "filemanager/preview/preview_controller.h"
#include "filemanager/properties/properties_window.h"
#include "filemanager/search/search_bar_controller.h"
#include "filemanager/settings/settings_window.h"
#include "filemanager/transfer/file_clipboard_controller.h"
#include "filemanager/transfer/file_transfer_controller.h"
#include "filemanager/views/file_view_zoom.h"
#include "filemanager/views/view_preferences_controller.h"
#include "filemanager/window/main_window_controller.h"
#include "filemanager/window/status_bar_controller.h"
#include "filemanager/workspace/tab_bar_controller.h"
#include "filemanager/workspace/tab_manager.h"
#include "filemanager/workspace/workspace_controller.h"
#include "render/scene/input_area.h"
#include "render/scene/input_dispatcher.h"
#include "ui/controls/button.h"
#include "ui/controls/select_dropdown_popup.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/dialogs/file_dialog_popup.h"
#include "ui/scroll_into_view.h"
#include "ui/tooltip/tooltip_manager.h"
#include "wayland/native_data_transfer.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace filemanager {
  bool InputRouter::dispatchApplicationShortcut(
      const filemanager::shortcuts::Definition& shortcut,
      const KeyboardEvent& event,
      bool gridFocused
  ) {
    using namespace filemanager::shortcuts;
    using namespace filemanager::menu_id;
    const int command = shortcut.command;
    const bool gridAction = command == kFileOpen
        || command == kQuickLook
        || command == SelectSpace
        || command == AddSelectionRange
        || isSelectionMovement(command);
    if (gridAction && (!gridFocused || !m_services.workspace.activeGrid()))
      return false;
    if (event.repeat && !shortcut.repeat)
      return true;

    if (shortcut.route == Route::ExternalTool || shortcut.route == Route::Custom) {
      m_services.menus.activateShortcut(shortcut);
      return true;
    }

    if (shortcut.route == Route::Places) {
      const auto& rows = m_services.places.placeRows();
      const auto* focused = m_services.dispatcher.focusedArea();
      const auto found = std::ranges::find_if(rows, [focused](const auto& row) {
        return row.first && row.first->inputArea() == focused;
      });
      m_services.menus.activatePlaceShortcut(
          command,
          found == rows.end() ? nullptr : &found->second
      );
      return true;
    }

    if (isSelectionMovement(command)) {
      constexpr std::array<std::uint32_t, 8> keys{
          XKB_KEY_Up,
          XKB_KEY_Down,
          XKB_KEY_Left,
          XKB_KEY_Right,
          XKB_KEY_Home,
          XKB_KEY_End,
          XKB_KEY_Page_Up,
          XKB_KEY_Page_Down
      };
      const auto mods = event.modifiers & (KeyMod::Ctrl | KeyMod::Shift);
      const bool inherited = resolve(
                                 m_services.settings.shortcutActions(),
                                 m_services.settings.shortcutOverrides(),
                                 {event.sym, event.modifiers}
                             )
          != &shortcut;
      (void)m_services.selection.navigateByKeyboard(
          keys[static_cast<std::size_t>(command - SelectionUp)],
          inherited ? mods : 0
      );
      return true;
    }

    if (command >= Tab1 && command <= LastTab) {
      if (m_services.inlineEdit.renaming())
        m_services.inlineEdit.cancelRename();
      const auto index = static_cast<std::size_t>(command - Tab1);
      if (command == LastTab && !m_services.tabs.tabs().empty())
        (void)m_services.tabs.activateTab(m_services.tabs.tabs().back()->id);
      else if (index < m_services.tabs.tabs().size())
        (void)m_services.tabs.activateTab(m_services.tabs.tabs()[index]->id);
      return true;
    }

    if (command >= MenuBar && command <= HelpMenu) {
      m_services.wayland.stopKeyRepeat();
      (void)m_services.menus.openApplicationMenuFromKeyboard(
          command == MenuBar ? 0 : static_cast<std::size_t>(command - FileMenu)
      );
      return true;
    }

    switch (command) {
    case Location:
      m_services.navigation.setLocationEditMode(true);
      return true;
    case ContextMenu:
      openFocusedContextMenu();
      return true;
    case Parent:
      m_services.navigation.navigateUp();
      return true;
    case Back:
      m_services.navigation.navigateBack();
      return true;
    case Forward:
      m_services.navigation.navigateForward();
      return true;
    case Home:
      m_services.navigation.navigate(std::filesystem::path(g_get_home_dir()));
      return true;
    case Preview:
      m_services.preview.togglePreviewPane();
      return true;
    case DuplicateTab:
      (void)m_services.tabs.duplicateTab(m_services.tabs.activeTabId());
      return true;
    case CloseOtherTabs:
      (void)m_services.tabs.closeOtherTabs(m_services.tabs.activeTabId());
      return true;
    case CloseTabsRight:
      (void)m_services.tabs.closeTabsToRight(m_services.tabs.activeTabId());
      return true;
    case CopyPath: {
      const auto paths = m_services.tabs.activeTab().selectedPathsOrdered();
      if (paths.size() == 1)
        m_services.clipboard.writeDesktopClipboard(paths.front(), "text/plain;charset=utf-8");
      else if (paths.empty())
        m_services.clipboard.writeDesktopClipboard(
            m_services.tabs.activeTab().session.path().string(),
            "text/plain;charset=utf-8"
        );
      return true;
    }
    case kQuickLook: {
      const auto chord = normalize({event.sym, event.modifiers});
      if (chord == KeyChord{XKB_KEY_space, 0}
          && m_services.selection.isTypeaheadActive(std::chrono::milliseconds(800)))
        (void)m_services.selection.handleTypeahead(' ');
      else if (!m_services.preview.openQuickLook() && chord == KeyChord{XKB_KEY_space, 0})
        (void)m_services.selection.handleSpaceSelection(0);
      return true;
    }
    case SearchScopeMenu:
      m_services.searchBarController.openScopeMenu();
      return true;
    case SearchModeMenu:
      m_services.searchBarController.openModeMenu();
      return true;
    case SearchHistoryMenu:
      m_services.searchBarController.openHistoryMenu();
      return true;
    case AddSelectionRange:
      (void)m_services.selection.handleSpaceSelection(KeyMod::Ctrl | KeyMod::Shift);
      return true;
    case SelectSpace: {
      // The two legacy bindings have different selection semantics. Alternate
      // chords inherit the semantics of the slot they replace.
      const auto& keys = effective(shortcut, m_services.settings.shortcutOverrides());
      const auto chord = normalize({event.sym, event.modifiers});
      (void)m_services.selection.handleSpaceSelection(
          keys[0] == chord ? KeyMod::Ctrl : KeyMod::Shift
      );
      return true;
    }
    case kFileNewWindow:
      if (m_services.places.hasActiveDeviceOperations()) {
        m_services.status.setStatus("Wait for the device operation to finish");
        return true;
      }
      break;
    case kNewTab:
    case kReopenClosedTab:
    case kCloseTab:
      if (m_services.inlineEdit.renaming())
        m_services.inlineEdit.cancelRename();
      break;
    default:
      break;
    }
    m_services.menus.activateShortcut(shortcut);
    return true;
  }

  void InputRouter::bindKeyboardFocus() {
    m_services.wayland.setKeyboardFocusCallback([this](wl_surface* /*surface*/, bool entered) {
      if (!entered) {
        m_keyboardModifiers = 0;
        m_services.wayland.stopKeyRepeat();
        m_services.selection.clearTypeahead();
      } else {
        m_keyboardModifiers = m_services.wayland.keyboardModifiers();
      }
    });
  }

  void InputRouter::bindWindowEvents() {
    m_services.wayland.setPointerEventCallback([this](const PointerEvent& event) {
      if (event.type == PointerEvent::Type::Button && event.pressed)
        m_services.navigation.cancelListing();
      if (m_services.launcher.handleAppPickerPointer(event))
        return;
      if (m_services.destinationPicker && m_services.destinationPicker->onPointerEvent(event))
        return;
      if (m_services.propertiesWindow
          && m_services.propertiesWindow->isOpen()
          && m_services.propertiesWindow->ownsSurface(event.surface))
        m_services.propertiesWindow->handlePointer(event);
      else if (
          m_services.settingsWindow
          && m_services.settingsWindow->isOpen()
          && m_services.settingsWindow->ownsSurface(event.surface)
      )
        (void)m_services.settingsWindow->handlePointer(event);
      else
        handlePointer(event);
    });
    m_services.dispatcher.setCursorShapeCallback([this](std::uint32_t serial, std::uint32_t shape) {
      m_services.wayland.setCursorShape(serial, shape);
    });
    m_services.wayland.setKeyboardEventCallback([this](const KeyboardEvent& event) {
      if (event.pressed && !event.repeat) {
        m_services.navigation.cancelListing();
        m_services.lastInputSerial = m_services.wayland.lastInputSerial();
      }
      if (m_services.launcher.isApplicationPickerOpen()
          && m_services.launcher.handleKeyboard(event))
        return;
      if (m_services.destinationPicker
          && m_services.destinationPicker->handlesKeyboardForSurface(
              m_services.wayland.lastKeyboardSurface()
          ))
        m_services.destinationPicker->onKeyboardEvent(event);
      else if (m_services.menus.isContextMenuOpen() && m_services.menus.handleKeyboard(event))
        return;
      else if (m_services.patternDropdown && m_services.patternDropdown->isSelectDropdownOpen())
        m_services.patternDropdown->onKeyboardEvent(event);
      else if (
          m_callbacks.activeModalDialog().ownsSurface(m_services.wayland.lastKeyboardSurface())
      )
        m_callbacks.activeModalDialog().handleKeyboard(event);
      else if (
          m_services.propertiesWindow
          && m_services.propertiesWindow->isOpen()
          && m_services.propertiesWindow->ownsSurface(m_services.wayland.lastKeyboardSurface())
      )
        m_services.propertiesWindow->handleKeyboard(event);
      else if (
          m_services.settingsWindow
          && m_services.settingsWindow->isOpen()
          && m_services.settingsWindow->ownsSurface(m_services.wayland.lastKeyboardSurface())
      )
        m_services.settingsWindow->handleKeyboard(event);
      else if (m_services.modalDialog.isOpen()) {
        // While a nested editor is open, the management surface stays visible but modal.
        if (&m_callbacks.activeModalDialog() == &m_services.modalDialog)
          m_services.modalDialog.handleKeyboard(event);
      } else if (m_services.progressWindow.ownsSurface(m_services.wayland.lastKeyboardSurface()))
        m_services.progressWindow.handleKeyboard(event);
      else
        handleKeyboard(event);
    });
    m_services.wayland.setKeyboardModifiersCallback([this](std::uint32_t modifiers) {
      m_keyboardModifiers = modifiers;
      m_services.transfer.updateDragTarget();
      if (m_services.transfers.isDraggingFiles() && m_services.window.surface())
        m_services.window.surface()->requestUpdate();
    });
  }

  namespace {
    void collectFocusableDescendants(Node* node, std::vector<InputArea*>& out) {
      if (node == nullptr || !node->visible()) {
        return;
      }
      if (auto* area = dynamic_cast<InputArea*>(node);
          area != nullptr && area->enabled() && area->focusable() && area->tabStop()) {
        out.push_back(area);
      }
      for (const auto& child : node->children()) {
        collectFocusableDescendants(child.get(), out);
      }
    }
  } // namespace

  bool InputRouter::hasActiveGesture(
      bool includeStatusResize,
      bool includeListHeader,
      bool includeTabBar
  ) const {
    return m_services.transfers.isDragPending()
        || m_services.transfers.isDraggingFiles()
        || m_services.transfer.dragging()
        || m_services.places.gestureActive()
        || (includeListHeader && m_services.workspace.headerGestureActive())
        || (includeTabBar && m_services.tabBar.gestureActive())
        || m_services.workspace.resizing()
        || m_services.window.resizingSidebar()
        || m_services.preview.resizing()
        || (includeStatusResize && m_services.status.resizing())
        || (m_services.workspace.activeGrid()
            && m_services.workspace.activeGrid()->rubberBandActive());
  }

  void InputRouter::syncTooltipHover() {
    m_services.dispatcher.syncPointerHover();
    const auto column = m_filePointerX
        ? m_services.workspace.activeListHeader().columnAt(*m_filePointerX)
        : std::nullopt;
    if (column != m_hoveredFileColumn) {
      m_hoveredFileColumn = column;
      if (m_services.dispatcher.hoveredArea())
        m_services.dispatcher.hoveredArea()->requestTooltipRefresh();
    }
    if (m_services.window.surface() && !m_callbacks.activeModalDialog().hoverTooltipsEnabled())
      TooltipManager::instance().onHoverChange(
          m_services.dispatcher.hoveredArea(),
          m_services.window.surface()->xdgSurface(),
          m_services.wayland.outputForSurface(m_services.window.surface()->wlSurface())
      );
  }

  void InputRouter::handlePointer(const PointerEvent& event) {
    if (m_services.window.surface() && event.surface == m_services.window.surface()->wlSurface()) {
      if (event.type == PointerEvent::Type::Enter || event.type == PointerEvent::Type::Motion) {
        m_filePointerX = static_cast<float>(event.sx);
        TooltipManager::instance().setPointerPosition(
            *m_filePointerX,
            static_cast<float>(event.sy)
        );
      }
      // Menu routing below can consume the leave before the main dispatcher sees it.
      if (event.type == PointerEvent::Type::Leave) {
        m_filePointerX.reset();
        m_services.dispatcher.pointerLeave();
      }
      if (event.type == PointerEvent::Type::Axis
          || (event.type == PointerEvent::Type::Button && event.pressed))
        TooltipManager::instance().forceDestroy();
    } else if (event.type == PointerEvent::Type::Enter) {
      m_filePointerX.reset();
      m_services.dispatcher.pointerLeave();
    }
    dispatchPointer(event);
    syncTooltipHover();
  }

  void InputRouter::dispatchPointer(const PointerEvent& event) {
    if (m_services.patternDropdown && m_services.patternDropdown->isSelectDropdownOpen()) {
      if (m_services.patternDropdown->onPointerEvent(event))
        return;
      if (event.type == PointerEvent::Type::Button && event.pressed)
        m_services.patternDropdown->closeSelectDropdown();
    }
    if (m_services.navigation.handleEditorPointer(event))
      return;
    if (event.type == PointerEvent::Type::Button && event.pressed && event.button == BTN_RIGHT)
      TooltipManager::instance().forceDestroy();
    if (m_services.menus.handlePointer(event))
      return;
    if (m_services.window.surface()
        && event.surface == m_services.window.surface()->wlSurface()
        && event.type == PointerEvent::Type::Button
        && event.button == BTN_RIGHT
        && event.pressed
        && !m_services.modalDialog.isOpen()) {
      const auto x = static_cast<float>(event.sx), y = static_cast<float>(event.sy);
      if (const auto direction = m_services.window.historyButtonAt(x, y)) {
        m_services.lastInputSerial = event.serial;
        m_services.navigation
            .openHistoryMenu(*direction == MainWindowController::HistoryButton::Forward, x, y);
        return;
      }
    }
    if (event.type == PointerEvent::Type::Button && event.pressed)
      m_services.lastInputSerial = event.serial;
    if (m_services.modalDialog.isOpen()) {
      if (m_services.preview.quickLookOpen()
          && m_services.window.surface()
          && event.surface == m_services.window.surface()->wlSurface()
          && event.type == PointerEvent::Type::Button
          && event.pressed) {
        m_services.modalDialog.closeDialog(0);
        return;
      }
      m_callbacks.activeModalDialog().handlePointer(event);
      return;
    }
    if (m_services.progressWindow.ownsSurface(event.surface)) {
      m_services.progressWindow.handlePointer(event);
      return;
    }
    if (!m_services.window.surface() || event.surface != m_services.window.surface()->wlSurface())
      return;
    if ((event.type == PointerEvent::Type::Button && event.pressed)
        || event.type == PointerEvent::Type::Axis)
      m_callbacks.recordActivity();
    const auto x = static_cast<float>(event.sx), y = static_cast<float>(event.sy);
    if (event.type == PointerEvent::Type::Button
        && event.pressed
        && (event.button == BTN_LEFT || event.button == BTN_RIGHT))
      m_services.inlineEdit.handleOutsidePress(x, y);
    if (m_services.transfers.isDraggingFiles()
        && !m_services.transfer.dragging()
        && m_services.transfers.handleFileDragPointer(event, x, y))
      return;
    if (m_services.tabBar.handlePointer(event, x, y))
      return;
    if (m_services.workspace.handleSplitPointer(event, x, y))
      return;
    const bool browsingNetwork = m_services.tabs.activeTab().session.browsingNetwork();
    if (m_services.workspace.handlePanePointer(event, x, y, m_keyboardModifiers))
      return;
    if (m_services.status.handleDivider(event, x, y))
      return;
    if (event.type == PointerEvent::Type::Leave
        && (m_services.transfers.isDraggingFiles() || m_services.transfers.isDragPending())) {
      m_services.transfers.handlePointerLeaveDuringDrag();
      return;
    }
    if (event.type == PointerEvent::Type::Enter && event.serial)
      m_pointerSerial = event.serial;
    if ((m_services.transfer.dragging() && !m_services.transfer.dragDropped())
        || m_services.transfers.isProtocolDragInside()) {
      if (event.type == PointerEvent::Type::Axis)
        m_services.transfers.handleAxisDuringProtocolDrag(event);
      return;
    }
    if (m_services.transfer.dragDropped()
        && (m_services.transfers.isDragPending() || m_services.transfers.isDraggingFiles())
        && !m_services.transfers.switchingDragTab())
      m_services.transfers.cancelFileGesture();
    if (event.type == PointerEvent::Type::Axis
        && (m_keyboardModifiers & KeyMod::Ctrl)
        && !browsingNetwork
        && !m_services.transfers.isDragPending()
        && !m_services.transfers.isDraggingFiles()
        && !m_services.places.isReordering()
        && m_services.workspace.activeGrid()
        && !m_services.inlineEdit.renaming()) {
      float gx = 0, gy = 0;
      Node::absolutePosition(m_services.workspace.activeGrid(), gx, gy);
      if (x >= gx
          && x < gx + m_services.workspace.activeGrid()->width()
          && y >= gy
          && y < gy + m_services.workspace.activeGrid()->height()) {
        const double delta = event.axisValue120 != 0 ? event.axisValue120
            : event.axisDiscrete != 0                ? event.axisDiscrete
                                                     : event.axisValue;
        if (delta != 0 && event.axis == 0) {
          m_services.viewPreferences.adjustViewScale(
              m_services.workspace.activeListHeader().viewScale()
              + (delta < 0 ? filemanager::view_zoom::kStep : -filemanager::view_zoom::kStep)
          );
        }
        return;
      }
    }
    if (m_services.places.handleActiveReorderPointer(event, x, y, m_pointerSerial))
      return;
    if ((!m_services.workspace.isPointOverSplitCloseButton(x, y)
         || m_services.transfers.isDraggingFiles()
         || m_services.transfers.isDragPending())
        && m_services.transfers.handleFileDragPointer(event, x, y))
      return;
    if (!m_services.window.resizingSidebar()
        && m_services.preview.handlePreviewDivider(event, x, y))
      return;
    if (m_services.window.handleSidebarDivider(event, x, y, m_pointerSerial, m_services.places))
      return;
    if (m_services.selection.handleActiveRubberBandPointer(event, x, y))
      return;
    if ((event.type == PointerEvent::Type::Button && event.pressed)
        && m_services.selection.focusVisible()) {
      m_services.selection.setFocusVisible(false);
      if (auto* grid = m_services.workspace.activeGrid())
        grid->notifyDataChanged();
    }

    if (m_services.places.tryBeginReorderPress(event, x, y))
      return;
    if (event.type == PointerEvent::Type::Button
        && event.button == BTN_LEFT
        && event.pressed
        && !m_services.workspace.isPointOverSplitCloseButton(x, y)
        && m_services.selection.handleDragPressSelection(x, y, event.serial))
      return;
    if (!browsingNetwork
        && event.type == PointerEvent::Type::Button
        && event.button == BTN_LEFT
        && event.pressed
        && !m_services.workspace.isPointOverSplitCloseButton(x, y)
        && m_services.selection.tryBeginRubberBand(x, y))
      return;
    switch (event.type) {
    case PointerEvent::Type::Enter:
      m_services.dispatcher.pointerEnter(x, y, event.serial);
      break;
    case PointerEvent::Type::Leave:
      m_services.dispatcher.pointerLeave();
      break;
    case PointerEvent::Type::Motion:
      m_services.dispatcher.pointerMotion(x, y, event.serial);
      break;
    case PointerEvent::Type::Button:
      if (event.button == BTN_LEFT || event.button == BTN_RIGHT || event.button == BTN_MIDDLE) {
        if (event.pressed && event.button == BTN_LEFT)
          m_services.selection.recordPointerClickTime(event.time);
        m_services.dispatcher
            .pointerButton(x, y, event.button, event.pressed, event.serial, event.time, false);
        // The virtual canvas only covers populated rows. The remainder of the
        // grid viewport still belongs to the directory background.
        if (!browsingNetwork
            && event.button == BTN_RIGHT
            && event.pressed
            && m_services.workspace.activeGrid()
            && !m_services.menus.isContextMenuOpen()) {
          float gridX = 0.0F;
          float gridY = 0.0F;
          Node::absolutePosition(m_services.workspace.activeGrid(), gridX, gridY);
          if (x >= gridX
              && x < gridX + m_services.workspace.activeGrid()->width()
              && y >= gridY
              && y < gridY + m_services.workspace.activeGrid()->height())
            m_services.menus.openEmptyContextMenu(x, y);
        }
      }
      break;
    case PointerEvent::Type::Axis:
      m_services.dispatcher.pointerAxis(
          x,
          y,
          event.axis,
          event.axisSource,
          event.axisValue,
          event.axisDiscrete,
          event.axisValue120,
          event.axisLines,
          event.axisGestureSerial
      );
      break;
    }
  }

  void InputRouter::openFocusedContextMenu() {
    m_services.wayland.stopKeyRepeat();
    InputArea* focused = m_services.dispatcher.focusedArea();
    if (focused != nullptr && m_services.window.sidebarFocused()) {
      for (const auto& [button, place] : m_services.places.placeRows()) {
        if (button != nullptr && button->inputArea() == focused) {
          float x = 0.0F;
          float y = 0.0F;
          Node::absolutePosition(button, x, y);
          m_services.menus.setNextPlacesHighlightOnOpen(true);
          m_services.places.openPlaceMenu(
              place,
              x + std::min(24.0F, button->width() * 0.5F),
              y + button->height() * 0.5F
          );
          m_services.menus.setNextPlacesHighlightOnOpen(false);
          return;
        }
      }
    }
    if (m_services.workspace.activeGrid() == nullptr)
      return;
    m_services.selection.setFocusVisible(true);
    m_services.dispatcher.setFocus(m_services.workspace.activeGrid()->focusArea());
    float gx = 0.0F;
    float gy = 0.0F;
    Node::absolutePosition(m_services.workspace.activeGrid(), gx, gy);
    const float defaultX = gx + m_services.workspace.activeGrid()->width() * 0.5F;
    const float defaultY = gy + m_services.workspace.activeGrid()->height() * 0.5F;
    const auto selected = m_services.workspace.activeGrid()->selectedIndex();
    if (selected.has_value() && *selected < m_services.tabs.activeTab().session.entries().size()) {
      float ax = defaultX;
      float ay = defaultY;
      (void)m_services.workspace.activeGrid()->absoluteAnchorForIndex(*selected, ax, ay);
      m_services.menus.openContextMenu(*selected, ax, ay, true);
    } else {
      m_services.menus.openEmptyContextMenu(defaultX, defaultY, true);
    }
  }

  bool InputRouter::handleSidebarKeyboardNavigation(std::uint32_t sym, std::uint32_t mods) {
    if (mods != 0U
        || m_services.window.sidebar() == nullptr
        || (!KeySymbol::isUp(sym) && !KeySymbol::isDown(sym)))
      return false;
    InputArea* focused = m_services.dispatcher.focusedArea();
    if (focused == nullptr || !m_services.window.sidebarFocused())
      return false;
    std::vector<InputArea*> targets;
    collectFocusableDescendants(m_services.window.sidebar(), targets);
    if (targets.empty())
      return false;
    const auto it = std::ranges::find(targets, focused);
    if (it == targets.end())
      return false;
    const auto idx = static_cast<std::size_t>(it - targets.begin());
    if (KeySymbol::isUp(sym) && idx > 0)
      m_services.dispatcher.setFocus(targets[idx - 1]);
    else if (KeySymbol::isDown(sym) && idx + 1 < targets.size())
      m_services.dispatcher.setFocus(targets[idx + 1]);
    if (m_services.window.surface())
      m_services.window.surface()->requestRedraw();
    return true;
  }

  void InputRouter::handleKeyboard(const KeyboardEvent& event) {
    if (!m_services.window.surface()
        || m_services.wayland.lastKeyboardSurface() != m_services.window.surface()->wlSurface())
      return;
    handleWindowKeyEvent(event);
  }

  void InputRouter::handleWindowKeyEvent(const KeyboardEvent& event) {
    if (!event.pressed) {
      m_services.dispatcher
          .keyEvent(event.sym, event.utf32, event.modifiers, false, event.preedit, false);
      return;
    }
    if (event.preedit) {
      if (m_services.dispatcher.focusedArea() != nullptr
          && m_services.dispatcher.focusedArea()->textInputClient() != nullptr)
        m_services.dispatcher.keyEvent(event.sym, event.utf32, event.modifiers, true, true, false);
      return;
    }
    if (!event.repeat)
      m_callbacks.recordActivity();

    const std::uint32_t mods =
        event.modifiers & (KeyMod::Ctrl | KeyMod::Shift | KeyMod::Alt | KeyMod::Super);
    InputArea* focused = m_services.dispatcher.focusedArea();
    const bool inLocationEdit = m_services.navigation.editorFocused();
    const bool inInlineRename =
        m_services.inlineEdit.editor() != nullptr && focused == m_services.inlineEdit.editor();

    using namespace filemanager::shortcuts;
    const KeyChord chord = normalize({event.sym, mods});
    const auto* shortcut = resolve(
        m_services.settings.shortcutActions(),
        m_services.settings.shortcutOverrides(),
        chord
    );
    const bool inSearch = m_services.searchBarController.ownsFocusedInput(focused);
    const bool inText = focused && focused->textInputClient();
    const bool gridIsFocused = focused == nullptr
        || (m_services.workspace.activeGrid() != nullptr
            && focused == m_services.workspace.activeGrid()->focusArea());

    if ((shortcut
         && shortcut->command == Cancel
         && (!inText || !isEditorKey(chord) || chord == KeyChord{XKB_KEY_Escape, 0}))
        || (event.sym == XKB_KEY_Escape
            && mods == 0U
            && (m_services.inlineEdit.renaming()
                || m_services.inlineEdit.editor()
                || m_services.navigation.editingLocation()
                || m_services.tabs.activeTab().patternSelection.isOpen()
                || m_services.transfer.dragging()
                || hasActiveGesture()
                || m_services.menus.isContextMenuOpen()))) {
      if (event.repeat)
        return;
      m_services.selection.clearTypeahead();
      if (m_services.menus.isContextMenuOpen()) {
        m_services.menus.closeContextMenu();
        return;
      }
      if (inInlineRename) {
        m_services.dispatcher.keyEvent(XKB_KEY_Escape, 0, 0, true, false);
        return;
      }
      if (m_services.inlineEdit.renaming()) {
        m_services.inlineEdit.cancelRename();
        return;
      }
      if (m_services.inlineEdit.editor()) {
        m_services.dispatcher.keyEvent(XKB_KEY_Escape, 0, 0, true, false);
        return;
      }
      if (m_services.navigation.editingLocation()) {
        m_services.navigation.setLocationEditMode(false);
        return;
      }
      if (m_services.transfer.dragging() && !m_services.transfer.dragDropped()) {
        m_services.transfer.cancelDrag();
        return;
      }
      if (hasActiveGesture()) {
        m_services.selection.cancelRubberBand();
        if (m_services.workspace.activeListHeader().gestureActive()) {
          m_services.dispatcher.cancelPointerCapture();
          m_services.workspace.cancelAllListHeaderGestures();
        }
        if (m_services.tabBar.gestureActive()) {
          m_services.dispatcher.cancelPointerCapture();
          m_services.tabBar.cancelGesture();
        }
        m_services.window.cancelSidebarResize();
        m_services.status.cancelResize();
        m_services.preview.cancelResize();
        m_services.places.cancelGesture();
        m_services.transfers.cancelLocalDragState();
        return;
      }
      if (m_services.tabs.activeTab().patternSelection.isOpen()) {
        m_callbacks.closePatternSelection();
        return;
      }
      if (m_services.tabs.activeTab().session.searchOpen()) {
        if (m_services.tabs.activeTab().session.search().status()
            == filemanager::FileSearchSession::Status::Searching)
          m_services.tabs.activeTab().session.stopSearch();
        else
          m_callbacks.closeSearch();
        return;
      }
      if (m_services.tabs.activeTab().hasSelection())
        m_services.selection.changeSelection(SelectionChange::None);
      m_services.clipboard.cancelCutSelection();
      return;
    }

    if (hasActiveGesture(false))
      return;

    if (shortcut
        && (shortcut->command == NextTab || shortcut->command == PreviousTab)
        && (!inText || allowedInText(shortcut->command, chord))) {
      if (m_services.inlineEdit.renaming())
        m_services.inlineEdit.cancelRename();
      (void)m_services.tabs.activateRelative(shortcut->command == NextTab ? 1 : -1);
      return;
    }

    if (shortcut
        && shortcut->command == Find
        && !inInlineRename
        && (!inText || allowedInText(Find, chord))) {
      if (!event.repeat)
        m_callbacks.focusSearch();
      return;
    }

    if (shortcut
        && shortcut->command == filemanager::menu_id::kSelectByPattern
        && !inInlineRename
        && (!inText || allowedInText(shortcut->command, chord))) {
      if (!event.repeat)
        m_callbacks.togglePatternSelection();
      return;
    }

    if (inSearch) {
      if (shortcut
          && shortcut->command == filemanager::menu_id::kRefresh
          && allowedInText(shortcut->command, chord)) {
        if (!event.repeat)
          m_services.menus.activateEntry({.id = filemanager::menu_id::kRefresh});
        return;
      }
      m_services.dispatcher
          .keyEvent(event.sym, event.utf32, event.modifiers, true, event.preedit, event.repeat);
      return;
    }

    if (inLocationEdit) {
      m_services.navigation.handleEditorKey(
          event,
          mods,
          chord,
          shortcut && shortcut->command == Location && allowedInText(Location, chord)
      );
      return;
    }

    if (inInlineRename) {
      if (KeySymbol::isTab(event.sym) && (mods == 0U || mods == KeyMod::Shift))
        return;
      if (event.sym == XKB_KEY_F2 || event.sym == XKB_KEY_Menu || event.sym == XKB_KEY_F10)
        return;
      m_services.dispatcher.keyEvent(
          event.sym,
          event.utf32,
          event.modifiers,
          event.pressed,
          event.preedit,
          event.repeat
      );
      return;
    }

    if (!shortcut
        && (mods == KeyMod::Shift
            || mods == KeyMod::Ctrl
            || mods == (KeyMod::Shift | KeyMod::Ctrl))) {
      // Shift extends the range and Ctrl moves the selection cursor for the
      // unmodified movement binding, unless that modified combination is assigned.
      const auto* movement = resolve(
          m_services.settings.shortcutActions(),
          m_services.settings.shortcutOverrides(),
          {chord.sym, 0}
      );
      if (movement && isSelectionMovement(movement->command))
        shortcut = movement;
    }
    const bool controlNavigation = !gridIsFocused
        && mods == 0U
        && (KeySymbol::isEnter(chord.sym)
            || KeySymbol::isSpace(chord.sym)
            || KeySymbol::isUp(chord.sym)
            || KeySymbol::isDown(chord.sym)
            || KeySymbol::isLeft(chord.sym)
            || KeySymbol::isRight(chord.sym));
    if (shortcut
        && !inText
        && !controlNavigation
        && dispatchApplicationShortcut(*shortcut, event, gridIsFocused))
      return;

    if (KeybindMatcher::matches(KeybindAction::TabNext, event.sym, event.modifiers)
        || KeybindMatcher::matches(KeybindAction::TabPrevious, event.sym, event.modifiers)) {
      m_services.dispatcher.keyEvent(
          event.sym,
          event.utf32,
          event.modifiers,
          event.pressed,
          event.preedit,
          event.repeat
      );
      if (m_services.workspace.activeGrid() != nullptr
          && m_services.dispatcher.focusedArea()
              == m_services.workspace.activeGrid()->focusArea()) {
        m_services.selection.setFocusVisible(true);
        m_services.workspace.activeGrid()->notifyDataChanged();
        if (m_services.window.surface())
          m_services.window.surface()->requestRedraw();
      }
      return;
    }

    if (!gridIsFocused) {
      if (handleSidebarKeyboardNavigation(event.sym, mods))
        return;
      m_services.dispatcher.keyEvent(
          event.sym,
          event.utf32,
          event.modifiers,
          event.pressed,
          event.preedit,
          event.repeat
      );
      return;
    }

    if (m_services.workspace.activeGrid() == nullptr)
      return;

    if ((mods & (KeyMod::Ctrl | KeyMod::Alt | KeyMod::Super)) == 0U
        && event.utf32 > 0x20U
        && event.utf32 != 0x7FU) {
      if (!event.repeat)
        (void)m_services.selection.handleTypeahead(event.utf32);
      return;
    }

    m_services.dispatcher.keyEvent(
        event.sym,
        event.utf32,
        event.modifiers,
        event.pressed,
        event.preedit,
        event.repeat
    );
  }

} // namespace filemanager

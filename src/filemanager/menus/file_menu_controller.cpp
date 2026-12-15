#include "filemanager/menus/file_menu_controller.h"

#include "core/files/display_text.h"
#include "filemanager/archive/file_archive_actions.h"
#include "filemanager/config/inherited_preferences.h"
#include "filemanager/dialogs/checksum_dialog.h"
#include "filemanager/directory/file_sort.h"
#include "filemanager/interaction/file_interaction.h"
#include "filemanager/menus/file_view_menu.h"
#include "filemanager/navigation/address_bar_menu_controller.h"
#include "filemanager/search/search_dropdown.h"
#include "filemanager/views/file_view_zoom.h"
#include "filemanager/views/view_columns.h"
#include "filemanager/workspace/workspace_controller.h"
#include "render/render_context.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/palette.h"
#include "ui/tooltip/tooltip_manager.h"
#include "xdg-shell-client-protocol.h"

#include <algorithm>
#include <cmath>
#include <linux/input-event-codes.h>
#include <ranges>
#include <utility>

namespace filemanager {

  namespace {

    ContextMenuControlEntry createNewMenuEntry(
        std::optional<bool> symlinkDirectory,
        std::vector<ContextMenuControlEntry> templates
    ) {
      std::vector<ContextMenuControlEntry> children{
          {.id = menu_id::kCreateFolder, .label = "Folder…", .actionGlyph = "folder-plus"},
          {.id = menu_id::kCreateEmptyFile, .label = "Empty File…", .actionGlyph = "file-plus"},
          {.id = menu_id::kCreateTextFile, .label = "Text File…", .actionGlyph = "file-text"}
      };
      if (!templates.empty()) {
        children.push_back({.separator = true});
        children.insert(
            children.end(),
            std::make_move_iterator(templates.begin()),
            std::make_move_iterator(templates.end())
        );
      }
      children.push_back({.separator = true});
      if (symlinkDirectory) {
        children.push_back(
            {.id = menu_id::kSelectionSymlink,
             .label = *symlinkDirectory ? "Symlink to Folder" : "Symlink to File",
             .actionGlyph = "link"}
        );
      }
      children.push_back(
          {.id = menu_id::kManualSymlink, .label = "Symlink…", .actionGlyph = "link"}
      );
      ContextMenuControlEntry createNew{
          .id = menu_id::kCreateNewSubmenu,
          .label = "Create New",
          .hasSubmenu = true,
          .submenuEntries = std::move(children),
          .actionGlyph = "plus",
          .attachSubmenuContent = true,
      };
      return createNew;
    }

  } // namespace

  FileMenuController::FileMenuController(
      WaylandConnection& wayland,
      RenderContext& renderContext,
      AnimationManager& menuAnimations,
      InputDispatcher& dispatcher,
      FileManagerSettings& settings,
      FileOperationManager& operations,
      TabManager& tabs,
      PlacesSidebarController& places,
      WorkspaceController& workspace,
      FileSelectionController& selection,
      std::uint32_t& lastInputSerial,
      HelpDialogController& helpDialog,
      ProtectedFileManager& protectedFiles,
      FileLaunchController& launcher,
      FileClipboardController& clipboard,
      NativeDataTransfer& transfer,
      Callbacks callbacks
  )
      : m_wayland(wayland),
        m_renderContext(renderContext),
        m_menuAnimations(menuAnimations),
        m_dispatcher(dispatcher),
        m_settings(settings),
        m_operations(operations),
        m_tabs(tabs),
        m_places(places),
        m_workspace(workspace),
        m_selection(selection),
        m_lastInputSerial(lastInputSerial),
        m_helpDialog(helpDialog),
        m_protectedFiles(protectedFiles),
        m_launcher(launcher),
        m_clipboard(clipboard),
        m_transfer(transfer),
        m_callbacks(std::move(callbacks)) {}

  FileListHeaderController& FileMenuController::listHeader() const noexcept {
    return m_workspace.activeListHeader();
  }

  FileMenuController::~FileMenuController() {
    m_menuAnimations.cancel(m_menuUnderlineAnimation);
    closeAll();
  }

  void FileMenuController::loadInitialPreference() {
    m_showApplicationMenuBar = m_settings.showApplicationMenuBar();
  }

  void FileMenuController::initializePopups(
      AppearanceProvider& appearance,
      LayerPopupHostRegistry& pickerHosts
  ) {
    m_launcher.initializePicker(appearance, pickerHosts);

    m_contextMenuPopup = std::make_unique<ContextMenuPopup>(m_wayland, m_renderContext);
    m_contextMenuPopup->setHighlightOnOpen(false);
    m_contextMenuPopup->setOnActivate([this](const ContextMenuControlEntry& entry) {
      activateEntry(entry);
    });
    m_contextMenuPopup->setOnDismissed([this] {
      m_addressBarMenuOpen = false;
      m_contextMenuPopup->setOnActivate([this](const ContextMenuControlEntry& entry) {
        activateEntry(entry);
      });
      m_applicationMenuOpen.reset();
      m_applicationMenuHovered.reset();
      for (std::size_t i = 0; i < m_applicationMenuButtons.size(); ++i) {
        if (m_applicationMenuButtons[i] && m_applicationMenuButtons[i]->hovered()) {
          m_applicationMenuHovered = i;
          break;
        }
      }
      updateApplicationMenuUnderline();
    });
  }

  void FileMenuController::attachMenuBarUi(Flex& appBar, float toolbarHeight) {
    auto menuItems = std::make_unique<Flex>();
    menuItems->setAlign(FlexAlign::Center);
    menuItems->setGap(Style::spaceXs);
    m_appMenuItems = menuItems.get();

    auto fileMenu = std::make_unique<Button>();
    fileMenu->setText("File");
    fileMenu->setVariant(ButtonVariant::Tab);
    fileMenu->setControlHeight(toolbarHeight);
    fileMenu->setPadding(0.0F, Style::spaceSm);
    m_fileMenuButton = fileMenu.get();
    fileMenu->setOnClick([this] {
      float x = 0, y = 0;
      Node::absolutePosition(m_fileMenuButton, x, y);
      const bool fromKeyboard = m_wayland.lastInputSource() == WaylandSeat::InputSource::Keyboard;
      openApplicationMenu(x, y + m_fileMenuButton->height(), 0, fromKeyboard);
    });
    m_applicationMenuButtons[0] = m_fileMenuButton;
    m_fileMenuButton->setOnEnter([this] {
      m_applicationMenuHovered = 0;
      updateApplicationMenuUnderline();
    });
    m_fileMenuButton->setOnLeave([this] {
      if (!m_applicationMenuOpen && m_applicationMenuHovered == 0) {
        m_applicationMenuHovered.reset();
        updateApplicationMenuUnderline();
      }
    });
    menuItems->addChild(std::move(fileMenu));

    const std::array<const char*, 4> menuNames{"Edit", "View", "Tools", "Help"};
    for (std::size_t i = 0; i < menuNames.size(); ++i) {
      const auto menuIndex = i + 1;
      auto item = std::make_unique<Button>();
      item->setText(menuNames[i]);
      item->setVariant(ButtonVariant::Tab);
      item->setFontSize(Style::fontSizeCaption);
      item->setControlHeight(toolbarHeight);
      item->setPadding(0.0F, Style::spaceSm);
      m_applicationMenuButtons[menuIndex] = item.get();
      if (menuIndex <= menu_id::kHelpMenuIndex) {
        item->setOnClick([this, index = menuIndex] {
          const auto* menu = m_applicationMenuButtons[index];
          float x = 0, y = 0;
          Node::absolutePosition(menu, x, y);
          const bool fromKeyboard =
              m_wayland.lastInputSource() == WaylandSeat::InputSource::Keyboard;
          openApplicationMenu(x, y + menu->height(), index, fromKeyboard);
        });
      } else {
        item->setOnClick([] {});
      }
      item->setOnEnter([this, index = menuIndex] {
        m_applicationMenuHovered = index;
        updateApplicationMenuUnderline();
      });
      item->setOnLeave([this, index = menuIndex] {
        if (!m_applicationMenuOpen && m_applicationMenuHovered == index) {
          m_applicationMenuHovered.reset();
          updateApplicationMenuUnderline();
        }
      });
      menuItems->addChild(std::move(item));
    }

    auto underline = std::make_unique<Box>();
    underline->setFill(colorSpecFromRole(ColorRole::Primary));
    underline->setRadius(1.0F);
    underline->setFrameSize(0.0F, 2.0F);
    underline->setOpacity(0.0F);
    underline->setHitTestVisible(false);
    underline->setParticipatesInLayout(false);
    underline->setZIndex(1);
    m_applicationMenuUnderline = underline.get();
    menuItems->addChild(std::move(underline));
    appBar.addChild(std::move(menuItems));

    auto compactMenu = std::make_unique<Button>();
    compactMenu->setVariant(ButtonVariant::Ghost);
    compactMenu->useForegroundHover();
    compactMenu->setControlHeight(toolbarHeight);
    compactMenu->setPadding(5.0F);
    compactMenu->setGlyph("menu-2");
    compactMenu->setTooltip("Open application menu");
    m_compactMenuButton = compactMenu.get();
    compactMenu->setOnClick([this] {
      float x = 0, y = 0;
      Node::absolutePosition(m_compactMenuButton, x, y);
      const bool fromKeyboard = m_wayland.lastInputSource() == WaylandSeat::InputSource::Keyboard;
      openApplicationMenu(x, y + m_compactMenuButton->height(), 0, fromKeyboard);
    });
    appBar.addChild(std::move(compactMenu));

    if (m_showApplicationMenuBar) {
      m_compactMenuButton->setVisible(false);
      m_compactMenuButton->setParticipatesInLayout(false);
    } else {
      m_appMenuItems->setVisible(false);
      m_appMenuItems->setParticipatesInLayout(false);
    }
  }

  void FileMenuController::detachUi() {
    m_menuAnimations.cancel(m_menuUnderlineAnimation);
    m_menuUnderlineAnimation = 0;
    m_appMenuItems = nullptr;
    m_fileMenuButton = nullptr;
    m_applicationMenuButtons.fill(nullptr);
    m_applicationMenuUnderline = nullptr;
    m_compactMenuButton = nullptr;
    m_applicationMenuOpen.reset();
    m_applicationMenuHovered.reset();
  }

  void FileMenuController::closeAll() {
    closeContextMenu();
    m_launcher.closeApplicationPicker();
  }

  void FileMenuController::closeContextMenu() {
    if (m_contextMenuPopup)
      m_contextMenuPopup->close();
  }

  bool FileMenuController::isContextMenuOpen() const {
    return m_contextMenuPopup && m_contextMenuPopup->isOpen();
  }

  bool FileMenuController::hasOpenPopup() const {
    return isContextMenuOpen() || m_launcher.isApplicationPickerOpen();
  }

  bool FileMenuController::handlePointer(const PointerEvent& event) {
    auto* surface =
        m_callbacks.application.mainSurface ? m_callbacks.application.mainSurface() : nullptr;
    const bool modalOpen =
        m_callbacks.application.isModalOpen && m_callbacks.application.isModalOpen();
    if (m_contextMenuPopup
        && m_contextMenuPopup->isOpen()
        && event.type == PointerEvent::Type::Button
        && event.pressed
        && !m_contextMenuPopup->ownsSurface(event.surface)) {
      if (m_applicationMenuOpen
          && !m_applicationMenuCollapsed
          && !modalOpen
          && surface
          && event.surface == surface->wlSurface()
          && event.button == BTN_LEFT) {
        for (std::size_t i = 0; i < m_applicationMenuButtons.size(); ++i) {
          auto* button = m_applicationMenuButtons[i];
          if (i == *m_applicationMenuOpen
              || !button
              || !button->containsScenePoint(
                  static_cast<float>(event.sx),
                  static_cast<float>(event.sy)
              ))
            continue;
          float x = 0.0F;
          float y = 0.0F;
          Node::absolutePosition(button, x, y);
          m_dispatcher.cancelPointerCapture();
          m_lastInputSerial = event.serial;
          if (openApplicationMenu(x, y + button->height(), i))
            return true;
          break;
        }
      }
      m_contextMenuPopup->close();
      m_dispatcher.cancelPointerCapture();
      return true;
    }
    return m_contextMenuPopup
        && m_contextMenuPopup->isOpen()
        && m_contextMenuPopup->onPointerEvent(event);
  }

  bool FileMenuController::handleKeyboard(const KeyboardEvent& event) {
    if (m_launcher.handleKeyboard(event))
      return true;
    if (m_contextMenuPopup && m_contextMenuPopup->isOpen()) {
      m_contextMenuPopup->onKeyboardEvent(event);
      return true;
    }
    return false;
  }

  void FileMenuController::syncResponsiveMenuBar(int surfaceWidth) {
    if (m_appMenuItems && m_compactMenuButton) {
      const bool collapse = !m_showApplicationMenuBar || surfaceWidth < 640;
      if (collapse != m_applicationMenuCollapsed) {
        m_applicationMenuCollapsed = collapse;
        m_appMenuItems->setVisible(!collapse);
        m_appMenuItems->setParticipatesInLayout(!collapse);
        m_compactMenuButton->setVisible(collapse);
        m_compactMenuButton->setParticipatesInLayout(collapse);
        updateApplicationMenuUnderline();
        if (m_callbacks.application.onRequestLayout)
          m_callbacks.application.onRequestLayout();
      }
    }
  }

  void FileMenuController::toggleMenuBarVisibility() {
    m_showApplicationMenuBar = !m_showApplicationMenuBar;
    persistApplicationMenuPreference();
    if (m_callbacks.application.onRequestLayout)
      m_callbacks.application.onRequestLayout();
  }

  void FileMenuController::persistApplicationMenuPreference() {
    if (!m_settings.setShowApplicationMenuBar(m_showApplicationMenuBar)
        && m_callbacks.application.onStatus)
      m_callbacks.application.onStatus("Unable to save menu preference");
  }

  void FileMenuController::updateApplicationMenuUnderline() {
    if (!m_applicationMenuUnderline)
      return;
    std::optional<std::size_t> target;
    if (!m_applicationMenuCollapsed) {
      if (m_applicationMenuOpen)
        target = m_applicationMenuOpen;
      else
        target = m_applicationMenuHovered;
    }

    m_menuAnimations.cancel(m_menuUnderlineAnimation);
    m_menuUnderlineStartX = m_applicationMenuUnderline->x();
    m_menuUnderlineStartWidth = m_applicationMenuUnderline->width();
    const float startOpacity = m_applicationMenuUnderline->opacity();
    float targetX = m_menuUnderlineStartX;
    float targetWidth = m_menuUnderlineStartWidth;
    float targetY = m_applicationMenuUnderline->y();
    if (target && *target < m_applicationMenuButtons.size()) {
      const Button* button = m_applicationMenuButtons[*target];
      if (button && button->label()) {
        targetX = button->x() + button->label()->x();
        targetY = button->y() + button->height() - 2.0F;
        targetWidth = button->label()->width();
      } else {
        target.reset();
      }
    }
    const float targetOpacity = target ? 1.0F : 0.0F;
    m_applicationMenuUnderline->setPosition(m_menuUnderlineStartX, targetY);
    m_menuUnderlineAnimation = m_menuAnimations.animate(
        0.0F,
        1.0F,
        200.0F,
        Easing::EaseOutCubic,
        [this, targetX, targetWidth, startOpacity, targetOpacity](float progress) {
          if (!m_applicationMenuUnderline)
            return;
          m_applicationMenuUnderline->setPosition(
              std::lerp(m_menuUnderlineStartX, targetX, progress),
              m_applicationMenuUnderline->y()
          );
          m_applicationMenuUnderline->setFrameSize(
              std::lerp(m_menuUnderlineStartWidth, targetWidth, progress),
              2.0F
          );
          m_applicationMenuUnderline->setOpacity(std::lerp(startOpacity, targetOpacity, progress));
        },
        {},
        this
    );
  }

  ContextMenuControlEntry FileMenuController::newItemMenu() const {
    const auto& tab = m_tabs.activeTab();
    const auto caps = tab.capabilities();
    const auto selection =
        m_callbacks.files.symlinkSelection ? m_callbacks.files.symlinkSelection() : std::nullopt;
    std::vector<ContextMenuControlEntry> templates;
    const bool canCreate =
        caps.canCreate && !tab.session.browsingTrash() && tab.session.currentDirectoryWritable();
    for (const auto& type : document_templates::bundled()) {
      GList* compatible = g_app_info_get_recommended_for_type(type.mime.c_str());
      ContextMenuControlEntry row{
          .id = type.builtinMenuId,
          .label = type.label,
          .enabled = canCreate,
          .gutterFallbackGlyph = "file-text",
      };
      for (GList* item = compatible; item; item = item->next) {
        row.gutterIconNames = FileLaunchController::applicationIconNames(G_APP_INFO(item->data));
        if (!row.gutterIconNames.empty())
          break;
      }
      g_list_free_full(compatible, g_object_unref);
      templates.push_back(std::move(row));
    }
    // The Administrator helper may read bundled sources. User-controlled
    // template sources are copied only through the ordinary operations backend.
    if (!tab.administratorBrowsing
        && !tab.session.browsingArchive()
        && !tab.session.browsingRecent()) {
      for (auto& type : document_templates::user()) {
        const auto found =
            std::ranges::find(m_userTemplates, type.source, &document_templates::Entry::source);
        const int id =
            menu_id::kFirstUserTemplate + static_cast<int>(found - m_userTemplates.begin());
        if (!menu_id::isUserTemplate(id))
          break;
        if (found == m_userTemplates.end())
          m_userTemplates.push_back(type);
        templates.push_back(
            {.id = id, .label = type.label, .enabled = canCreate, .actionGlyph = "file-text"}
        );
      }
    }
    auto entry = createNewMenuEntry(
        selection ? std::optional(selection->second) : std::nullopt,
        std::move(templates)
    );
    if (tab.administratorBrowsing) {
      const bool allowBasic = caps.canCreateBasic
          && !tab.session.browsingTrash()
          && tab.session.currentDirectoryWritable();
      entry.enabled = allowBasic;
      for (auto& child : entry.submenuEntries)
        child.enabled = child.enabled && allowBasic;
    }
    return entry;
  }

  std::optional<document_templates::Entry> FileMenuController::documentTemplate(int id) const {
    if (menu_id::isUserTemplate(id)) {
      const auto index = static_cast<std::size_t>(id - menu_id::kFirstUserTemplate);
      if (index < m_userTemplates.size()
          && document_templates::isUserTemplate(m_userTemplates[index].source))
        return m_userTemplates[index];
    } else {
      const auto entries = document_templates::bundled();
      const auto found = std::ranges::find(entries, id, &document_templates::Entry::builtinMenuId);
      if (found != entries.end())
        return *found;
    }
    return std::nullopt;
  }

  std::vector<ContextMenuControlEntry> FileMenuController::fileMenuEntries() const {
    const auto& tab = m_tabs.activeTab();
    const auto& session = tab.session;
    const auto caps = tab.capabilities();
    const auto selectedPath = m_tabs.activeTab().selectedPath();
    const auto& selectedPaths = m_tabs.activeTab().selectedPaths();
    const auto selectedEntry = selectedPath
        ? std::ranges::find(session.entries(), *selectedPath, &FileEntry::absPath)
        : session.entries().end();
    const bool selectedDirectory = selectedEntry != session.entries().end() && selectedEntry->isDir;
    const bool canOpenSelection = selectedEntry != session.entries().end();
    bool selectedDirectorySaved = false;
    if (selectedDirectory)
      selectedDirectorySaved = m_places.isPersonalPlaceSaved(selectedEntry->absPath);
    std::vector<ContextMenuControlEntry> entries{
        {.id = menu_id::kNewTab,
         .label = "New Tab",
         .actionIconNames = {"tab-new-symbolic", "tab-new"},
         .actionGlyph = "plus"},
        {.id = menu_id::kFileNewWindow,
         .label = "New Window",
         .enabled = !session.browsingTrash(),
         .actionIconNames = {"window-new-symbolic", "window-new"},
         .actionGlyph = "app-window"},
        newItemMenu(),
        {.separator = true},
        {.id = menu_id::kFileOpen,
         .label = "Open",
         .enabled = canOpenSelection,
         .actionIconNames = {"folder-open-symbolic", "folder-open"},
         .actionGlyph = "folder-open"},
        {.id = menu_id::kFileOpenInNewTab,
         .label = "Open in New Tab",
         .enabled = !session.browsingTrash() && selectedDirectory,
         .actionIconNames = {"tab-new-symbolic", "tab-new"},
         .actionGlyph = "plus"},
        {.id = menu_id::kFileOpenWith,
         .label = "Open With…",
         .enabled = caps.canLaunchApps
             && !session.browsingTrash()
             && selectedPaths.size() == 1
             && canOpenSelection
             && !selectedEntry->isDir},
        {.id = menu_id::kFileOpenNewWindow,
         .label = "Open in New Window",
         .enabled = !session.browsingTrash() && !session.browsingArchive() && selectedDirectory,
         .actionIconNames = {"window-new-symbolic", "window-new"},
         .actionGlyph = "app-window"},
        {.separator = true},
        {.id = menu_id::kFilePinToPlaces,
         .label = "Add to Places",
         .enabled = caps.canPinToPlaces
             && !session.browsingTrash()
             && selectedDirectory
             && !selectedDirectorySaved,
         .actionIconNames = {"bookmark-new-symbolic", "bookmark-new"},
         .actionGlyph = "bookmark-plus"},
        {.separator = true},
        {.id = menu_id::kFileProperties,
         .label = "Properties",
         .enabled = caps.canOpenProperties
             && !session.browsingTrash()
             && !selectedPaths.empty()
             && selectedEntry != session.entries().end(),
         .actionIconNames = {"document-properties-symbolic", "document-properties"},
         .actionGlyph = "file-info"},
        {.separator = true},
        {.id = menu_id::kReopenClosedTab,
         .label = "Reopen Closed Tab",
         .enabled = m_tabs.canReopenClosedTab()},
        {.id = menu_id::kCloseTab, .label = "Close Tab"},
        {.id = menu_id::kQuit, .label = "Quit"},
    };
    if (selectedPath
        && selectedPaths.size() == 1
        && tab.hasActiveAdminSession()
        && m_protectedFiles.hasEdit(tab.id, *selectedPath)) {
      const auto properties =
          std::ranges::find(entries, menu_id::kFileProperties, &ContextMenuControlEntry::id);
      entries.insert(
          std::next(properties),
          {.id = menu_id::kSaveProtectedChanges, .label = "Save Changes Back"}
      );
    }
    for (auto& entry : entries)
      if (entry.id == menu_id::kCreateNewSubmenu)
        entry.enabled = (caps.canCreate || caps.canCreateBasic)
            && !session.browsingTrash()
            && session.currentDirectoryWritable();
    return entries;
  }

  std::vector<ContextMenuControlEntry> FileMenuController::editMenuEntries() const {
    const auto& tab = m_tabs.activeTab();
    const auto& session = tab.session;
    const auto caps = tab.capabilities();
    const auto& selectedPaths = m_tabs.activeTab().selectedPaths();
    const bool hasSelection = !session.loading() && !selectedPaths.empty();
    const bool oneItem = hasSelection && selectedPaths.size() == 1;
    const bool canSelect =
        m_callbacks.files.canChangeSelection && m_callbacks.files.canChangeSelection();
    const bool canMutate =
        caps.canMutate && !m_places.hasActiveDeviceOperations() && !m_operations.replaying();

    const bool canRename =
        caps.canRename && !m_places.hasActiveDeviceOperations() && !m_operations.replaying();
    const bool modalOpen =
        m_callbacks.application.isModalOpen && m_callbacks.application.isModalOpen();
    const bool renaming =
        m_callbacks.application.isRenaming && m_callbacks.application.isRenaming();
    const std::size_t pendingClipboard = m_clipboard.pendingClipboardReads();
    const bool canReplay = caps.canUndo
        && !m_places.hasActiveDeviceOperations()
        && !m_operations.replaying()
        && !modalOpen
        && !renaming
        && !m_transfer.busy()
        && pendingClipboard == 0;
    const bool local = !session.browsingTrash();
    const bool canCreate =
        caps.canCreate && local && canMutate && session.currentDirectoryWritable();
    std::vector<ContextMenuControlEntry> entries{
        {.id = menu_id::kUndo,
         .label = m_operations.undoLabel(),
         .enabled = canReplay && m_operations.canUndo(),
         .actionGlyph = "arrow-back-up"},
        {.id = menu_id::kRedo,
         .label = m_operations.redoLabel(),
         .enabled = canReplay && m_operations.canRedo(),
         .actionGlyph = "arrow-forward-up"},
        {.separator = true},
        {.id = menu_id::kCut,
         .label = "Cut",
         .enabled = caps.canMutate
             && caps.canCopyItems
             && local
             && hasSelection
             && !m_places.hasActiveDeviceOperations(),
         .actionGlyph = "scissors"},
        {.id = menu_id::kCopy,
         .label = "Copy",
         .enabled =
             caps.canCopyItems && local && hasSelection && !m_places.hasActiveDeviceOperations(),
         .actionGlyph = "copy"},
        {.id = menu_id::kPaste,
         .label = "Paste",
         .enabled = local && canMutate,
         .actionGlyph = "U+EA6F"},
        {.id = menu_id::kCopyLocation,
         .label = "Copy Location",
         .enabled = caps.canCopyItems && local && oneItem,
         .actionGlyph = "link"},
        {.separator = true},
        {.id = menu_id::kSelectAll,
         .label = "Select All",
         .enabled = canSelect && selectedPaths.size() < session.entries().size()},
        {.id = menu_id::kDeselectAll,
         .label = "Deselect All",
         .enabled = canSelect && hasSelection},
        {.id = menu_id::kInvertSelection,
         .label = "Invert Selection",
         .enabled = canSelect && !session.entries().empty()},
        {.separator = true},
    };
    if (session.browsingTrash()) {
      const bool restoring = canMutate
          && hasSelection
          && std::ranges::none_of(m_operations.operations(), [](const auto& operation) {
                               return operation.kind == FileOperationManager::Kind::EmptyWastebin
                                   && !operation.finished;
                             });
      entries.push_back({.id = menu_id::kRestore, .label = "Restore", .enabled = restoring});
      entries.push_back({.id = menu_id::kRestoreTo, .label = "Restore to…", .enabled = restoring});
      const auto paths = tab.selectedPathsOrdered();
      if (!paths.empty() && std::ranges::all_of(paths, [&](const auto& path) {
            const auto item = session.trashUris().find(path);
            return item != session.trashUris().end() && item->second.starts_with("smb://");
          }))
        entries.push_back(
            {.id = menu_id::kDeletePermanently, .label = "Delete Permanently", .enabled = restoring}
        );
      entries.push_back({.separator = true});
      entries.push_back(
          {.id = menu_id::kPreferences, .label = "Settings…", .actionGlyph = "settings"}
      );
      return entries;
    }
    entries.insert(
        entries.end(),
        {
            {.id = menu_id::kDuplicate,
             .label = "Duplicate",
             .enabled = canCreate && hasSelection,
             .actionGlyph = "copy"},
            {.id = menu_id::kRename,
             .label = "Rename",
             .enabled = canRename && hasSelection,
             .actionGlyph = "pencil"},
            {.id = menu_id::kTrash,
             .label = "Move to Wastebin",
             .enabled = caps.canTrash && canMutate && hasSelection,
             .actionGlyph = "trash"},
            {.id = menu_id::kDeletePermanently,
             .label = "Delete Permanently",
             .enabled = canMutate && hasSelection},
            {.separator = true},
        }
    );
    if (const auto selection = (canCreate && m_callbacks.files.symlinkSelection)
            ? m_callbacks.files.symlinkSelection()
            : std::nullopt) {
      entries.push_back(
          {.id = menu_id::kSelectionSymlink,
           .label = selection->second ? "Symlink to Folder" : "Symlink to File",
           .actionGlyph = "link"}
      );
    }
    entries.push_back(
        {.id = menu_id::kManualSymlink,
         .label = "Symlink…",
         .enabled = canCreate,
         .actionGlyph = "link"}
    );
    entries.push_back({.separator = true});
    entries.push_back(
        {.id = menu_id::kPreferences, .label = "Settings…", .actionGlyph = "settings"}
    );
    return entries;
  }

  std::vector<ContextMenuControlEntry> FileMenuController::splitViewMenuEntries() const {
    const auto activeId = m_tabs.activeTabId();
    const bool canSplit = m_tabs.canSplit(activeId);
    const bool isSplit = m_tabs.isSplit(activeId);
    return {
        {.id = menu_id::kSplitLeft,
         .label = "Split Left",
         .enabled = canSplit,
         .actionGlyph = "layout-sidebar"},
        {.id = menu_id::kSplitRight,
         .label = "Split Right",
         .enabled = canSplit,
         .actionGlyph = "layout-sidebar-right"},
        {.id = menu_id::kSplitUp,
         .label = "Split Up",
         .enabled = canSplit,
         .actionGlyph = "layout-navbar"},
        {.id = menu_id::kSplitDown,
         .label = "Split Down",
         .enabled = canSplit,
         .actionGlyph = "layout-bottombar"},
        {.separator = true},
        {.id = menu_id::kFocusNextPane, .label = "Focus Next Pane", .enabled = isSplit},
        {.id = menu_id::kCloseSplitPane,
         .label = "Close Split Pane",
         .enabled = isSplit,
         .actionGlyph = "x"},
    };
  }

  bool FileMenuController::canZoom(int command) const {
    const bool renaming =
        m_callbacks.application.isRenaming && m_callbacks.application.isRenaming();
    if (renaming)
      return false;
    const float scale = listHeader().viewScale();
    switch (command) {
    case menu_id::kZoomIn:
      return scale < view_zoom::kMaxScale;
    case menu_id::kZoomOut:
      return scale > view_zoom::kMinScale;
    case menu_id::kResetZoom:
      return scale != view_zoom::kDefaultScale;
    default:
      return false;
    }
  }

  std::vector<ContextMenuControlEntry> FileMenuController::viewMenuEntries() const {
    const auto& session = m_tabs.activeTab().session;
    const auto mode = listHeader().mode();
    const auto previewMode = m_settings.previewMode();
    const auto thumbnailPolicy = m_settings.thumbnailPolicy();
    std::vector<ContextMenuControlEntry> entries{
        {.id = menu_id::kListView,
         .label = "List View",
         .radio = true,
         .toggleState = mode == BrowseViewMode::List ? 1 : 0,
         .actionGlyph = "layout-list"},
        {.id = menu_id::kGridView,
         .label = "Grid View",
         .radio = true,
         .toggleState = mode == BrowseViewMode::Grid ? 1 : 0,
         .actionGlyph = "layout-grid"},
    };
    if (!session.search().active()) {
      entries.push_back(
          {.id = menu_id::kColumnView,
           .label = "Column View",
           .radio = true,
           .toggleState = mode == BrowseViewMode::Column ? 1 : 0,
           .actionGlyph = "columns-3"}
      );
    }
    if (mode == BrowseViewMode::List) {
      entries.push_back(
          {.id = menu_id::kShowColumns,
           .label = "Show Columns",
           .hasSubmenu = true,
           .submenuEntries = columnVisibilityEntries(),
           .actionGlyph = "columns-3"}
      );
    }
    if (!session.search().active() && !m_tabs.activeTab().viewDirectory().empty()) {
      entries.push_back({.separator = true});
      entries.push_back(
          {.id = menu_id::kSaveFolderView,
           .label = "Save Folder View",
           .actionGlyph = "device-floppy"}
      );
      entries.push_back(
          {.id = menu_id::kResetFolderView, .label = "Reset Folder View", .actionGlyph = "restore"}
      );
    }
    entries.insert(
        entries.end(),
        {
            {.separator = true},
            filemanager::fileSortByMenuEntry(
                listHeader().sortField(),
                listHeader().sortOrder(),
                session.foldersFirst(),
                session.hiddenLast(),
                listHeader().searchView()
            ),
            {.id = menu_id::kShowHidden,
             .label = "Show Hidden Files",
             .checkmark = true,
             .toggleState = session.displayedHiddenItems() ? 1 : 0},
            {.separator = true},
            {.id = menu_id::kPreviewMode,
             .label = "Preview Pane",
             .enabled = !session.browsingArchive(),
             .hasSubmenu = true,
             .submenuEntries =
                 {
                     {.id = menu_id::kPreviewFull,
                      .label = "Full Preview",
                      .radio = true,
                      .toggleState = previewMode == PreviewMode::Full ? 1 : 0},
                     {.id = menu_id::kPreviewInformation,
                      .label = "Information Only",
                      .radio = true,
                      .toggleState = previewMode == PreviewMode::Information ? 1 : 0},
                     {.id = menu_id::kPreviewHidden,
                      .label = "Hidden",
                      .radio = true,
                      .toggleState = previewMode == PreviewMode::Hidden ? 1 : 0},
                 }},
            {.id = menu_id::kThumbnailSettings,
             .label = "Thumbnails",
             .hasSubmenu = true,
             .submenuEntries =
                 {
                     {.id = menu_id::kThumbnailsNever,
                      .label = "Never",
                      .radio = true,
                      .toggleState = thumbnailPolicy == ThumbnailPolicy::Never ? 1 : 0},
                     {.id = menu_id::kThumbnailsLocal,
                      .label = "Local Locations",
                      .radio = true,
                      .toggleState = thumbnailPolicy == ThumbnailPolicy::Local ? 1 : 0},
                     {.id = menu_id::kThumbnailsAll,
                      .label = "All Locations",
                      .radio = true,
                      .toggleState = thumbnailPolicy == ThumbnailPolicy::All ? 1 : 0},
                 }},
            {.separator = true},
            {.id = menu_id::kZoomIn,
             .label = "Zoom In",
             .enabled = canZoom(menu_id::kZoomIn),
             .actionGlyph = "zoom-in"},
            {.id = menu_id::kZoomOut,
             .label = "Zoom Out",
             .enabled = canZoom(menu_id::kZoomOut),
             .actionGlyph = "zoom-out"},
            {.id = menu_id::kResetZoom,
             .label = "Reset Zoom",
             .enabled = canZoom(menu_id::kResetZoom),
             .actionGlyph = "zoom-reset"},
            {.separator = true},
            {.id = menu_id::kRefresh, .label = "Refresh", .actionGlyph = "refresh"},
            {.id = menu_id::kAlwaysShowTabBar,
             .label = "Always Show Tab Bar",
             .checkmark = true,
             .toggleState = (m_callbacks.navigation.alwaysShowTabBar
                             && m_callbacks.navigation.alwaysShowTabBar())
                 ? 1
                 : 0},
            {.id = menu_id::kOpenTabsInBackground,
             .label = "Open New Tabs in Background",
             .checkmark = true,
             .toggleState = (m_callbacks.navigation.openTabsInBackground
                             && m_callbacks.navigation.openTabsInBackground())
                 ? 1
                 : 0},
            {.id = menu_id::kShowMenuBar,
             .label = "Show Menu Bar",
             .checkmark = true,
             .toggleState = m_showApplicationMenuBar ? 1 : 0},
            {.separator = true},
            {.id = menu_id::kSplitViewMenu,
             .label = "Split View",
             .hasSubmenu = true,
             .submenuEntries = splitViewMenuEntries(),
             .actionGlyph = "layout-columns"},
        }
    );
    return entries;
  }

  std::vector<ContextMenuControlEntry> FileMenuController::archiveMenuEntries() const {
    using namespace menu_id;
    if (m_operations.replaying() || m_places.hasActiveDeviceOperations())
      return {};
    if (m_tabs.activeTab().session.browsingArchive()) {
      return {
          {.id = kExtractSelected,
           .label = "Extract Selected…",
           .enabled = m_tabs.activeTab().session.archiveCatalogue()
               && !m_tabs.activeTab().selectedPaths().empty(),
           .actionGlyph = "file-zip"}
      };
    }
    const auto paths = m_tabs.activeTab().selectedPathsOrdered();
    const auto selection = archiveSelection(m_tabs.activeTab(), paths);
    std::vector<ContextMenuControlEntry> entries;
    if (selection.canCompress) {
      const auto quick = [&](int id, std::string_view suffix) {
        return ContextMenuControlEntry{
            .id = id,
            .label = "Compress to \""
                + sanitizeFilenameForDisplay(selection.baseName)
                + std::string(suffix)
                + "\"",
            .enabled = selection.canWriteHere
        };
      };
      std::vector<ContextMenuControlEntry> children;
      if (selection.canTarGzip)
        children.push_back(quick(kCompressTarGzip, ".tar.gz"));
      if (selection.canZip)
        children.push_back(quick(kCompressZip, ".zip"));
      children.push_back({.id = kCompressTo, .label = "Compress To…"});
      entries.push_back(
          {.id = kArchiveCompress,
           .label = "Compress",
           .hasSubmenu = true,
           .submenuEntries = std::move(children),
           .actionGlyph = "file-zip",
           .attachSubmenuContent = true}
      );
    }
    if (selection.canExtract) {
      std::vector<ContextMenuControlEntry> children{
          {.id = kExtractHere, .label = "Extract Here", .enabled = selection.canWriteHere},
          {.id = kExtractFolder, .label = "Extract to Folder", .enabled = selection.canWriteHere},
          {.id = kExtractTo, .label = "Extract To…"},
      };
      entries.push_back({
          .id = kArchiveExtract,
          .label = "Extract",
          .hasSubmenu = true,
          .submenuEntries = std::move(children),
          .actionGlyph = "folder-open",
          .attachSubmenuContent = true,
      });
    }
    return entries;
  }

  void FileMenuController::appendCustomActions(
      std::vector<ContextMenuControlEntry>& entries,
      custom_actions::Placement placement
  ) {
    const bool tools = placement == custom_actions::Placement::Tools;
    const auto& tab = m_tabs.activeTab();
    const auto& session = tab.session;
    auto& menu = m_customActionMenus[tools];
    menu = {};
    if (session.browsingTrash()
        || session.browsingArchive()
        || session.browsingRecent()
        || !session.path().is_absolute())
      return;
    menu.tab = tab.id;
    menu.navigation = session.navigationGeneration();
    menu.selection = tab.selectedPathsOrdered();
    for (auto& action : m_settings.customActions()) {
      if (!custom_actions::eligible(action, placement, menu.selection))
        continue;
      const auto found = std::ranges::find(m_customActionIds, action.id);
      const auto index = static_cast<int>(found - m_customActionIds.begin());
      if (index >= menu_id::kEndCustomActions - menu_id::kFirstToolsCustomAction)
        break;
      if (found == m_customActionIds.end())
        m_customActionIds.push_back(action.id);
      const int id =
          (tools ? menu_id::kFirstToolsCustomAction : menu_id::kFirstContextCustomAction) + index;
      if (menu.actions.empty())
        entries.push_back({.separator = true});
      ContextMenuControlEntry row{
          .id = id,
          .label = action.name,
          .gutterFallbackGlyph = "terminal-2"
      };
      if (!action.icon.empty())
        row.gutterIconNames.push_back(action.icon);
      entries.push_back(std::move(row));
      menu.actions.emplace(id, std::move(action));
    }
  }

  bool FileMenuController::dispatchCustomAction(int id) {
    if (id < menu_id::kFirstContextCustomAction || id >= menu_id::kEndCustomActions)
      return false;
    const bool tools = id >= menu_id::kFirstToolsCustomAction;
    const auto& menu = m_customActionMenus[tools];
    const auto& tab = m_tabs.activeTab();
    const auto found = menu.actions.find(id);
    const auto current =
        found == menu.actions.end() ? std::nullopt : m_settings.customAction(found->second.id);
    std::string error = "This custom action is no longer available for the selection.";
    if (current
        && *current == found->second
        && tab.id == menu.tab
        && tab.session.navigationGeneration() == menu.navigation
        && tab.selectedPathsOrdered() == menu.selection
        && !tab.session.browsingArchive()
        && !tab.session.browsingTrash()
        && !tab.session.browsingRecent()) {
      error = custom_actions::execute(
          *current,
          tools ? custom_actions::Placement::Tools : custom_actions::Placement::Context,
          menu.selection,
          tab.session.path()
      );
    }
    if (!error.empty() && m_callbacks.application.onStatus)
      m_callbacks.application.onStatus(std::move(error));
    return true;
  }

  std::vector<ContextMenuControlEntry> FileMenuController::toolsMenuEntries() {
    const auto& tab = m_tabs.activeTab();
    std::vector<ContextMenuControlEntry> rows = m_launcher.externalToolMenuRows();
    for (const auto& action : m_settings.shortcutActions()) {
      if (action.route != shortcuts::Route::ExternalTool)
        continue;
      const auto index = static_cast<std::size_t>(action.command);
      if (index >= rows.size() || !rows[index].activateMainSection)
        continue;
      const auto& keys = shortcuts::effective(action, m_settings.shortcutOverrides());
      const auto& first = keys[0] ? keys[0] : keys[1];
      if (first)
        rows[index].shortcut = keyChordDisplayLabel(*first);
    }
#ifdef NYTHERA_FILES_ARCHIVES
    auto archiveEntries = archiveMenuEntries();
    rows.push_back({.separator = true});
    rows.insert(
        rows.end(),
        std::make_move_iterator(archiveEntries.begin()),
        std::make_move_iterator(archiveEntries.end())
    );
    rows.push_back(
        {.id = menu_id::kAvoidRedundantExtractionFolders,
         .label = "Avoid redundant extraction folders",
         .toggleState = m_settings.avoidRedundantExtractionFolders() ? 1 : 0}
    );
#endif
    if (!rows.empty())
      rows.push_back({.separator = true});
    rows.push_back(
        {.id = menu_id::kSelectByPattern,
         .label = "Select by Pattern",
         .enabled = tab.canSelectByPattern()}
    );
    rows.push_back({.separator = true});
    rows.push_back(
        m_callbacks.files.checksumMenuEntry ? m_callbacks.files.checksumMenuEntry()
                                            : ChecksumDialogController::menuEntry(false)
    );
    rows.push_back({.separator = true});
    rows.push_back({
        .id = menu_id::kActAsAdministrator,
        .label = "Act as Administrator",
        .enabled = m_settings.adminModeEnabled()
            && !tab.session.browsingArchive()
            && !tab.session.browsingTrash()
            && !tab.hasActiveAdminSession()
            && !tab.adminSession.isAuthenticating(),
        .actionIconNames = {"security-high-symbolic", "dialog-password-symbolic"},
        .actionGlyph = "shield",
    });
    appendCustomActions(rows, custom_actions::Placement::Tools);
    return rows;
  }

  std::vector<ContextMenuControlEntry> FileMenuController::helpMenuEntries() const {
    return HelpDialogController::menuEntries();
  }

  std::optional<std::vector<ContextMenuControlEntry>>
  FileMenuController::applicationMenuEntries(std::size_t menuIndex) {
    std::vector<ContextMenuControlEntry> entries;
    switch (menuIndex) {
    case 0:
      entries = fileMenuEntries();
      break;
    case 1:
      entries = editMenuEntries();
      break;
    case 2:
      entries = viewMenuEntries();
      break;
    case menu_id::kToolsMenuIndex:
      entries = toolsMenuEntries();
      break;
    case menu_id::kHelpMenuIndex:
      entries = helpMenuEntries();
      break;
    default:
      return std::nullopt;
    }
    if (m_applicationMenuCollapsed && menuIndex == 0) {
      entries.insert(
          entries.end(),
          {
              {.separator = true},
              {.id = menu_id::kCompactEditMenu,
               .label = "Edit",
               .hasSubmenu = true,
               .submenuEntries = editMenuEntries(),
               .attachSubmenuContent = true},
              {.id = menu_id::kCompactViewMenu,
               .label = "View",
               .hasSubmenu = true,
               .submenuEntries = viewMenuEntries(),
               .attachSubmenuContent = true},
              {.id = menu_id::kCompactToolsMenu,
               .label = "Tools",
               .hasSubmenu = true,
               .submenuEntries = toolsMenuEntries(),
               .attachSubmenuContent = true},
              {.id = menu_id::kCompactHelpMenu,
               .label = "Help",
               .hasSubmenu = true,
               .submenuEntries = helpMenuEntries(),
               .attachSubmenuContent = true},
              {.separator = true},
              {.id = menu_id::kPreferences, .label = "Settings…", .actionGlyph = "settings"},
          }
      );
    }
    applyShortcutLabels(entries);
    return entries;
  }

  bool FileMenuController::openApplicationMenuFromKeyboard(std::size_t menuIndex) {
    if (m_applicationMenuCollapsed || !m_showApplicationMenuBar) {
      if (menuIndex != 0 || m_compactMenuButton == nullptr) {
        return false;
      }
      float x = 0.0F;
      float y = 0.0F;
      Node::absolutePosition(m_compactMenuButton, x, y);
      return openApplicationMenu(x, y + m_compactMenuButton->height(), 0, true);
    }
    if (menuIndex >= m_applicationMenuButtons.size()
        || m_applicationMenuButtons[menuIndex] == nullptr) {
      return false;
    }
    const auto* button = m_applicationMenuButtons[menuIndex];
    float x = 0.0F;
    float y = 0.0F;
    Node::absolutePosition(button, x, y);
    return openApplicationMenu(x, y + button->height(), menuIndex, true);
  }

  bool FileMenuController::openApplicationMenu(
      float x,
      float y,
      std::size_t menuIndex,
      bool highlightOnOpen
  ) {
    auto* surface =
        m_callbacks.application.mainSurface ? m_callbacks.application.mainSurface() : nullptr;
    if (!m_contextMenuPopup || !surface)
      return false;
    auto entries = applicationMenuEntries(menuIndex);
    if (!entries)
      return false;
    m_contextMenuTarget.reset();
    auto* const output = m_wayland.outputForSurface(surface->wlSurface());
    m_dispatcher.pointerLeave();
    TooltipManager::instance().forceDestroy();
    m_contextMenuPopup->setHighlightOnOpen(highlightOnOpen);
    if (!m_applicationMenuCollapsed
        && m_showApplicationMenuBar
        && menuIndex <= menu_id::kHelpMenuIndex) {
      m_contextMenuPopup->setOnBoundaryHorizontalMove([this, menuIndex](int delta) {
        constexpr std::size_t kMenuCount = menu_id::kHelpMenuIndex + 1;
        const std::size_t nextIndex =
            (menuIndex + kMenuCount + (delta >= 0 ? 1U : kMenuCount - 1U)) % kMenuCount;
        openApplicationMenuFromKeyboard(nextIndex);
      });
    } else {
      m_contextMenuPopup->setOnBoundaryHorizontalMove({});
    }
    m_contextMenuPopup->open(
        ContextMenuPopupRequest{
            .entries = std::move(*entries),
            .minMenuWidth = 240.0F,
            .anchor =
                PopupAnchorRect{static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), 1, 1},
            .parent =
                PopupSurfaceParent{
                    .xdgSurface = surface->xdgSurface(),
                    .output = output,
                    .wlSurface = surface->wlSurface()
                },
            .inputSerial = m_lastInputSerial
        }
    );
    if (m_contextMenuPopup->isOpen())
      m_applicationMenuOpen = menuIndex;
    updateApplicationMenuUnderline();
    return m_contextMenuPopup->isOpen();
  }

  void
  FileMenuController::openContextMenu(std::size_t index, float x, float y, bool highlightOnOpen) {
    const auto& tab = m_tabs.activeTab();
    const auto& session = tab.session;
    auto* surface =
        m_callbacks.application.mainSurface ? m_callbacks.application.mainSurface() : nullptr;
    if (index >= session.entries().size() || !m_contextMenuPopup || !surface)
      return;
    m_contextMenuTarget = session.entries()[index].absPath;
    m_launcher.clearOpenWithApplications();
    const std::string path = session.entries()[index].absPath.string();
    if (!m_tabs.activeTab().selectedPaths().contains(path))
      m_selection.selectSingleForContextMenu(index);

    auto entries = itemContextMenuEntries(index);
    applyShortcutLabels(entries);
    if (entries.empty()) {
      closeContextMenu();
      return;
    }
    if (session.browsingArchive()) {
      openMainContextMenu(
          {.entries = std::move(entries),
           .anchor = {static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), 1, 1}},
          highlightOnOpen,
          true
      );
      return;
    }
    auto* output = m_wayland.lastPointerOutput();
    if (!output)
      output = m_wayland.outputForSurface(surface->wlSurface());
    m_dispatcher.pointerLeave();
    TooltipManager::instance().forceDestroy();
    m_contextMenuPopup->setOnBoundaryHorizontalMove({});
    m_contextMenuPopup->setHighlightOnOpen(highlightOnOpen);
    m_contextMenuPopup->open(
        ContextMenuPopupRequest{
            .entries = std::move(entries),
            .anchor =
                PopupAnchorRect{static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), 1, 1},
            .parent =
                PopupSurfaceParent{
                    .xdgSurface = surface->xdgSurface(),
                    .output = output,
                    .wlSurface = surface->wlSurface()
                },
            .inputSerial = m_lastInputSerial,
            .fitAvailableHeight = !session.browsingTrash(),
        }
    );
  }

  std::vector<ContextMenuControlEntry>
  FileMenuController::itemContextMenuEntries(std::size_t index, bool applyLayout) {
    const auto& tab = m_tabs.activeTab();
    const auto& session = tab.session;
    const auto caps = tab.capabilities();
    const bool targetIsDir = session.entries()[index].isDir;
    const std::string path = session.entries()[index].absPath.string();
    const auto layout = m_settings.contextMenuLayout(
        targetIsDir ? context_menus::Menu::Folder : context_menus::Menu::File
    );
    const bool canSplit = m_tabs.canSplit(tab.id);
    const auto makeOpenInSplitSubmenu = [canSplit] -> ContextMenuControlEntry {
      return {
          .id = menu_id::kOpenInSplitSubmenu,
          .label = "Open in Split",
          .enabled = canSplit,
          .hasSubmenu = true,
          .submenuEntries =
              {
                  {.id = menu_id::kOpenInSplitLeft,
                   .label = "Split Left",
                   .enabled = canSplit,
                   .actionGlyph = "layout-sidebar"},
                  {.id = menu_id::kOpenInSplitRight,
                   .label = "Split Right",
                   .enabled = canSplit,
                   .actionGlyph = "layout-sidebar-right"},
                  {.id = menu_id::kOpenInSplitUp,
                   .label = "Split Up",
                   .enabled = canSplit,
                   .actionGlyph = "layout-navbar"},
                  {.id = menu_id::kOpenInSplitDown,
                   .label = "Split Down",
                   .enabled = canSplit,
                   .actionGlyph = "layout-bottombar"},
              },
          .actionGlyph = "layout-columns",
      };
    };
    if (session.browsingArchive()) {
      const auto& selected = session.entries()[index];
      std::vector<ContextMenuControlEntry> entries{
          {.id = menu_id::kOpen,
           .label = "Open",
           .enabled = !selected.isSymlink,
           .actionGlyph = "folder-open"},
      };
      if (selected.isDir && !selected.isSymlink)
        entries.push_back(makeOpenInSplitSubmenu());
      entries.push_back(
          {.id = menu_id::kOpenArchiveMemberWith,
           .label = "Open With…",
           .enabled = !selected.isDir && !selected.isSymlink}
      );
      entries.push_back({.id = menu_id::kCopy, .label = "Copy", .actionGlyph = "copy"});
      entries.push_back(
          {.id = menu_id::kExtractSelected, .label = "Extract Selected…", .actionGlyph = "archive"}
      );
      entries.push_back(
          {.id = menu_id::kProperties, .label = "Properties", .actionGlyph = "file-info"}
      );
      if (applyLayout)
        context_menus::apply(entries, layout);
      return entries;
    }
    const bool canOpenTarget = true;
    std::vector<ContextMenuControlEntry> entries{
        {.id = menu_id::kOpen,
         .label = "Open",
         .enabled = canOpenTarget,
         .actionIconNames = {"folder-open-symbolic", "folder-open"},
         .actionGlyph = "folder-open"},
        {.id = menu_id::kCopy,
         .label = "Copy",
         .enabled = caps.canCopyItems,
         .actionIconNames = {"edit-copy-symbolic", "edit-copy"},
         .actionGlyph = "copy"},
        {.id = menu_id::kCut,
         .label = "Cut",
         .enabled = caps.canMutate && caps.canCopyItems,
         .actionIconNames = {"edit-cut-symbolic", "edit-cut"},
         .actionGlyph = "scissors"},
        {.id = menu_id::kPaste,
         .label = "Paste",
         .enabled = caps.canMutate,
         .actionIconNames = {"edit-paste-symbolic", "edit-paste"},
         .actionGlyph = "U+EA6F"},
        {.id = menu_id::kRename,
         .label = "Rename",
         .enabled = caps.canRename,
         .actionIconNames = {"document-edit-symbolic", "document-edit"},
         .actionGlyph = "pencil"},
        {.id = menu_id::kTrash,
         .label = "Move to Trash",
         .enabled = caps.canTrash && caps.canMutate,
         .actionIconNames = {"user-trash-symbolic", "user-trash"},
         .actionGlyph = "trash"},
        {.id = menu_id::kDeletePermanently,
         .label = "Delete permanently",
         .enabled = caps.canMutate}
    };
    if (session.browsingTrash()) {
      entries = {
          {.id = menu_id::kOpen,
           .label = "Open",
           .actionIconNames = {"folder-open-symbolic", "folder-open"},
           .actionGlyph = "folder-open"},
          {.id = menu_id::kRestore, .label = "Restore"},
          {.id = menu_id::kRestoreTo, .label = "Restore to…"},
      };
      const auto item = session.trashUris().find(session.entries()[index].absPath.native());
      if (item != session.trashUris().end() && item->second.starts_with("smb://"))
        entries.push_back({.id = menu_id::kDeletePermanently, .label = "Delete permanently"});
    } else {
      if (!targetIsDir && caps.canLaunchApps && canOpenTarget) {
        m_launcher.appendOpenWithEntries(session.entries()[index], entries);
        if (canBrowseArchive(tab, session.entries()[index])) {
          entries.front() = {.id = menu_id::kOpen, .label = "Open", .actionGlyph = "folder-open"};
          entries.insert(
              entries.begin() + 1,
              {.id = menu_id::kBrowseArchive,
               .label = "Browse Archive in Files",
               .actionGlyph = "archive"}
          );
        }
      } else if (!targetIsDir) {
        entries.insert(
            entries.begin() + 1,
            ContextMenuControlEntry{
                .id = menu_id::kOpenWithSubmenu,
                .label = "Open With",
                .enabled = false,
                .hasSubmenu = true
            }
        );
      }
      if (session.entries()[index].isSymlink) {
        entries.push_back(
            {.id = kGoToLinkTargetMenuId,
             .label = "Go to Link Target",
             .enabled = resolveLinkTarget(session.entries()[index].absPath).has_value(),
             .actionGlyph = "link"}
        );
      }
      if (targetIsDir)
        entries.push_back(
            {.id = menu_id::kOpenFolderInNewTab,
             .label = "Open in New Tab",
             .actionIconNames = {"tab-new-symbolic", "tab-new"},
             .actionGlyph = "plus"}
        );
      if (targetIsDir || canBrowseArchive(tab, session.entries()[index]))
        entries.push_back(makeOpenInSplitSubmenu());
      if (targetIsDir)
        entries.push_back(
            {.id = menu_id::kOpenFolderNewWindow,
             .label = "Open in New Window",
             .actionIconNames = {"window-new-symbolic", "window-new"},
             .actionGlyph = "app-window"}
        );
      if (targetIsDir)
        entries.push_back(
            {.id = menu_id::kOpenFolderAsAdministrator,
             .label = "Open as Administrator",
             .enabled = m_settings.adminModeEnabled()
                 && !tab.hasActiveAdminSession()
                 && !tab.adminSession.isAuthenticating(),
             .actionIconNames = {"security-high-symbolic", "dialog-password-symbolic"},
             .actionGlyph = "shield"}
        );
      if (targetIsDir)
        entries.push_back(
            {.id = menu_id::kPinTargetToPlaces,
             .label = "Add to Places",
             .enabled = caps.canPinToPlaces,
             .actionIconNames = {"bookmark-new-symbolic", "bookmark-new"},
             .actionGlyph = "bookmark-plus"}
        );
      entries.push_back(
          {.id = menu_id::kCopyLocation,
           .label = "Copy Location",
           .enabled = caps.canCopyItems,
           .actionIconNames = {"insert-link-symbolic", "insert-link"},
           .actionGlyph = "link"}
      );
      if (m_tabs.activeTab().selectedPaths().size() == 1
          && caps.canGenerateThumbnails
          && std::filesystem::path(path).is_absolute())
        entries.push_back({.id = kQuickLookMenuId, .label = "Quick Look", .actionGlyph = "eye"});
      if (!m_tabs.activeTab().selectedPaths().empty())
        entries.push_back(
            {.id = menu_id::kProperties,
             .label = "Properties",
             .enabled = caps.canOpenProperties,
             .actionIconNames = {"document-properties-symbolic", "document-properties"},
             .actionGlyph = "file-info"}
        );
      if (m_tabs.activeTab().selectedPaths().size() == 1
          && tab.hasActiveAdminSession()
          && m_protectedFiles.hasEdit(tab.id, path))
        entries.push_back({.id = menu_id::kSaveProtectedChanges, .label = "Save Changes Back"});
    }
    const bool canCreate =
        caps.canCreate && !session.browsingTrash() && session.currentDirectoryWritable();
    const bool canCreateAny = (caps.canCreate || caps.canCreateBasic)
        && !session.browsingTrash()
        && session.currentDirectoryWritable();
    if (canCreateAny)
      entries.push_back(newItemMenu());
    filemanager::appendFileMenuEntries(
        entries,
        session.browsingTrash()              ? filemanager::FileMenuContext::Trash
            : session.entries()[index].isDir ? filemanager::FileMenuContext::Folder
                                             : filemanager::FileMenuContext::File,
        listHeader().gridMode(),
        session.displayedHiddenItems(),
        listHeader().sortField(),
        listHeader().sortOrder(),
        session.foldersFirst(),
        session.hiddenLast(),
        listHeader().searchView()
    );
    if (!session.browsingTrash() && !targetIsDir)
      entries.push_back(
          m_callbacks.files.checksumMenuEntry ? m_callbacks.files.checksumMenuEntry()
                                              : ChecksumDialogController::menuEntry(false)
      );
    if (!session.browsingTrash()) {
      entries.push_back({
          .id = menu_id::kOpenTerminalHere,
          .label = "Open Terminal Here",
          .enabled = caps.canRunExternalTools
              && !session.loading()
              && std::filesystem::path(path).is_absolute(),
          .actionGlyph = "terminal-2",
      });
      entries.push_back(
          {.id = menu_id::kDuplicate,
           .label = "Duplicate",
           .enabled = canCreate
               && !session.loading()
               && !m_places.hasActiveDeviceOperations()
               && !m_operations.replaying(),
           .actionGlyph = "copy"}
      );
    }
    auto archiveEntries = archiveMenuEntries();
    entries.insert(
        entries.end(),
        std::make_move_iterator(archiveEntries.begin()),
        std::make_move_iterator(archiveEntries.end())
    );
    filemanager::groupFileMenuEntries(
        entries,
        session.browsingTrash()              ? filemanager::FileMenuContext::Trash
            : session.entries()[index].isDir ? filemanager::FileMenuContext::Folder
                                             : filemanager::FileMenuContext::File
    );
    if (session.search().active())
      entries.insert(
          std::next(entries.begin()),
          {.id = menu_id::kOpenContainingFolder,
           .label = "Open Containing Folder",
           .actionGlyph = "folder-open"}
      );
    if (!applyLayout)
      return entries;
    appendCustomActions(entries, custom_actions::Placement::Context);
    context_menus::apply(entries, layout, [this](int id) -> std::string_view {
      const auto& actions = m_customActionMenus[false].actions;
      const auto action = actions.find(id);
      return action == actions.end() ? std::string_view{} : std::string_view(action->second.id);
    });
    return entries;
  }

  void FileMenuController::openEmptyContextMenu(float x, float y, bool highlightOnOpen) {
    auto* surface =
        m_callbacks.application.mainSurface ? m_callbacks.application.mainSurface() : nullptr;
    if (!m_contextMenuPopup || !surface)
      return;
    m_contextMenuTarget.reset();
    m_selection.clearSelectionForEmptyMenu();
    auto entries = emptyContextMenuEntries();
    applyShortcutLabels(entries);
    if (entries.empty()) {
      closeContextMenu();
      return;
    }
    wl_output* output = m_wayland.outputs().empty() ? nullptr : m_wayland.outputs().front().output;
    m_dispatcher.pointerLeave();
    TooltipManager::instance().forceDestroy();
    m_contextMenuPopup->setOnBoundaryHorizontalMove({});
    m_contextMenuPopup->setHighlightOnOpen(highlightOnOpen);
    m_contextMenuPopup->open(
        ContextMenuPopupRequest{
            .entries = std::move(entries),
            .anchor =
                PopupAnchorRect{static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), 1, 1},
            .parent =
                PopupSurfaceParent{
                    .xdgSurface = surface->xdgSurface(),
                    .output = output,
                    .wlSurface = surface->wlSurface()
                },
            .inputSerial = m_lastInputSerial
        }
    );
  }

  std::vector<ContextMenuControlEntry>
  FileMenuController::emptyContextMenuEntries(bool applyLayout) const {
    const auto& tab = m_tabs.activeTab();
    const auto& session = tab.session;
    const auto caps = tab.capabilities();
    std::vector<ContextMenuControlEntry> entries{
        {.id = menu_id::kPaste,
         .label = "Paste here",
         .enabled = caps.canMutate,
         .actionIconNames = {"edit-paste-symbolic", "edit-paste"},
         .actionGlyph = "U+EA6F"}
    };
    if (session.browsingTrash())
      entries = {{.id = menu_id::kEmptyWastebin, .label = "Empty Wastebin…"}};
    else {
      if (session.path().is_absolute() && !session.browsingArchive())
        entries.push_back({
            .id = menu_id::kOpenTerminalHere,
            .label = "Open Terminal Here",
            .enabled = caps.canRunExternalTools && !session.loading(),
            .actionGlyph = "terminal-2",
        });
      if ((caps.canCreate || caps.canCreateBasic) && session.currentDirectoryWritable())
        entries.push_back(newItemMenu());
      entries.push_back(
          {.id = menu_id::kPinCurrentToPlaces,
           .label = "Add this folder to Places",
           .enabled = caps.canPinToPlaces,
           .actionIconNames = {"bookmark-new-symbolic", "bookmark-new"},
           .actionGlyph = "bookmark-plus"}
      );
    }
    filemanager::appendFileMenuEntries(
        entries,
        session.browsingTrash() ? filemanager::FileMenuContext::Trash
                                : filemanager::FileMenuContext::Empty,
        listHeader().gridMode(),
        session.displayedHiddenItems(),
        listHeader().sortField(),
        listHeader().sortOrder(),
        session.foldersFirst(),
        session.hiddenLast(),
        listHeader().searchView()
    );
    filemanager::groupFileMenuEntries(
        entries,
        session.browsingTrash() ? filemanager::FileMenuContext::Trash
                                : filemanager::FileMenuContext::Empty
    );
    if (applyLayout)
      context_menus::apply(entries, m_settings.contextMenuLayout(context_menus::Menu::Empty));
    return entries;
  }

  void FileMenuController::showPlacesMenu(
      std::vector<ContextMenuControlEntry> entries,
      float x,
      float y,
      bool highlightOnOpen,
      std::function<void(int)> activate
  ) {
    auto* surface =
        m_callbacks.application.mainSurface ? m_callbacks.application.mainSurface() : nullptr;
    if (!m_contextMenuPopup || !surface)
      return;
    if (entries.empty()) {
      m_nextPlacesHighlightOnOpen = false;
      closeContextMenu();
      return;
    }
    applyShortcutLabels(entries);
    const float menuHeight = static_cast<float>(entries.size()) * 40.0F + 20.0F;
    const bool effectiveHighlight =
        highlightOnOpen || std::exchange(m_nextPlacesHighlightOnOpen, false);
    m_dispatcher.pointerLeave();
    TooltipManager::instance().forceDestroy();
    m_contextMenuPopup->setOnBoundaryHorizontalMove({});
    m_contextMenuPopup->setHighlightOnOpen(effectiveHighlight);
    m_contextMenuPopup->open(
        ContextMenuPopupRequest{
            .entries = std::move(entries),
            .maxMenuWidth = static_cast<float>(surface->width()),
            .anchor =
                PopupAnchorRect{
                    static_cast<std::int32_t>(std::clamp(
                        x,
                        0.0F,
                        std::max(0.0F, static_cast<float>(surface->width()) - 220.0F)
                    )),
                    static_cast<std::int32_t>(std::clamp(
                        y,
                        0.0F,
                        std::max(0.0F, static_cast<float>(surface->height()) - menuHeight)
                    )),
                    1,
                    1
                },
            .parent =
                PopupSurfaceParent{
                    .xdgSurface = surface->xdgSurface(),
                    .output = m_wayland.lastPointerOutput() != nullptr
                        ? m_wayland.lastPointerOutput()
                        : m_wayland.outputForSurface(surface->wlSurface()),
                    .wlSurface = surface->wlSurface()
                },
            .inputSerial = m_lastInputSerial
        }
    );

    if (activate && m_contextMenuPopup->isOpen())
      m_contextMenuPopup->setOnActivate([activate = std::move(activate)](const auto& entry) {
        activate(entry.id);
      });
  }

  void FileMenuController::openAddressBarMenu(
      std::vector<ContextMenuControlEntry> entries,
      const Node& trigger,
      std::uint32_t serial,
      bool keyboard,
      std::function<void(int)> activate
  ) {
    const auto* surface =
        m_callbacks.application.mainSurface ? m_callbacks.application.mainSurface() : nullptr;
    if (!surface)
      return;
    openMainContextMenu(
        addressBarMenuRequest(
            std::move(entries),
            trigger,
            serial,
            static_cast<float>(surface->width())
        ),
        keyboard,
        true,
        false
    );
    m_addressBarMenuOpen = isContextMenuOpen();
    if (m_addressBarMenuOpen)
      m_contextMenuPopup->setOnActivate([activate = std::move(activate)](const auto& entry) {
        activate(entry.id);
      });
  }

  void FileMenuController::closeAddressBarMenu() {
    if (m_addressBarMenuOpen)
      closeContextMenu();
  }

  void FileMenuController::openFrequentMenu(
      std::vector<ContextMenuControlEntry> entries,
      const Node& trigger,
      std::function<void(int)> activate
  ) {
    auto* surface =
        m_callbacks.application.mainSurface ? m_callbacks.application.mainSurface() : nullptr;
    if (!surface)
      return;
    float left{}, top{}, right{}, bottom{};
    Node::transformedBounds(&trigger, left, top, right, bottom);
    const auto x = static_cast<std::int32_t>(std::lround(left));
    const auto y = static_cast<std::int32_t>(std::lround(top));
    openMainContextMenu(
        {.entries = std::move(entries),
         .maxMenuWidth = static_cast<float>(surface->width()),
         .anchor =
             {x,
              y,
              static_cast<std::int32_t>(std::lround(right)) - x,
              static_cast<std::int32_t>(std::lround(bottom)) - y},
         .placement =
             ContextMenuPopupPlacement{
                 .anchor = XDG_POSITIONER_ANCHOR_TOP_RIGHT,
                 .gravity = XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT,
                 .chromeAttachment =
                     {popup_chrome::HorizontalAttachment::Left,
                      popup_chrome::VerticalAttachment::Top},
             },
         .fitAvailableHeight = true},
        false,
        false
    );
    if (activate && m_contextMenuPopup && m_contextMenuPopup->isOpen())
      m_contextMenuPopup->setOnActivate([activate = std::move(activate)](const auto& entry) {
        activate(entry.id);
      });
  }

  std::vector<ContextMenuControlEntry>
  FileMenuController::columnVisibilityEntries(bool keepOpen) const {
    std::vector<ContextMenuControlEntry> columns;
    for (auto column : listHeader().columnLayout().order) {
      if (listHeader().searchView() && column == ViewColumn::Accessed)
        continue;
      const auto index = viewColumnIndex(column);
      columns.push_back(
          {.id = menu_id::kFirstColumnAction + static_cast<int>(index),
           .label = std::string(listHeader().columnLabel(column)),
           .enabled = column != ViewColumn::Name,
           .checkmark = true,
           .toggleState = keepOpen ? (listHeader().columnLayout().visible[index]
                                          ? ContextMenuControlEntry::PersistentChecked
                                          : ContextMenuControlEntry::PersistentUnchecked)
                                   : (listHeader().columnLayout().visible[index] ? 1 : 0)}
      );
    }
    std::vector<ContextMenuControlEntry> groupedMenus;
    groupedMenus.reserve(kMetadataColumnGroups.size());
    for (std::size_t i = 0; i < kMetadataColumnGroups.size(); ++i) {
      const auto& group = kMetadataColumnGroups[i];
      ContextMenuControlEntry menu{
          .id = menu_id::kFirstMetadataColumnGroup + static_cast<int>(i),
          .label = std::string(group.label),
          .hasSubmenu = true
      };
      for (const auto& entry : columns) {
        if (entry.separator || entry.hasSubmenu)
          continue;
        const auto column = static_cast<ViewColumn>(entry.id - menu_id::kFirstColumnAction);
        if (column >= group.first && column <= group.last)
          menu.submenuEntries.push_back(entry);
      }
      std::erase_if(columns, [&](const auto& entry) {
        if (entry.separator || entry.hasSubmenu)
          return false;
        const auto column = static_cast<ViewColumn>(entry.id - menu_id::kFirstColumnAction);
        return column >= group.first && column <= group.last;
      });
      if (!menu.submenuEntries.empty())
        groupedMenus.push_back(std::move(menu));
    }
    if (!columns.empty() && !groupedMenus.empty())
      columns.push_back({.separator = true});
    for (auto& menu : groupedMenus)
      columns.push_back(std::move(menu));
    return columns;
  }

  void FileMenuController::openColumnHeaderMenu(
      std::vector<ContextMenuControlEntry> entries,
      float x,
      float y,
      bool highlightOnOpen
  ) {
    openTabContextMenu(std::move(entries), x, y, highlightOnOpen);
  }

  void FileMenuController::openTabContextMenu(
      std::vector<ContextMenuControlEntry> entries,
      float x,
      float y,
      bool highlightOnOpen
  ) {
    openMainContextMenu(
        {.entries = std::move(entries),
         .anchor = {static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), 1, 1}},
        highlightOnOpen,
        false
    );
  }

  void FileMenuController::openSearchDropdown(
      std::vector<ContextMenuControlEntry> entries,
      const Node& trigger,
      bool highlightOnOpen
  ) {
    ContextMenuPopupRequest request{.entries = std::move(entries)};
    anchorSearchDropdown(request, trigger);
    openMainContextMenu(std::move(request), highlightOnOpen, true);
  }

  void FileMenuController::openNetworkDeviceMenu(
      std::vector<ContextMenuControlEntry> entries,
      float x,
      float y,
      std::function<void(int)> activate
  ) {
    openMainContextMenu(
        {.entries = std::move(entries),
         .anchor = {static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), 1, 1}},
        false,
        false
    );
    if (m_contextMenuPopup && m_contextMenuPopup->isOpen())
      m_contextMenuPopup->setOnActivate([activate = std::move(activate)](const auto& entry) {
        activate(entry.id);
      });
  }

  void FileMenuController::openMainContextMenu(
      ContextMenuPopupRequest request,
      bool highlightOnOpen,
      bool preferSurfaceOutput,
      bool showShortcuts
  ) {
    auto* surface =
        m_callbacks.application.mainSurface ? m_callbacks.application.mainSurface() : nullptr;
    if (!m_contextMenuPopup || !surface)
      return;
    if (showShortcuts)
      applyShortcutLabels(request.entries);
    if (request.entries.empty()) {
      closeContextMenu();
      return;
    }
    auto* output = preferSurfaceOutput ? m_wayland.outputForSurface(surface->wlSurface())
                                       : m_wayland.lastPointerOutput();
    if (!output)
      output = preferSurfaceOutput ? m_wayland.lastPointerOutput()
                                   : m_wayland.outputForSurface(surface->wlSurface());
    m_dispatcher.pointerLeave();
    TooltipManager::instance().forceDestroy();
    m_contextMenuPopup->setOnBoundaryHorizontalMove({});
    m_contextMenuPopup->setHighlightOnOpen(highlightOnOpen);
    request.parent =
        {.xdgSurface = surface->xdgSurface(), .output = output, .wlSurface = surface->wlSurface()};
    if (!request.inputSerial)
      request.inputSerial = m_lastInputSerial;
    m_contextMenuPopup->open(std::move(request));
  }

  namespace {
    const ContextMenuControlEntry*
    enabledShortcutEntry(std::span<const ContextMenuControlEntry> entries, int id) {
      for (const auto& entry : entries) {
        if (!entry.enabled || entry.separator)
          continue;
        if (entry.id == id)
          return &entry;
        if (const auto* child = enabledShortcutEntry(entry.submenuEntries, id))
          return child;
      }
      return nullptr;
    }
  } // namespace

  void FileMenuController::activateShortcut(const shortcuts::Definition& shortcut) {
    using shortcuts::Route;
    const auto& tab = m_tabs.activeTab();
    const auto& session = tab.session;
    if (shortcut.route == Route::Custom) {
      if (session.browsingTrash() || session.browsingArchive() || session.browsingRecent())
        return;
      const auto action = m_settings.customAction(
          std::string_view(shortcut.id).substr(shortcuts::kCustomPrefix.size())
      );
      if (!action)
        return;
      const auto selection = tab.selectedPathsOrdered();
      constexpr auto placement = custom_actions::Placement::Shortcut;
      if (custom_actions::eligible(*action, placement, selection)) {
        auto error = custom_actions::execute(*action, placement, selection, session.path());
        if (!error.empty() && m_callbacks.application.onStatus)
          m_callbacks.application.onStatus(std::move(error));
      }
      return;
    }

    if (shortcut.route == Route::Search) {
      if (session.searchOpen()
          && (shortcut.command < menu_id::kFirstSearchMode
              || shortcut.command
                  >= menu_id::kFirstSearchMode + static_cast<int>(kSearchModeLabels.size())
              || session.fzfSearchActive()))
        activateEntry({.id = shortcut.command});
      return;
    }
    if (shortcut.route == Route::ExternalTool) {
      const auto rows = m_launcher.externalToolMenuRows();
      const auto index = static_cast<std::size_t>(shortcut.command);
      if (index < rows.size() && rows[index].enabled && rows[index].activateMainSection)
        activateEntry(rows[index]);
      return;
    }
    const int command = shortcut.command;
    // These actions validate against live state in the same dispatcher as menu
    // clicks. Building a menu first would lose keyboard feedback and archive actions.
    switch (command) {
    case menu_id::kTrash:
      activateEntry({.id = tab.administratorBrowsing ? menu_id::kDeletePermanently : command});
      return;
    case menu_id::kFileOpen:
    case menu_id::kFileProperties:
    case menu_id::kCopy:
    case menu_id::kCut:
    case menu_id::kPaste:
    case menu_id::kRename:
    case menu_id::kDeletePermanently:
    case menu_id::kCreateFolder:
    case menu_id::kRefresh:
    case menu_id::kShowHidden:
    case menu_id::kZoomIn:
    case menu_id::kZoomOut:
    case menu_id::kResetZoom:
    case menu_id::kToggleViewMode:
      activateEntry({.id = command});
      return;
    default:
      break;
    }
    if (command >= menu_id::kFirstFitColumn && command <= menu_id::kFitAllColumns) {
      if (listHeader().mode() == BrowseViewMode::List)
        activateEntry({.id = command});
      return;
    }

    std::vector<ContextMenuControlEntry> rows;
    m_contextMenuTarget.reset();
    switch (shortcut.route) {
    case Route::File:
      rows = fileMenuEntries();
      break;
    case Route::Edit:
      rows = editMenuEntries();
      break;
    case Route::View:
      rows = viewMenuEntries();
      break;
    case Route::Tools:
      rows = toolsMenuEntries();
      break;
    case Route::Help:
      rows = helpMenuEntries();
      break;
    case Route::Empty:
      rows = emptyContextMenuEntries(false);
      break;
    case Route::Item: {
      const auto target = tab.selectedPath();
      if (!target || tab.selectedPathsOrdered().size() != 1)
        return;
      const auto found = std::ranges::find(session.entries(), *target, &FileEntry::absPath);
      if (found == session.entries().end())
        return;
      m_contextMenuTarget = *target;
      rows = itemContextMenuEntries(
          static_cast<std::size_t>(found - session.entries().begin()),
          false
      );
      break;
    }
    case Route::Window:
    case Route::Search:
    case Route::ExternalTool:
    case Route::Places:
    case Route::Custom:
      return;
    }
    if (const auto* entry = enabledShortcutEntry(rows, shortcut.command))
      activateEntry(*entry);
  }

  void FileMenuController::activatePlaceShortcut(int id, const Place* target) {
    if (id == menu_id::kPlaceToggleShowHidden) {
      m_places.toggleShowHiddenMounts();
      return;
    }
    if (!target)
      return;
    const auto entries = m_places.placeMenuEntries(*target);
    if (const auto* entry = enabledShortcutEntry(entries, id))
      (void)dispatchPlacesAction(*entry, target);
  }

  void
  FileMenuController::applyShortcutLabels(std::vector<ContextMenuControlEntry>& entries) const {
    for (auto& entry : entries) {
      int command = entry.id;
      switch (command) {
      case menu_id::kProperties:
        command = menu_id::kFileProperties;
        break;
      case menu_id::kOpen:
        command = menu_id::kFileOpen;
        break;
      case menu_id::kPreviewMode:
        command = shortcuts::Preview;
        break;
      case menu_id::kTabContextNew:
        command = menu_id::kNewTab;
        break;
      case menu_id::kTabContextClose:
        command = menu_id::kCloseTab;
        break;
      case menu_id::kTabContextDuplicate:
        command = shortcuts::DuplicateTab;
        break;
      case menu_id::kTabContextCloseOthers:
        command = shortcuts::CloseOtherTabs;
        break;
      case menu_id::kTabContextCloseRight:
        command = shortcuts::CloseTabsRight;
        break;
      case menu_id::kCopyLocation:
        command = shortcuts::CopyPath;
        break;
      default:
        break;
      }
      const auto& actions = m_settings.shortcutActions();
      auto action = actions.end();
      if (entry.id >= menu_id::kFirstContextCustomAction && entry.id < menu_id::kEndCustomActions) {
        const auto& menu = m_customActionMenus[entry.id >= menu_id::kFirstToolsCustomAction];
        if (const auto it = menu.actions.find(entry.id); it != menu.actions.end())
          action = std::ranges::find(
              actions,
              shortcuts::customId(it->second.id),
              &shortcuts::Definition::id
          );
      } else {
        action = std::ranges::find_if(actions, [command](const auto& definition) {
          return definition.command == command
              && definition.route != shortcuts::Route::Custom
              && definition.route != shortcuts::Route::ExternalTool;
        });
      }
      if (!entry.separator && action != actions.end()) {
        const auto& keys = shortcuts::effective(*action, m_settings.shortcutOverrides());
        const auto& first = keys[0] ? keys[0] : keys[1];
        entry.shortcut = first ? keyChordDisplayLabel(*first) : std::string{};
      }
      applyShortcutLabels(entry.submenuEntries);
    }
  }

  void FileMenuController::activateEntry(const ContextMenuControlEntry& entry) {
    if (dispatchCustomAction(entry.id))
      return;
    if (menu_id::isUserTemplate(entry.id)) {
      (void)dispatchFileMutationAction(entry);
      return;
    }
    if (dispatchSearchAndArchiveAction(entry) || dispatchToolsAndAdminAction(entry))
      return;
    if (dispatchTabAndPreviewAction(entry) || dispatchFileAndLaunchAction(entry))
      return;
    if (dispatchPlacesAction(
            entry,
            m_places.placeMenuTarget() ? &*m_places.placeMenuTarget() : nullptr
        )
        || dispatchSelectionAndClipboardAction(entry))
      return;
    if (dispatchFileMutationAction(entry))
      return;
    (void)dispatchViewAndSortAction(entry);
  }

  bool FileMenuController::dispatchSearchAndArchiveAction(const ContextMenuControlEntry& entry) {
    if (m_callbacks.archive.activateArchiveAction
        && m_callbacks.archive.activateArchiveAction(entry.id))
      return true;
    if (m_callbacks.search.activateSearchScopeEntry
        && m_callbacks.search.activateSearchScopeEntry(entry))
      return true;
    if (m_callbacks.search.activateSearchFilterEntry
        && m_callbacks.search.activateSearchFilterEntry(entry))
      return true;
    if (m_callbacks.search.activateSearchHistoryEntry
        && m_callbacks.search.activateSearchHistoryEntry(entry))
      return true;
    if (entry.id >= menu_id::kFirstSearchMode
        && entry.id < menu_id::kFirstSearchMode + static_cast<int>(kSearchModeLabels.size())) {
      if (m_callbacks.search.selectSearchMode)
        m_callbacks.search.selectSearchMode(
            static_cast<SearchMode>(entry.id - menu_id::kFirstSearchMode)
        );
      return true;
    }
    return false;
  }

  bool FileMenuController::dispatchToolsAndAdminAction(const ContextMenuControlEntry& entry) {
    auto& tab = m_tabs.activeTab();
    const auto caps = tab.capabilities();
    if (entry.id == menu_id::kOpenTerminalHere) {
      if (!entry.enabled)
        return true;
      if (!m_contextMenuTarget) {
        m_launcher.openTerminalHere(tab.session.path());
      } else {
        const auto& entries = tab.session.entries();
        const auto target = std::ranges::find(entries, *m_contextMenuTarget, &FileEntry::absPath);
        if (target != entries.end())
          m_launcher.openTerminalHere(
              target->isDir ? target->absPath : target->absPath.parent_path()
          );
      }
      return true;
    }
    if (entry.id == menu_id::kSaveProtectedChanges) {
      if (const auto selected = m_tabs.activeTab().selectedPath();
          selected && m_tabs.activeTab().selectedPaths().size() == 1)
        m_protectedFiles.saveChanges(tab, *selected);
      return true;
    }
    if (entry.id == menu_id::kActAsAdministrator) {
      if (m_callbacks.navigation.enterAdministratorMode)
        m_callbacks.navigation.enterAdministratorMode(tab.id, std::nullopt);
      return true;
    }
    if (entry.id == menu_id::kOpenFolderAsAdministrator) {
      if (m_contextMenuTarget && m_callbacks.navigation.enterAdministratorMode)
        m_callbacks.navigation.enterAdministratorMode(tab.id, m_contextMenuTarget);
      return true;
    }
    if (entry.id == menu_id::kChecksum) {
      if (entry.enabled && caps.canChecksum && m_callbacks.files.showChecksumDialog)
        m_callbacks.files.showChecksumDialog();
      return true;
    }
    if (m_helpDialog.handleMenuAction(entry.id))
      return true;
    if (entry.id >= menu_id::kFirstExternalToolApp) {
      if (!caps.canRunExternalTools) {
        if (m_callbacks.application.onStatus)
          m_callbacks.application.onStatus("External tools are disabled in Administrator Mode");
        return true;
      }
      m_launcher.launchExternalTool(
          static_cast<std::size_t>(entry.id - menu_id::kFirstExternalToolApp)
      );
      return true;
    }
    return false;
  }

  bool FileMenuController::dispatchFileAndLaunchAction(const ContextMenuControlEntry& entry) {
    const auto& tab = m_tabs.activeTab();
    const auto& session = tab.session;
    const auto caps = tab.capabilities();
    const auto selectedPath = m_tabs.activeTab().selectedPath();
    if (entry.id >= menu_id::kFileNewWindow && entry.id <= menu_id::kPreferences) {
      switch (entry.id) {
      case menu_id::kFileNewWindow:
        if (!session.browsingTrash() && m_callbacks.application.launchNewWindow)
          m_callbacks.application.launchNewWindow(
              session.browsingArchive() ? session.path().parent_path() : session.path()
          );
        break;
      case menu_id::kFileOpen:
        if (m_callbacks.files.activateSelected)
          m_callbacks.files.activateSelected();
        break;
      case menu_id::kFileOpenWith:
        if (session.browsingArchive()) {
          if (selectedPath && m_callbacks.archive.openArchiveMember)
            m_callbacks.archive.openArchiveMember(*selectedPath, true);
          break;
        }
        if (!caps.canLaunchApps) {
          if (m_callbacks.application.onStatus)
            m_callbacks.application.onStatus(
                "Opening files with external applications is disabled in Administrator Mode"
            );
          return true;
        }
        if (selectedPath) {
          m_contextMenuTarget = *selectedPath;
          m_launcher.openApplicationChooser(*selectedPath);
        }
        break;
      case menu_id::kFileOpenNewWindow:
        if (!session.browsingArchive() && selectedPath && m_callbacks.application.launchNewWindow)
          m_callbacks.application.launchNewWindow(*selectedPath);
        break;
      case menu_id::kFilePinToPlaces:
        if (!caps.canPinToPlaces) {
          if (m_callbacks.application.onStatus)
            m_callbacks.application.onStatus(
                "Pinning locations to Places is disabled in Administrator Mode"
            );
          return true;
        }
        if (selectedPath && m_callbacks.navigation.pinPlace)
          m_callbacks.navigation.pinPlace(*selectedPath);
        break;
      case menu_id::kFileProperties:
        if (!caps.canOpenProperties) {
          if (m_callbacks.application.onStatus)
            m_callbacks.application.onStatus("Properties is unavailable in Administrator Mode");
          return true;
        }
        if (selectedPath
            && !m_tabs.activeTab().selectedPaths().empty()
            && m_callbacks.application.openProperties)
          m_callbacks.application.openProperties(*selectedPath);
        break;
      case menu_id::kQuit:
        if (m_callbacks.application.requestQuit)
          m_callbacks.application.requestQuit();
        break;
      case menu_id::kShowMenuBar:
        toggleMenuBarVisibility();
        break;
      case menu_id::kPreferences:
        if (m_callbacks.application.openPreferences)
          m_callbacks.application.openPreferences();
        break;
      }
      return true;
    }
    if (entry.id >= menu_id::kFirstOpenWithApp
        && entry.id < menu_id::kFileNewWindow
        && m_contextMenuTarget) {
      if (!caps.canLaunchApps) {
        if (m_callbacks.application.onStatus)
          m_callbacks.application.onStatus(
              "Opening files with external applications is disabled in Administrator Mode"
          );
        return true;
      }
      const auto index = static_cast<std::size_t>(entry.id - menu_id::kFirstOpenWithApp);
      if (!m_launcher.launchOpenWithApp(index, *m_contextMenuTarget)
          && m_callbacks.application.onStatus)
        m_callbacks.application.onStatus("That application is no longer available");
      return true;
    }
    if (entry.id == menu_id::kOpenWithOther) {
      if (session.browsingArchive())
        return true;
      if (!caps.canLaunchApps) {
        if (m_callbacks.application.onStatus)
          m_callbacks.application.onStatus(
              "Opening files with external applications is disabled in Administrator Mode"
          );
        return true;
      }
      if (m_contextMenuTarget)
        m_launcher.openApplicationChooser(*m_contextMenuTarget);
      return true;
    }
    if (entry.id == menu_id::kBrowseArchive) {
      if (m_contextMenuTarget && m_callbacks.archive.browseArchive)
        m_callbacks.archive.browseArchive(*m_contextMenuTarget);
      return true;
    }
    if (entry.id >= menu_id::kOpenInSplitLeft && entry.id <= menu_id::kOpenInSplitDown) {
      if (!m_contextMenuTarget || session.browsingTrash())
        return true;
      const auto dir = entry.id == menu_id::kOpenInSplitLeft ? SplitDirection::Left
          : entry.id == menu_id::kOpenInSplitRight           ? SplitDirection::Right
          : entry.id == menu_id::kOpenInSplitUp              ? SplitDirection::Up
                                                             : SplitDirection::Down;
      const auto& entries = session.entries();
      const auto found = std::ranges::find(entries, *m_contextMenuTarget, &FileEntry::absPath);
      if (found == entries.end())
        return true;
      if (session.browsingArchive()) {
        if (found->isDir && !found->isSymlink)
          m_workspace.openLocationInSplit({session.path(), found->absPath.native()}, dir);
      } else if (found->isDir) {
        m_workspace.openLocationInSplit({found->absPath, std::nullopt}, dir);
      } else if (canBrowseArchive(tab, *found)) {
        m_workspace.openLocationInSplit({found->absPath, std::string{}}, dir);
      }
      return true;
    }
    if (entry.id == menu_id::kOpen) {
      if (m_contextMenuTarget && m_callbacks.files.activatePath)
        m_callbacks.files.activatePath(*m_contextMenuTarget);
      return true;
    }
    if (entry.id == menu_id::kProperties) {
      if (!caps.canOpenProperties) {
        if (m_callbacks.application.onStatus)
          m_callbacks.application.onStatus("Properties is unavailable in Administrator Mode");
        return true;
      }
      if (m_contextMenuTarget
          && !m_tabs.activeTab().selectedPaths().empty()
          && m_callbacks.application.openProperties)
        m_callbacks.application.openProperties(*m_contextMenuTarget);
      return true;
    }
    if (entry.id == menu_id::kOpenFolderNewWindow
        && !session.browsingArchive()
        && m_contextMenuTarget) {
      if (m_callbacks.application.launchNewWindow)
        m_callbacks.application.launchNewWindow(*m_contextMenuTarget);
      return true;
    }
    return false;
  }

  bool FileMenuController::dispatchTabAndPreviewAction(const ContextMenuControlEntry& entry) {
    const auto& tab = m_tabs.activeTab();
    const auto& session = tab.session;
    const bool openInBackground = m_callbacks.navigation.openTabsInBackground
        && m_callbacks.navigation.openTabsInBackground();
    const bool alwaysShowBar =
        m_callbacks.navigation.alwaysShowTabBar && m_callbacks.navigation.alwaysShowTabBar();
    const auto selectedPath = m_tabs.activeTab().selectedPath();
    switch (entry.id) {
    case menu_id::kNewTab:
    case menu_id::kTabContextNew:
      if (m_callbacks.navigation.openNewTab)
        m_callbacks.navigation.openNewTab();
      return true;
    case menu_id::kReopenClosedTab:
      m_tabs.reopenClosedTab();
      return true;
    case menu_id::kCloseTab:
      if (m_callbacks.navigation.closeTab)
        m_callbacks.navigation.closeTab(tab.id);
      return true;
    case kQuickLookMenuId:
      if (m_callbacks.view.openQuickLook)
        m_callbacks.view.openQuickLook();
      return true;
    case menu_id::kPreviewHidden:
      if (m_callbacks.view.setPreviewMode)
        m_callbacks.view.setPreviewMode(PreviewMode::Hidden);
      return true;
    case menu_id::kPreviewInformation:
      if (m_callbacks.view.setPreviewMode)
        m_callbacks.view.setPreviewMode(PreviewMode::Information);
      return true;
    case menu_id::kPreviewFull:
      if (m_callbacks.view.setPreviewMode)
        m_callbacks.view.setPreviewMode(PreviewMode::Full);
      return true;
    case menu_id::kThumbnailsNever:
      if (m_callbacks.view.setThumbnailPolicy)
        m_callbacks.view.setThumbnailPolicy(ThumbnailPolicy::Never);
      return true;
    case menu_id::kThumbnailsLocal:
      if (m_callbacks.view.setThumbnailPolicy)
        m_callbacks.view.setThumbnailPolicy(ThumbnailPolicy::Local);
      return true;
    case menu_id::kThumbnailsAll:
      if (m_callbacks.view.setThumbnailPolicy)
        m_callbacks.view.setThumbnailPolicy(ThumbnailPolicy::All);
      return true;
    case menu_id::kInspectThumbnailCache:
      if (m_callbacks.view.inspectThumbnailCache)
        m_callbacks.view.inspectThumbnailCache(false);
      return true;
    case menu_id::kClearThumbnailCache:
      if (m_callbacks.view.inspectThumbnailCache)
        m_callbacks.view.inspectThumbnailCache(true);
      return true;
    case kGoToLinkTargetMenuId:
      if (m_contextMenuTarget && m_callbacks.navigation.goToLinkTarget)
        m_callbacks.navigation.goToLinkTarget(*m_contextMenuTarget);
      return true;
    case menu_id::kOpenContainingFolder:
      if (m_contextMenuTarget
          && session.search().active()
          && std::ranges::find(session.entries(), *m_contextMenuTarget, &FileEntry::absPath)
              != session.entries().end()
          && m_callbacks.navigation.navigate) {
        m_callbacks.navigation.navigate(m_contextMenuTarget->parent_path());
      }
      return true;
    case menu_id::kOpenFolderInNewTab:
      if (!session.browsingArchive()
          && m_contextMenuTarget
          && !session.browsingTrash()
          && m_callbacks.navigation.openFolderInNewTab)
        m_callbacks.navigation.openFolderInNewTab(*m_contextMenuTarget, !openInBackground);
      return true;
    case menu_id::kFileOpenInNewTab:
      if (!session.browsingTrash() && selectedPath) {
        const auto found = std::ranges::find(session.entries(), *selectedPath, &FileEntry::absPath);
        if (found != session.entries().end() && found->isDir) {
          if (session.browsingArchive())
            m_tabs.openTab(
                {session.path(), found->absPath.native()},
                m_settings.loadDirectoryView(),
                !openInBackground
            );
          else if (m_callbacks.navigation.openFolderInNewTab)
            m_callbacks.navigation.openFolderInNewTab(*selectedPath, !openInBackground);
        }
      }
      return true;
    case menu_id::kAlwaysShowTabBar:
      if (m_callbacks.navigation.setAlwaysShowTabBar)
        m_callbacks.navigation.setAlwaysShowTabBar(!alwaysShowBar);
      return true;
    case menu_id::kOpenTabsInBackground:
      if (m_callbacks.navigation.setOpenTabsInBackground)
        m_callbacks.navigation.setOpenTabsInBackground(!openInBackground);
      return true;
    case menu_id::kTabContextDuplicate:
      if (m_callbacks.navigation.contextMenuTabId)
        m_tabs.duplicateTab(m_callbacks.navigation.contextMenuTabId());
      return true;
    case menu_id::kTabContextSplitLeft:
    case menu_id::kTabContextSplitRight:
    case menu_id::kTabContextSplitUp:
    case menu_id::kTabContextSplitDown:
      if (m_callbacks.navigation.contextMenuTabId) {
        const auto dir = entry.id == menu_id::kTabContextSplitLeft ? SplitDirection::Left
            : entry.id == menu_id::kTabContextSplitRight           ? SplitDirection::Right
            : entry.id == menu_id::kTabContextSplitUp              ? SplitDirection::Up
                                                                   : SplitDirection::Down;
        m_workspace.moveTabToActiveSplit(m_callbacks.navigation.contextMenuTabId(), dir);
      }
      return true;
    case menu_id::kTabContextClose:
      if (m_callbacks.navigation.closeTab && m_callbacks.navigation.contextMenuTabId)
        m_callbacks.navigation.closeTab(m_callbacks.navigation.contextMenuTabId());
      return true;
    case menu_id::kTabContextCloseOthers:
      if (m_callbacks.navigation.contextMenuTabId)
        m_tabs.closeOtherTabs(m_callbacks.navigation.contextMenuTabId());
      return true;
    case menu_id::kTabContextCloseRight:
      if (m_callbacks.navigation.contextMenuTabId)
        m_tabs.closeTabsToRight(m_callbacks.navigation.contextMenuTabId());
      return true;
    default:
      return false;
    }
  }

  bool FileMenuController::dispatchPlacesAction(
      const ContextMenuControlEntry& entry,
      const Place* target
  ) {
    const auto caps = m_tabs.activeTab().capabilities();
    const bool openInBackground = m_callbacks.navigation.openTabsInBackground
        && m_callbacks.navigation.openTabsInBackground();
    if (entry.id == menu_id::kPlaceOpenInNewTab && target) {
      const auto place = *target;
      const bool activate = !openInBackground;
      if (place.identity == "personal:trash" && m_callbacks.navigation.openFolderInNewTab)
        m_callbacks.navigation.openFolderInNewTab(std::filesystem::path("trash:/"), activate);
      else if (place.mounted && !place.path.empty() && m_callbacks.navigation.openFolderInNewTab)
        m_callbacks.navigation.openFolderInNewTab(place.path, activate);
      return true;
    }
    if (entry.id == menu_id::kPinTargetToPlaces) {
      if (!caps.canPinToPlaces) {
        if (m_callbacks.application.onStatus)
          m_callbacks.application.onStatus(
              "Pinning locations to Places is disabled in Administrator Mode"
          );
        return true;
      }
      if (m_contextMenuTarget && m_callbacks.navigation.pinPlace)
        m_callbacks.navigation.pinPlace(*m_contextMenuTarget);
      return true;
    }
    if (entry.id == menu_id::kPinCurrentToPlaces) {
      if (!caps.canPinToPlaces) {
        if (m_callbacks.application.onStatus)
          m_callbacks.application.onStatus(
              "Pinning locations to Places is disabled in Administrator Mode"
          );
        return true;
      }
      if (m_callbacks.navigation.pinPlace)
        m_callbacks.navigation.pinPlace(m_tabs.activeTab().session.path());
      return true;
    }
    if (entry.id == menu_id::kPlaceToggleShowHidden) {
      m_places.toggleShowHiddenMounts();
      return true;
    }
    if ((entry.id == menu_id::kPlaceHide || entry.id == menu_id::kPlaceUnhide) && target) {
      m_places.setPlaceHidden(*target, entry.id == menu_id::kPlaceHide);
      return true;
    }
    if ((entry.id == menu_id::kPlaceProperties || entry.id == menu_id::kPlaceOpenNewWindow)
        && target) {
      const auto place = *target;
      if (entry.id == menu_id::kPlaceOpenNewWindow) {
        if (place.mounted && !place.path.empty() && m_callbacks.application.launchNewWindow)
          m_callbacks.application.launchNewWindow(place.path);
      } else if (!caps.canOpenProperties) {
        if (m_callbacks.application.onStatus)
          m_callbacks.application.onStatus("Properties is unavailable in Administrator Mode");
      } else if (place.mounted && !place.path.empty() && m_callbacks.application.openProperties) {
        m_callbacks.application.openProperties(place.path);
      } else if (m_callbacks.application.openVolumeProperties) {
        m_callbacks.application.openVolumeProperties(place);
      }
      return true;
    }
    if (entry.id >= menu_id::kPlaceOpen && entry.id <= menu_id::kPlaceEject && target) {
      auto place = *target;
      if (entry.id == menu_id::kPlaceOpen) {
        if (place.identity == "personal:trash" && m_callbacks.navigation.navigateTrash)
          m_callbacks.navigation.navigateTrash();
        else if (place.mounted && !place.path.empty() && m_callbacks.navigation.navigate)
          m_callbacks.navigation.navigate(place.path);
      } else if (entry.id == menu_id::kPlaceRemove) {
        m_places.removeSavedPlace(place.identity);
      } else if (entry.id == menu_id::kPlacePin) {
        if (!caps.canPinToPlaces) {
          if (m_callbacks.application.onStatus)
            m_callbacks.application.onStatus(
                "Pinning locations to Places is disabled in Administrator Mode"
            );
          return true;
        }
        if (m_callbacks.navigation.pinPlace)
          m_callbacks.navigation.pinPlace(place.path);
      } else {
        m_places.operatePlace(
            place,
            entry.id == menu_id::kPlaceMount         ? PlaceOperation::Mount
                : entry.id == menu_id::kPlaceUnmount ? PlaceOperation::Unmount
                                                     : PlaceOperation::Eject
        );
      }
      return true;
    }
    return false;
  }

  bool
  FileMenuController::dispatchSelectionAndClipboardAction(const ContextMenuControlEntry& entry) {
    if (entry.id >= menu_id::kLocationCut && entry.id <= menu_id::kLocationSelectAll) {
      if (m_callbacks.navigation.handleLocationInputAction)
        m_callbacks.navigation.handleLocationInputAction(entry.id);
      return true;
    }
    if (entry.id == menu_id::kCopyLocation) {
      if (m_contextMenuTarget) {
        m_clipboard.writeDesktopClipboard(
            m_contextMenuTarget->string(),
            "text/plain;charset=utf-8"
        );
      } else {
        const auto paths = m_tabs.activeTab().selectedPathsOrdered();
        if (paths.size() == 1)
          m_clipboard.writeDesktopClipboard(paths.front(), "text/plain;charset=utf-8");
      }
      return true;
    }
    auto& tab = m_tabs.activeTab();
    switch (entry.id) {
    case menu_id::kSelectByPattern:
      if (tab.canSelectByPattern() && m_callbacks.files.togglePatternSelection)
        m_callbacks.files.togglePatternSelection();
      return true;
    case menu_id::kSelectAll:
      if (m_callbacks.navigation.recordAdminTabUserActivity)
        m_callbacks.navigation.recordAdminTabUserActivity(tab);
      m_selection.changeSelection(SelectionChange::All);
      return true;
    case menu_id::kDeselectAll:
      if (m_callbacks.navigation.recordAdminTabUserActivity)
        m_callbacks.navigation.recordAdminTabUserActivity(tab);
      m_selection.changeSelection(SelectionChange::None);
      return true;
    case menu_id::kInvertSelection:
      if (m_callbacks.navigation.recordAdminTabUserActivity)
        m_callbacks.navigation.recordAdminTabUserActivity(tab);
      m_selection.changeSelection(SelectionChange::Invert);
      return true;
    case menu_id::kCopy:
      if (m_places.hasActiveDeviceOperations()) {
        if (m_callbacks.application.onStatus)
          m_callbacks.application.onStatus("Wait for the device operation to finish");
        return true;
      }
      if (m_callbacks.files.copyToDesktopClipboard)
        m_callbacks.files.copyToDesktopClipboard(false);
      return true;
    case menu_id::kCut:
      if (m_places.hasActiveDeviceOperations()) {
        if (m_callbacks.application.onStatus)
          m_callbacks.application.onStatus("Wait for the device operation to finish");
        return true;
      }
      if (m_callbacks.files.copyToDesktopClipboard)
        m_callbacks.files.copyToDesktopClipboard(true);
      return true;
    case menu_id::kPaste:
      if (m_places.hasActiveDeviceOperations()) {
        if (m_callbacks.application.onStatus)
          m_callbacks.application.onStatus("Wait for the device operation to finish");
        return true;
      }
      if (m_operations.replaying()) {
        if (m_callbacks.application.onStatus)
          m_callbacks.application.onStatus("Wait for Undo or Redo to finish");
        return true;
      }
      m_clipboard.pasteClipboard();
      return true;
    default:
      return false;
    }
  }

  bool FileMenuController::dispatchFileMutationAction(const ContextMenuControlEntry& entry) {
    const auto& tab = m_tabs.activeTab();
    const auto& session = tab.session;
    const auto caps = tab.capabilities();
    const bool createsItem = menu_id::isUserTemplate(entry.id)
        || (entry.id >= menu_id::kCreateFolder && entry.id <= menu_id::kSelectionSymlink);
    if (m_places.hasActiveDeviceOperations()
        && ((entry.id >= menu_id::kCopy && entry.id <= menu_id::kDeletePermanently)
            || createsItem
            || entry.id == menu_id::kDuplicate
            || entry.id == menu_id::kUndo
            || entry.id == menu_id::kRedo)) {
      if (m_callbacks.application.onStatus)
        m_callbacks.application.onStatus("Wait for the device operation to finish");
      return true;
    }
    if (m_operations.replaying()
        && ((entry.id >= menu_id::kPaste && entry.id <= menu_id::kDeletePermanently)
            || (entry.id >= menu_id::kRestore && entry.id <= menu_id::kEmptyWastebin)
            || createsItem
            || entry.id == menu_id::kDuplicate)) {
      if (m_callbacks.application.onStatus)
        m_callbacks.application.onStatus("Wait for Undo or Redo to finish");
      return true;
    }
    switch (entry.id) {
    case menu_id::kDuplicate:
      if (!caps.canCreate || !caps.canMutate) {
        if (m_callbacks.application.onStatus)
          m_callbacks.application.onStatus("This action is unavailable in Administrator Mode");
        return true;
      }
      if (m_callbacks.files.duplicateSelection)
        m_callbacks.files.duplicateSelection();
      return true;
    case menu_id::kSelectionSymlink:
      if (!caps.canCreate || !caps.canMutate) {
        if (m_callbacks.application.onStatus)
          m_callbacks.application.onStatus("This action is unavailable in Administrator Mode");
        return true;
      }
      if (m_callbacks.files.createSelectionSymlink)
        m_callbacks.files.createSelectionSymlink();
      return true;
    case menu_id::kManualSymlink:
      if (!caps.canCreate || !caps.canMutate) {
        if (m_callbacks.application.onStatus)
          m_callbacks.application.onStatus("This action is unavailable in Administrator Mode");
        return true;
      }
      if (m_callbacks.files.showSymlinkDialog)
        m_callbacks.files.showSymlinkDialog();
      return true;
    case menu_id::kUndo:
    case menu_id::kRedo: {
      if (!caps.canUndo) {
        if (m_callbacks.application.onStatus)
          m_callbacks.application.onStatus("Undo and Redo are unavailable in Administrator Mode");
        return true;
      }
      const bool modalOpen =
          m_callbacks.application.isModalOpen && m_callbacks.application.isModalOpen();
      const bool renaming =
          m_callbacks.application.isRenaming && m_callbacks.application.isRenaming();
      if (!modalOpen
          && !renaming
          && !m_transfer.busy()
          && m_clipboard.pendingClipboardReads() == 0) {
        if (entry.id == menu_id::kUndo && m_operations.canUndo())
          m_operations.undo();
        else if (entry.id == menu_id::kRedo && m_operations.canRedo())
          m_operations.redo();
      }
      return true;
    }
    case menu_id::kRestore:
    case menu_id::kRestoreTo:
      if (m_callbacks.files.restoreWastebinSelection)
        m_callbacks.files.restoreWastebinSelection(entry.id == menu_id::kRestoreTo);
      return true;
    case menu_id::kEmptyWastebin:
      if (m_callbacks.files.confirmEmptyWastebin)
        m_callbacks.files.confirmEmptyWastebin();
      return true;
    case menu_id::kRename:
      if (m_callbacks.files.beginRename)
        m_callbacks.files.beginRename();
      return true;
    case menu_id::kTrash:
      if (!session.browsingTrash()) {
        if (!caps.canMutate || !caps.canTrash) {
          if (m_callbacks.application.onStatus)
            m_callbacks.application.onStatus(tab.mutationUnavailableMessage());
          return true;
        }
        if (m_callbacks.files.trashSelection)
          m_callbacks.files.trashSelection();
      }
      return true;
    case menu_id::kDeletePermanently:
      if (m_callbacks.files.confirmPermanentDelete)
        m_callbacks.files.confirmPermanentDelete();
      return true;
    default:
      break;
    }
    if (menu_id::isUserTemplate(entry.id)
        || (entry.id >= menu_id::kCreateDocument && entry.id <= menu_id::kCreatePresentation)
        || (entry.id >= menu_id::kCreateFolder && entry.id <= menu_id::kCreateTextFile)) {
      if (m_callbacks.files.createNewItem)
        m_callbacks.files.createNewItem(entry.id);
      return true;
    }
    return false;
  }

  bool FileMenuController::dispatchViewAndSortAction(const ContextMenuControlEntry& entry) {
    auto& tab = m_tabs.activeTab();
    auto& session = tab.session;
    if (entry.id == menu_id::kRefresh) {
      if (session.browsingArchive())
        session.reloadArchive();
      else if (session.browsingNetwork()) {
        if (m_callbacks.navigation.refreshNetwork)
          m_callbacks.navigation.refreshNetwork();
      } else if (m_callbacks.navigation.enumerate)
        m_callbacks.navigation.enumerate(session.path());
      return true;
    }
    std::optional<BrowseViewMode> mode;
    switch (entry.id) {
    case menu_id::kListView:
      mode = BrowseViewMode::List;
      break;
    case menu_id::kGridView:
      mode = BrowseViewMode::Grid;
      break;
    case menu_id::kColumnView:
      mode = BrowseViewMode::Column;
      break;
    case menu_id::kToggleViewMode:
      mode = listHeader().gridMode() ? BrowseViewMode::List : BrowseViewMode::Grid;
      break;
    }
    if (mode) {
      if (m_callbacks.navigation.recordAdminTabUserActivity)
        m_callbacks.navigation.recordAdminTabUserActivity(tab);
      if (m_callbacks.view.setViewMode)
        m_callbacks.view.setViewMode(*mode);
      return true;
    }
    if (entry.id >= menu_id::kZoomIn && entry.id <= menu_id::kResetZoom) {
      if (!canZoom(entry.id))
        return true;
      if (m_callbacks.navigation.recordAdminTabUserActivity)
        m_callbacks.navigation.recordAdminTabUserActivity(tab);
      if (m_callbacks.view.adjustViewScale)
        m_callbacks.view.adjustViewScale(
            entry.id == menu_id::kResetZoom ? view_zoom::kDefaultScale
                                            : listHeader().viewScale()
                    + (entry.id == menu_id::kZoomIn ? view_zoom::kStep : -view_zoom::kStep)
        );
      return true;
    }
    if (entry.id == menu_id::kSaveFolderView || entry.id == menu_id::kResetFolderView) {
      if (m_callbacks.view.saveFolderView)
        m_callbacks.view.saveFolderView(entry.id == menu_id::kResetFolderView);
      return true;
    }
    if (entry.id == menu_id::kFitAllColumns) {
      listHeader().requestFit(std::nullopt);
      return true;
    }
    if (entry.id >= menu_id::kFirstFitColumn
        && entry.id < menu_id::kFirstFitColumn + static_cast<int>(kViewColumns.size())) {
      listHeader().requestFit(static_cast<ViewColumn>(entry.id - menu_id::kFirstFitColumn));
      return true;
    }
    if (entry.id >= menu_id::kFirstColumnAction
        && entry.id < menu_id::kFirstColumnAction + static_cast<int>(kViewColumns.size())) {
      if (m_callbacks.navigation.recordAdminTabUserActivity)
        m_callbacks.navigation.recordAdminTabUserActivity(tab);
      const auto column = static_cast<ViewColumn>(entry.id - menu_id::kFirstColumnAction);
      if (column != ViewColumn::Name
          && (!listHeader().searchView() || column != ViewColumn::Accessed)) {
        auto& visible = listHeader().columnLayout().visible[viewColumnIndex(column)];
        visible = !visible;
        if (column == ViewColumn::Size && !visible) {
          if (session.search().active()) {
            session.updateVisibleSearchFolders({});
          } else {
            for (const auto& tabPtr : m_tabs.tabs())
              tabPtr->session.clearFolderCounts();
          }
        }
        if (listHeader().mode() == BrowseViewMode::List)
          listHeader().updateColumnHeaders();
        listHeader().persistColumnLayout();
      }
      return true;
    }
    if (entry.id >= menu_id::kFirstMetadataSort
        && entry.id < menu_id::kFirstMetadataSort + static_cast<int>(kViewColumns.size())) {
      if (m_callbacks.application.isRenaming && m_callbacks.application.isRenaming())
        return true;
      const auto column = static_cast<ViewColumn>(entry.id - menu_id::kFirstMetadataSort);
      const auto field = viewSortField(column);
      if (metadataRole(column)
          && field != listHeader().sortField()
          && m_callbacks.view.setSortField)
        m_callbacks.view.setSortField(field);
      return true;
    }
    if (entry.id >= menu_id::kSortName && entry.id <= menu_id::kSortAccessed) {
      if (m_callbacks.navigation.recordAdminTabUserActivity)
        m_callbacks.navigation.recordAdminTabUserActivity(tab);
      const auto field = static_cast<FileDialogSortField>(entry.id - menu_id::kSortName);
      if (field != listHeader().sortField() && m_callbacks.view.setSortField)
        m_callbacks.view.setSortField(field);
      return true;
    }
    if (entry.id == menu_id::kSortType
        || (entry.id == menu_id::kSortLocation && listHeader().searchView())) {
      if (m_callbacks.navigation.recordAdminTabUserActivity)
        m_callbacks.navigation.recordAdminTabUserActivity(tab);
      const auto field = entry.id == menu_id::kSortLocation ? FileDialogSortField::Location
                                                            : FileDialogSortField::Type;
      if (listHeader().sortField() != field && m_callbacks.view.setSortField)
        m_callbacks.view.setSortField(field);
      return true;
    }
    if (entry.id == menu_id::kSortAscending || entry.id == menu_id::kSortDescending) {
      if (m_callbacks.navigation.recordAdminTabUserActivity)
        m_callbacks.navigation.recordAdminTabUserActivity(tab);
      const auto requested = entry.id == menu_id::kSortAscending ? FileDialogSortOrder::Ascending
                                                                 : FileDialogSortOrder::Descending;
      if (listHeader().sortOrder() != requested && m_callbacks.view.toggleSortOrder)
        m_callbacks.view.toggleSortOrder();
      return true;
    }
    if (entry.id == menu_id::kShowHidden) {
      if (m_callbacks.navigation.recordAdminTabUserActivity)
        m_callbacks.navigation.recordAdminTabUserActivity(tab);
      if (session.search().active()) {
        if (m_callbacks.search.toggleSearchHidden)
          m_callbacks.search.toggleSearchHidden();
      } else {
        session.setShowHidden(!session.showHidden());
        if (m_callbacks.view.persistFileViewState)
          m_callbacks.view.persistFileViewState();
        if (m_callbacks.navigation.enumerate)
          m_callbacks.navigation.enumerate(session.path());
      }
      return true;
    }
    if (entry.id == menu_id::kFoldersFirst || entry.id == menu_id::kHiddenLast) {
      if (m_callbacks.navigation.recordAdminTabUserActivity)
        m_callbacks.navigation.recordAdminTabUserActivity(tab);
      if (entry.id == menu_id::kFoldersFirst)
        session.setFoldersFirst(!session.foldersFirst());
      else
        session.setHiddenLast(!session.hiddenLast());
      if (m_callbacks.view.persistFileViewState)
        m_callbacks.view.persistFileViewState();
      session.sortEntries(true);
      if (m_callbacks.view.syncSortOrHiddenEntries)
        m_callbacks.view.syncSortOrHiddenEntries();
      return true;
    }
    if (entry.id >= menu_id::kSplitLeft && entry.id <= menu_id::kSplitDown) {

      const auto dir = entry.id == menu_id::kSplitLeft ? SplitDirection::Left
          : entry.id == menu_id::kSplitRight           ? SplitDirection::Right
          : entry.id == menu_id::kSplitUp              ? SplitDirection::Up
                                                       : SplitDirection::Down;
      m_workspace.splitActivePane(dir);
      return true;
    }
    if (entry.id == menu_id::kCloseSplitPane) {
      m_workspace.closeSplitPane(m_tabs.activeTabId());
      return true;
    }
    if (entry.id == menu_id::kFocusNextPane) {
      m_workspace.focusNextSplitPane();
      return true;
    }
    return false;
  }

} // namespace filemanager

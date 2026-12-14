#include "filemanager/navigation/navigation_controller.h"

#include "core/deferred_call.h"
#include "core/input/key_chord.h"
#include "core/input/key_symbols.h"
#include "filemanager/app/startup_path.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/interaction/file_interaction.h"
#include "filemanager/menus/file_menu_controller.h"
#include "filemanager/menus/menu_ids.h"
#include "filemanager/navigation/file_breadcrumbs.h"
#include "filemanager/navigation/path_autocomplete.h"
#include "filemanager/workspace/workspace_controller.h"
#include "ui/controls/input.h"
#include "wayland/native_data_transfer.h"
#include "wayland/toplevel_surface.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <linux/input-event-codes.h>
#include <utility>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace filemanager {
  namespace {
    void jumpHistory(
        filemanager::BrowserLocation current,
        std::vector<filemanager::BrowserLocation>& source,
        std::vector<filemanager::BrowserLocation>& destination,
        std::size_t steps,
        const std::function<void(filemanager::BrowserLocation)>& navigate
    ) {
      if (steps == 0 || steps > source.size())
        return;
      for (; steps > 0; --steps) {
        destination.push_back(std::move(current));
        current = std::move(source.back());
        source.pop_back();
      }
      navigate(std::move(current));
    }

  } // namespace

  NavigationController::NavigationController(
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
  )
      : m_tabs(tabs),
        m_workspace(workspace),
        m_settings(settings),
        m_menus(menus),
        m_wayland(wayland),
        m_dispatcher(dispatcher),
        m_transfer(transfer),
        m_lastInputSerial(inputSerial),
        m_alive(std::move(alive)),
        m_callbacks(std::move(callbacks)) {}

  void NavigationController::navigate(
      const std::filesystem::path& path,
      bool recordHistory,
      std::string_view revealName
  ) {
    auto& tab = activeTab();
    if (tab.hasActiveAdminSession()
        && (filemanager::isTrashTabPath(path)
            || filemanager::isNetworkTabPath(path)
            || !filemanager::smbServerHost(path.native()).empty())) {
      m_callbacks.status(
          filemanager::isTrashTabPath(path)
              ? "Wastebin is unavailable in Administrator Mode"
              : "Network browsing is unavailable in Administrator Mode"
      );
      return;
    }
    tab.session.setNextEnumerateUserInitiated(tab.hasActiveAdminSession());
    tab.session.navigate(path, recordHistory, revealName);
  }
  void NavigationController::navigateTrash() {
    if (activeTab().hasActiveAdminSession()) {
      m_callbacks.status("Wastebin is unavailable in Administrator Mode");
      return;
    }
    activeSession().navigateTrash();
  }
  void NavigationController::navigateLocation(
      filemanager::BrowserLocation location,
      bool recordHistory
  ) {
    if (!location.archiveDirectory) {
      navigate(location.path, recordHistory);
      return;
    }
    if (!activeTab().hasActiveAdminSession() && !activeTab().administratorBrowsing)
      activeSession().navigateLocation(std::move(location), recordHistory);
  }

  void NavigationController::navigateBack() { jumpBackHistory(1); }

  void NavigationController::navigateForward() { jumpForwardHistory(1); }

  void NavigationController::navigateUp() {
    const auto& session = activeSession();
    if (session.browsingRecent() || session.browsingNetwork())
      return;
    if (session.browsingSmbServer()) {
      navigate("network:/");
    } else if (session.browsingArchive() && !session.archiveDirectory()->empty()) {
      navigateLocation(
          {session.path(),
           std::filesystem::path(*session.archiveDirectory()).parent_path().native()}
      );
    } else if (
        !(session.browsingTrash() && session.path() == std::filesystem::path("trash:/"))
        && session.path().has_parent_path()
        && session.path().parent_path() != session.path()
    ) {
      navigate(session.path().parent_path());
    }
  }

  void NavigationController::jumpBackHistory(std::size_t steps) {
    auto& session = activeSession();
    jumpHistory(
        session.location(),
        session.backHistory(),
        session.forwardHistory(),
        steps,
        [this](auto location) { navigateLocation(std::move(location), false); }
    );
  }

  void NavigationController::jumpForwardHistory(std::size_t steps) {
    auto& session = activeSession();
    jumpHistory(
        session.location(),
        session.forwardHistory(),
        session.backHistory(),
        steps,
        [this](auto location) { navigateLocation(std::move(location), false); }
    );
  }

  void NavigationController::openHistoryMenu(bool forward, float x, float y) {
    const auto& history =
        forward ? activeSession().forwardHistory() : activeSession().backHistory();
    std::vector<ContextMenuControlEntry> entries;
    for (std::size_t i = 1; i <= history.size(); ++i) {
      const auto& location = history[history.size() - i];
      const auto label = location.archiveDirectory
          ? location.path.string() + " / " + *location.archiveDirectory
          : location.path.string();
      entries.push_back({.id = static_cast<int>(i), .label = label});
    }
    if (!entries.empty()) {
      m_menus.showPlacesMenu(std::move(entries), x, y, false, [this, forward](int id) {
        if (forward)
          jumpForwardHistory(static_cast<std::size_t>(id));
        else
          jumpBackHistory(static_cast<std::size_t>(id));
      });
    }
  }

  void NavigationController::closeLocationAutocomplete() {
    if (std::exchange(m_showingLocationSuggestions, false) && m_menus.hasOpenPopup())
      m_menus.closeAll();
  }

  bool NavigationController::acceptLocationAutocompleteTab() {
    if (!m_locationInput
        || !m_callbacks.surface()
        || activeTab().administratorBrowsing
        || activeTab().hasActiveAdminSession())
      return false;
    const auto input = m_locationInput->value();
    auto result = filemanager::completeDirectoryPath(input, g_get_home_dir());
    if (result.suggestions.empty())
      return false;
    if (result.suggestions.size() == 1 || result.commonPrefix.size() > input.size())
      m_locationInput->setValue(result.commonPrefix);
    if (result.suggestions.size() == 1)
      return true;

    float x = 0.0F, y = 0.0F;
    Node::absolutePosition(m_locationInput, x, y);
    std::vector<ContextMenuControlEntry> entries;
    entries.reserve(result.suggestions.size());
    for (std::size_t i = 0; i < result.suggestions.size(); ++i)
      entries.push_back({.id = static_cast<int>(i), .label = result.suggestions[i]});
    m_showingLocationSuggestions = true;
    m_menus.showPlacesMenu(
        std::move(entries),
        x,
        y + m_locationInput->height(),
        true,
        [this, suggestions = std::move(result.suggestions)](int id) {
          m_showingLocationSuggestions = false;
          setLocationEditMode(true);
          m_locationInput->setValue(suggestions.at(static_cast<std::size_t>(id)));
        }
    );
    return true;
  }
  bool NavigationController::openExternalPaths(
      bool reveal,
      const std::vector<std::filesystem::path>& paths,
      bool& reuseInitialTab,
      std::optional<std::size_t> index
  ) {
    using std::filesystem::path;
    std::vector<std::pair<path, std::vector<path>>> locations;
    for (const auto& item : paths) {
      const auto parent = reveal && item.has_relative_path() ? item.parent_path() : item;
      auto location =
          std::ranges::find_if(locations, [&](const auto& group) { return group.first == parent; });
      if (location == locations.end()) {
        if (!isExistingDirectory(parent))
          continue;
        location = locations.emplace(locations.end(), parent, std::vector<path>{});
      }
      if (reveal && item != parent)
        location->second.push_back(item);
    }
    if (locations.empty())
      return false;

    auto first = filemanager::kInvalidTabId;

    for (auto& [directory, items] : locations) {
      const auto id = std::exchange(reuseInitialTab, false)
          ? m_tabs.activeTabId()
          : m_tabs.openTab(directory, m_callbacks.directoryView(directory), false, index, false);
      if (first == filemanager::kInvalidTabId)
        first = id;
      if (index)
        ++*index;

      auto& tab = *m_tabs.findTab(id);
      tab.session.navigateLocation(directory, false, {}, {}, items);
      tab.itemsToSelectAfterLoad = std::move(items);
    }
    (void)m_tabs.activateTab(first);
    return true;
  }

  filemanager::AddressBarMenuController::Callbacks
  NavigationController::makeAddressBarMenuCallbacks() {
    using Context = filemanager::AddressBarMenuController::Context;
    return {
        .currentContext = [this] -> std::optional<Context> {
          if (!m_callbacks.windowOpen() || !m_callbacks.surface())
            return std::nullopt;
          return Context{
              activeTab().id,
              activeSession().location(),
              m_lastInputSerial,
              !m_menus.hasOpenPopup() && !m_callbacks.modalOpen()
          };
        },
        .listChildren =
            [this](const auto& parent, auto complete) {
              return activeSession().listChildDirectories(parent, std::move(complete));
            },
        .showPopup =
            [this](auto rows, const auto& trigger, auto serial, bool keyboard, auto activate) {
              m_menus.openAddressBarMenu(
                  std::move(rows),
                  trigger,
                  serial,
                  keyboard,
                  std::move(activate)
              );
            },
        .closePopup = [this] { m_menus.closeAddressBarMenu(); },
        .navigate =
            [this](const auto& child, bool smbShare) {
              if (smbShare) {
                openNetworkDestination({
                    .protocol = net::discovery::FilesystemProtocol::Smb,
                    .label = child.label,
                    .uri = child.target.path.native(),
                    .mountedPath = {},
                });
              } else {
                navigateLocation(child.target);
              }
            },
    };
  }

  void NavigationController::rebuildBreadcrumbs() {
    if (!m_addressBar)
      return;
    auto crumbs = filemanager::addressBarCrumbs(activeSession());
    if (crumbs != m_addressBar->crumbs()) {
      m_addressBarMenu.close();
      m_addressBar->setCrumbs(std::move(crumbs));
    }
  }
  void NavigationController::handleLocationInputAction(int id) {
    if (m_locationInput == nullptr)
      return;
    using namespace menu_id;
    switch (id) {
    case kLocationCut:
      m_locationInput->cutSelectedText();
      break;
    case kLocationCopy:
      (void)m_locationInput->copySelectedText();
      break;
    case kLocationPaste:
      pasteLocationFromClipboard();
      break;
    case kLocationSelectAll:
      m_locationInput->selectAll();
      break;
    default:
      break;
    }
  }

  void NavigationController::submitLocationInput(std::string value) {
    if (!filemanager::isSmbLocationInput(value)) {
      navigate(filemanager::expandHomePath(value, g_get_home_dir()));
      setLocationEditMode(false);
      return;
    }

    setLocationEditMode(false);
    if (activeTab().hasActiveAdminSession()) {
      m_callbacks.status("Network browsing is unavailable in Administrator Mode");
      return;
    }

    value.replace(0, 3, "smb");
    openNetworkDestination({
        .protocol = net::discovery::FilesystemProtocol::Smb,
        .label = "SMB location",
        .uri = std::move(value),
        .mountedPath = {},
    });
  }

  void NavigationController::setLocationEditMode(bool editing, bool preserveOutsideClickFocus) {
    m_addressBarMenu.close();
    ++m_locationEditGeneration;
    m_editingLocation = editing;
    if (!editing)
      closeLocationAutocomplete();
    const bool showPath =
        editing || m_settings.addressBarMode() == filemanager::AddressBarMode::FullPath;
    m_wayland.stopKeyRepeat();
    m_callbacks.clearTypeahead();
    if (m_addressBar != nullptr)
      m_addressBar->showPath(showPath);
    if (m_locationInput != nullptr && !editing)
      m_locationInput->setValue(filemanager::fileLocationText(activeSession().path()));
    if (editing && m_locationInput != nullptr) {
      m_locationInput->setValue(filemanager::fileLocationText(activeSession().path()));
      m_dispatcher.setFocus(m_locationInput->inputArea());
      m_locationInput->selectAll();
    } else if (
        (m_workspace.activeGrid() != nullptr)
        && (!preserveOutsideClickFocus
            || m_dispatcher.focusedArea()
                == (m_locationInput ? m_locationInput->inputArea() : nullptr))
    )
      m_dispatcher.setFocus(m_workspace.activeGrid()->focusArea());

    if (m_callbacks.surface() != nullptr)
      m_callbacks.surface()->requestLayout();
  }

  void NavigationController::deferCancelLocationEdit() {
    if (!m_editingLocation)
      return;
    const auto generation = m_locationEditGeneration;
    const std::weak_ptr<bool> alive = m_alive;
    DeferredCall::callLater([this, alive, generation] {
      const auto locked = alive.lock();
      if (locked
          && *locked
          && filemanager::locationEditCancelIsCurrent(
              m_editingLocation,
              m_locationEditGeneration,
              generation
          ))
        setLocationEditMode(false, true);
    });
  }

  void NavigationController::pasteLocationFromClipboard() {
    if (!m_callbacks.windowOpen()
        || !m_editingLocation
        || !m_locationInput
        || m_dispatcher.focusedArea() != m_locationInput->inputArea())
      return;

    const auto generation = m_locationEditGeneration;
    const auto original = m_locationInput->textInputState();
    auto onText = [this, alive = m_alive, generation, original](std::optional<std::string> text) {
      const auto locked = alive.lock();
      if (!locked
          || !*locked
          || !m_callbacks.windowOpen()
          || !m_editingLocation
          || generation != m_locationEditGeneration
          || !m_locationInput
          || m_dispatcher.focusedArea() != m_locationInput->inputArea())
        return;
      if (!text
          || text->empty()
          || text->contains('\0')
          || !g_utf8_validate(text->data(), static_cast<gssize>(text->size()), nullptr))
        return;

      const auto current = m_locationInput->textInputState();
      if (current.surroundingText != original.surroundingText
          || current.cursor != original.cursor
          || current.anchor != original.anchor)
        return;
      m_locationInput->textInputApplyEdit({.commitText = std::move(*text), .hasCommitText = true});
    };
    if (m_readLocationClipboardForTesting)
      m_readLocationClipboardForTesting(std::move(onText));
    else
      m_transfer.readTextSelection(std::move(onText));
  }

  void NavigationController::openLocationContextMenu(float x, float y, bool highlightOnOpen) {
    using namespace filemanager::menu_id;
    if (m_locationInput == nullptr)
      return;
    const bool selected = m_locationInput->hasTextSelection();
    const bool hasClipboardText = m_transfer.selectionOffersText();
    std::vector<ContextMenuControlEntry> entries{
        {.id = kLocationCut, .label = "Cut", .enabled = selected && !m_locationInput->readOnly()},
        {.id = kLocationCopy, .label = "Copy", .enabled = selected},
        {.id = kLocationPaste,
         .label = "Paste",
         .enabled = hasClipboardText && !m_locationInput->readOnly(),
         .actionIconNames = {"edit-paste-symbolic", "edit-paste"},
         .actionGlyph = "U+EA6F"},
        {.id = kLocationSelectAll,
         .label = "Select All",
         .enabled = !m_locationInput->value().empty()},
    };
    m_menus.openColumnHeaderMenu(std::move(entries), x, y, highlightOnOpen);
  }

  void NavigationController::openNetworkDestination(
      const net::discovery::FilesystemDestination& dest,
      std::function<bool()> stillSelected
  ) {
    if (!filemanager::smbServerHost(dest.uri).empty()) {
      navigate(dest.uri);
      return;
    }
    m_callbacks.status("Opening " + (dest.label.empty() ? dest.uri : dest.label) + "…");
    const auto request = ++m_destinationGeneration;
    const auto origin = m_tabs.activeTabId();
    const auto generation = activeSession().navigationGeneration();
    m_callbacks.openDestination(
        dest,
        [this,
         alive = m_alive,
         request,
         origin,
         generation,
         stillSelected = std::move(
             stillSelected
         )](std::optional<std::filesystem::path> localPath, const std::string& error) {
          const auto locked = alive.lock();
          if (!locked
              || !*locked
              || !m_callbacks.windowOpen()
              || request != m_destinationGeneration
              || (stillSelected && !stillSelected())
              || origin != m_tabs.activeTabId()
              || generation != activeSession().navigationGeneration())
            return;
          if (localPath.has_value() && !localPath->empty()) {
            navigateLocation(filemanager::BrowserLocation(*localPath));
          } else if (!error.empty()) {
            m_callbacks.status(error);
          } else {
            m_callbacks.status("Mount cancelled");
          }
        }
    );
  }

  std::unique_ptr<AddressBar> NavigationController::buildAddressBar() {
    auto addressBar = std::make_unique<filemanager::AddressBar>(filemanager::AddressBar::Actions{
        .navigate = [this](const auto& target) { navigateLocation(target); },
        .edit = [this] { setLocationEditMode(true); },
        .openMenu =
            [this](auto parent, auto serial) {
              if (m_addressBar)
                m_addressBarMenu.open(*m_addressBar, parent, serial);
            },
    });
    m_addressBar = addressBar.get();
    m_addressBar->setStyle(m_settings.addressBarStyle());
    m_locationInput = &addressBar->editor();
    m_locationInput->setValue(filemanager::fileLocationText(activeSession().path()));
    m_locationInput->setPlaceholder("Enter a folder path");
    // This standalone file-manager process does not share the shell's global Input clipboard.
    // Route text copies through the same Wayland clipboard writer used by its other copy actions.
    m_locationInput->setOnCopyText([this](std::string text) {
      m_callbacks.copyText(std::move(text));
    });
    const bool fullPath = m_settings.addressBarMode() == filemanager::AddressBarMode::FullPath;
    m_addressBar->showPath(fullPath);
    m_locationInput->setOnFocusGain([this] { m_editingLocation = true; });
    m_locationInput->setOnSubmit([this](const std::string& value) { submitLocationInput(value); });
    m_locationInput->setOnFocusLoss([this] { deferCancelLocationEdit(); });
    return addressBar;
  }
  bool NavigationController::handleEditorPointer(const PointerEvent& event) {
    if (m_editingLocation
        && m_locationInput != nullptr
        && m_callbacks.surface()
        && event.surface == m_callbacks.surface()->wlSurface()
        && event.type == PointerEvent::Type::Button
        && event.pressed
        && (event.button == BTN_LEFT || event.button == BTN_RIGHT)) {
      float inputX = 0.0F;
      float inputY = 0.0F;
      Node::absolutePosition(m_locationInput, inputX, inputY);
      if (filemanager::pointerOutsideRect(
              static_cast<float>(event.sx),
              static_cast<float>(event.sy),
              inputX,
              inputY,
              m_locationInput->width(),
              m_locationInput->height()
          ))
        deferCancelLocationEdit();
      else if (event.button == BTN_RIGHT && m_callbacks.surface()) {
        m_lastInputSerial = event.serial;
        openLocationContextMenu(static_cast<float>(event.sx), static_cast<float>(event.sy), false);
        return true;
      }
    }
    return false;
  }
  void NavigationController::handleEditorKey(
      const KeyboardEvent& event,
      std::uint32_t mods,
      KeyChord chord,
      bool locationShortcut
  ) {

    if (mods == 0U && KeySymbol::isTab(event.sym) && acceptLocationAutocompleteTab())
      return;
    if (locationShortcut) {
      if (!event.repeat)
        m_locationInput->selectAll();
    } else if (mods == 0U && KeySymbol::isEnter(event.sym)) {
      if (!event.repeat)
        submitLocationInput(m_locationInput->value());
    } else if (
        chord == KeyChord{XKB_KEY_v, KeyMod::Ctrl}
        || (mods == KeyMod::Shift && event.sym == XKB_KEY_Insert)
    ) {
      if (!event.repeat)
        pasteLocationFromClipboard();
    } else if (
        (mods == 0U && event.sym == XKB_KEY_Menu)
        || (mods == KeyMod::Shift && event.sym == XKB_KEY_F10)
    ) {
      if (!event.repeat) {
        m_wayland.stopKeyRepeat();
        float x = 0.0F;
        float y = 0.0F;
        Node::absolutePosition(m_locationInput, x, y);
        openLocationContextMenu(x + 12.0F, y + m_locationInput->height(), true);
      }
    } else {
      m_dispatcher.keyEvent(
          event.sym,
          event.utf32,
          event.modifiers,
          event.pressed,
          event.preedit,
          event.repeat
      );
    }
  }

  bool NavigationController::editorFocused() const {
    return m_locationInput
        && m_editingLocation
        && m_dispatcher.focusedArea() == m_locationInput->inputArea();
  }
  void NavigationController::detachUi() {
    ++m_locationEditGeneration;
    ++m_destinationGeneration;
    m_editingLocation = false;
    m_showingLocationSuggestions = false;
    m_addressBarMenu.close();
    m_addressBar = nullptr;
    m_locationInput = nullptr;
  }
  void NavigationController::syncLocationText(const std::filesystem::path& path) {
    if (m_locationInput)
      m_locationInput->setValue(fileLocationText(path));
  }
  void NavigationController::applyAddressPreferences(bool modeChanged, bool styleChanged) {
    if (modeChanged && !m_editingLocation && m_locationInput)
      setLocationEditMode(false, true);
    if (styleChanged && m_addressBar) {
      m_addressBarMenu.close();
      m_addressBar->setStyle(m_settings.addressBarStyle());
    }
  }
  bool NavigationController::canGoUp() const {
    const auto& session = activeSession();
    return session.path().has_parent_path()
        && session.path().parent_path() != session.path()
        && !session.browsingRecent()
        && (!session.browsingTrash() || session.path() != std::filesystem::path("trash:/"));
  }

  void NavigationController::openFolderWithMiddleClick(BrowserLocation target) {
    const auto action = m_settings.middleClickFolder();
    if (action == MiddleClickFolderAction::None)
      return;
    if (action == MiddleClickFolderAction::NewWindow) {
      if (!target.archiveDirectory
          && !activeTab().administratorBrowsing
          && !activeTab().hasActiveAdminSession()
          && m_callbacks.launchNewWindow)
        m_callbacks.launchNewWindow(target.path);
      return;
    }
    const bool activate = action == MiddleClickFolderAction::ForegroundTab;
    if (target.archiveDirectory) {
      const auto insertIndex =
          m_callbacks.newTabInsertIndex ? m_callbacks.newTabInsertIndex() : std::nullopt;
      (void)
          m_tabs.openTab(std::move(target), m_settings.loadDirectoryView(), activate, insertIndex);
    } else if (m_callbacks.openFolderInNewTab) {
      (void)m_callbacks.openFolderInNewTab(target.path, activate);
    }
  }

} // namespace filemanager

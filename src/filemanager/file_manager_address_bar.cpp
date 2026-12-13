#include "core/files/display_text.h"
#include "filemanager/file_manager.h"
#include "filemanager/file_sort.h"
#include "ui/controls/button.h"

#include <algorithm>
#include <utility>

void FileManager::cancelAddressBarListing() {
  if (auto cancel = std::exchange(m_cancelAddressBarListing, {})) {
    ++m_addressBarMenuGeneration;
    cancel();
  }
}

void FileManager::closeAddressBarMenu() {
  cancelAddressBarListing();
  ++m_addressBarMenuGeneration;
  m_menus.closeAddressBarMenu();
}

void FileManager::rebuildBreadcrumbs() {
  if (!m_addressBar)
    return;
  auto crumbs = filemanager::addressBarCrumbs(activeSession());
  if (crumbs != m_addressBar->crumbs()) {
    closeAddressBarMenu();
    m_addressBar->setCrumbs(std::move(crumbs));
  }
}

void FileManager::openAddressBarMenu(std::optional<std::size_t> parent, std::optional<std::uint32_t> pointerSerial) {
  if (!m_addressBar || !m_surface || !m_addressBar->menuTrigger(parent))
    return;
  closeAddressBarMenu();

  using Children = filemanager::DirectorySession::ChildDirectories;
  const auto& crumbs = m_addressBar->crumbs();
  const auto origin = activeTab().id;
  const auto location = activeSession().location();
  const auto generation = m_addressBarMenuGeneration;
  const auto serial = pointerSerial.value_or(m_lastInputSerial);
  const bool keyboard = !pointerSerial;
  const auto hiddenAncestors = m_addressBar->hiddenAncestors();
  const bool smbShares = parent && !filemanager::smbServerHost(crumbs[*parent].target.path.native()).empty();
  const std::weak_ptr<bool> alive = m_alive;

  auto show = [this, alive, parent, origin, location, generation, serial, keyboard, hiddenAncestors,
               smbShares](Children children, bool ok) {
    const auto life = alive.lock();
    if (!life || !*life || generation != m_addressBarMenuGeneration)
      return;
    m_cancelAddressBarListing = {};
    if (!m_windowOpen
        || !m_surface
        || !m_addressBar
        || origin != activeTab().id
        || location != activeSession().location()
        || serial != m_lastInputSerial
        || m_menus.hasOpenPopup()
        || m_modalDialog.isOpen()
        || (!parent && hiddenAncestors != m_addressBar->hiddenAncestors()))
      return;
    const auto* trigger = m_addressBar->menuTrigger(parent);
    if (!trigger)
      return;

    if (parent) {
      std::ranges::sort(children, [](const auto& left, const auto& right) {
        const auto leftKey = filemanager::fileSortKey(left.label);
        const auto rightKey = filemanager::fileSortKey(right.label);
        return leftKey != rightKey ? leftKey < rightKey : left.target.path < right.target.path;
      });
    }
    std::vector<ContextMenuControlEntry> rows;
    if (!ok || children.empty()) {
      rows.push_back({.id = -1, .label = ok ? "No folders" : "Could not list folders", .enabled = false});
    } else {
      for (std::size_t i = 0; i < children.size(); ++i) {
        const auto& child = children[i];
        rows.push_back(
            {.id = static_cast<int>(i),
             .label = filemanager::sanitizeFilenameForDisplay(child.label),
             .actionGlyph = "folder"}
        );
      }
    }
    m_menus.openAddressBarMenu(
        std::move(rows), *trigger, serial, keyboard,
        [this, origin, location, generation, smbShares, children = std::move(children)](int id) {
          if (generation != m_addressBarMenuGeneration
              || origin != activeTab().id
              || location != activeSession().location()
              || id < 0
              || static_cast<std::size_t>(id) >= children.size())
            return;
          const auto& child = children[static_cast<std::size_t>(id)];
          if (smbShares) {
            openNetworkDestination({
                .protocol = net::discovery::FilesystemProtocol::Smb,
                .label = child.label,
                .uri = child.target.path.native(),
                .mountedPath = {},
            });
          } else {
            navigateLocation(child.target);
          }
        }
    );
  };

  if (parent) {
    m_cancelAddressBarListing = activeSession().listChildDirectories(crumbs[*parent].target, std::move(show));
  } else {
    Children ancestors;
    for (std::size_t i = 0; i < hiddenAncestors; ++i)
      ancestors.push_back({crumbs[i].label, crumbs[i].target});
    show(std::move(ancestors), true);
  }
}

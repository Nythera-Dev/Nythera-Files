#include "filemanager/app/file_manager.h"

#include <utility>

filemanager::AddressBarMenuController::Callbacks FileManager::makeAddressBarMenuCallbacks() {
  using Context = filemanager::AddressBarMenuController::Context;
  return {
      .currentContext = [this] -> std::optional<Context> {
        if (!m_windowOpen || !m_surface)
          return std::nullopt;
        return Context{
            activeTab().id, activeSession().location(), m_lastInputSerial,
            !m_menus.hasOpenPopup() && !m_modalDialog.isOpen()
        };
      },
      .listChildren = [this](
                          const auto& parent, auto complete
                      ) { return activeSession().listChildDirectories(parent, std::move(complete)); },
      .showPopup = [this](
                       auto rows, const auto& trigger, auto serial, bool keyboard, auto activate
                   ) { m_menus.openAddressBarMenu(std::move(rows), trigger, serial, keyboard, std::move(activate)); },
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

void FileManager::rebuildBreadcrumbs() {
  if (!m_addressBar)
    return;
  auto crumbs = filemanager::addressBarCrumbs(activeSession());
  if (crumbs != m_addressBar->crumbs()) {
    m_addressBarMenu.close();
    m_addressBar->setCrumbs(std::move(crumbs));
  }
}

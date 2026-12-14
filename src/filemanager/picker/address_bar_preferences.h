#pragma once

#include "filemanager/config/file_manager_settings.h"
#include "filemanager/navigation/address_bar_menu_controller.h"

namespace filemanager::picker {

  inline bool syncAddressBarPreferences(
      AddressBar& bar,
      AddressBarMenuController& menu,
      const FileManagerSettings& settings,
      bool editing
  ) {
    const auto style = settings.addressBarStyle();
    const bool showPath = editing || settings.addressBarMode() == AddressBarMode::FullPath;
    if (bar.style() == style && bar.showingPath() == showPath)
      return false;
    menu.close();
    bar.setStyle(style);
    if (bar.showingPath() != showPath)
      bar.showPath(showPath);
    return true;
  }

} // namespace filemanager::picker

#pragma once

#include "filemanager/context_menu_layout.h"
#include "filemanager/dialogs/integration_dialog_controller.h"

namespace filemanager {
  class ContextMenuDialogController {
  public:
    ContextMenuDialogController(ModalDialogHost& host, FileManagerSettings& settings);
    void edit(ToplevelSurface* parent, context_menus::Menu menu, IntegrationDialogController::Save save);

  private:
    ModalDialogHost& m_host;
    FileManagerSettings& m_settings;
  };
} // namespace filemanager

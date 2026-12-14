#pragma once

#include "filemanager/dialogs/integration_dialog_controller.h"
#include "filemanager/menus/context_menu_layout.h"

namespace filemanager {
  class ContextMenuDialogController {
  public:
    ContextMenuDialogController(ModalDialogHost& host, FileManagerSettings& settings);
    void
    edit(ToplevelSurface* parent, context_menus::Menu menu, IntegrationDialogController::Save save);

  private:
    ModalDialogHost& m_host;
    FileManagerSettings& m_settings;
  };
} // namespace filemanager

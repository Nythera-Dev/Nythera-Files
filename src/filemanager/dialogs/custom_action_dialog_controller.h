#pragma once

#include "filemanager/dialogs/integration_dialog_controller.h"

#include <optional>
#include <string>

namespace filemanager {
  class CustomActionDialogController {
  public:
    CustomActionDialogController(ModalDialogHost& host, FileManagerSettings& settings);
    void edit(
        ToplevelSurface* parent,
        std::optional<std::string> id,
        IntegrationDialogController::Save save
    );
    void remove(ToplevelSurface* parent, std::string id, IntegrationDialogController::Save save);

  private:
    ModalDialogHost& m_host;
    FileManagerSettings& m_settings;
  };
} // namespace filemanager

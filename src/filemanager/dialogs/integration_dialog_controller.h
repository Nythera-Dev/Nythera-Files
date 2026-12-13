#pragma once

#include "filemanager/integrations/integration_preferences.h"

#include <functional>
#include <memory>

class ToplevelSurface;

namespace filemanager {
  class FileManagerSettings;
  class ModalDialogHost;

  class IntegrationDialogController {
  public:
    using Mutation = std::function<bool(FileManagerSettings&)>;
    using Save = std::function<bool(Mutation)>;

    IntegrationDialogController(ModalDialogHost& host, FileManagerSettings& settings);
    void editCustomTool(ToplevelSurface* parent, external_tools::Tool tool, Save save);
    void manageAssociations(ToplevelSurface* parent, Save save);
    void onPreferencesChanged();

  private:
    struct AssociationView;

    void scheduleRefresh(const std::shared_ptr<AssociationView>& view);
    void refreshAssociations(const std::shared_ptr<AssociationView>& view);

    ModalDialogHost& m_host;
    FileManagerSettings& m_settings;
    std::weak_ptr<AssociationView> m_associations;
  };
} // namespace filemanager

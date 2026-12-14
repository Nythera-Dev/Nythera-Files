#pragma once

#include <gio/gio.h>
#include <memory>
#include <string>
#include <vector>

namespace filemanager::application_associations {
  using App = std::shared_ptr<GAppInfo>;

  struct Choice {
    App app;
    bool compatible = false;
  };

  App installedApplication(const std::string& desktopId, bool requireUris = false);
  App systemDefault(const std::string& mime, bool requireUris = false);
  App effectiveDefault(
      const std::string& mime,
      const std::string& overrideId,
      bool requireUris = false
  );
  std::vector<Choice> applicationChoices(const std::string& mime);
} // namespace filemanager::application_associations

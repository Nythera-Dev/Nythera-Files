#include "filemanager/integrations/application_associations.h"

#include <gio/gdesktopappinfo.h>
#include <unordered_set>

namespace filemanager::application_associations {

  namespace {
    bool acceptsFiles(GAppInfo* app, bool requireUris) {
      return g_app_info_supports_uris(app) || (!requireUris && g_app_info_supports_files(app));
    }
  } // namespace

  App installedApplication(const std::string& desktopId, bool requireUris) {
    if (desktopId.empty())
      return {};
    const std::shared_ptr<GDesktopAppInfo> desktop(
        g_desktop_app_info_new(desktopId.c_str()),
        g_object_unref
    );
    if (!desktop
        || g_desktop_app_info_get_is_hidden(desktop.get())
        || !acceptsFiles(G_APP_INFO(desktop.get()), requireUris))
      return {};
    return App(desktop, G_APP_INFO(desktop.get()));
  }

  App systemDefault(const std::string& mime, bool requireUris) {
    if (mime.empty())
      return {};
    return App(g_app_info_get_default_for_type(mime.c_str(), requireUris), g_object_unref);
  }

  App effectiveDefault(const std::string& mime, const std::string& overrideId, bool requireUris) {
    if (auto app = installedApplication(overrideId, requireUris))
      return app;
    return systemDefault(mime, requireUris);
  }

  std::vector<Choice> applicationChoices(const std::string& mime) {
    std::vector<Choice> result;
    std::unordered_set<std::string> seen;
    const auto append = [&](App app, bool compatible) {
      const char* id = app ? g_app_info_get_id(app.get()) : nullptr;
      if (id
          && *id
          && g_app_info_should_show(app.get())
          && acceptsFiles(app.get(), false)
          && seen.emplace(id).second)
        result.push_back({std::move(app), compatible});
    };
    const auto appendList = [&](GList* apps, bool compatible) {
      for (auto* item = apps; item; item = item->next)
        append(App(G_APP_INFO(item->data), g_object_unref), compatible);
      g_list_free(apps);
    };
    if (!mime.empty()) {
      append(systemDefault(mime), true);
      appendList(g_app_info_get_recommended_for_type(mime.c_str()), true);
      appendList(g_app_info_get_all_for_type(mime.c_str()), true);
    }
    appendList(g_app_info_get_all(), false);
    return result;
  }
} // namespace filemanager::application_associations

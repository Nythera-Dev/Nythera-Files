#include "filemanager/integrations/document_templates.h"

#include "core/files/resource_paths.h"
#include "filemanager/menus/menu_ids.h"
#include "filemanager/operations/file_creation.h"

#include <algorithm>
#include <glib.h>

namespace filemanager::document_templates {
  namespace fs = std::filesystem;

  fs::path userDirectory() {
    const auto* configured = g_get_user_special_dir(G_USER_DIRECTORY_TEMPLATES);
    const fs::path home(g_get_home_dir());
    auto path = (configured ? fs::path(configured) : home / "Templates").lexically_normal();
    std::error_code error;
    const auto resolved = fs::weakly_canonical(path, error);
    std::error_code homeError;
    const auto resolvedHome = fs::weakly_canonical(home, homeError);
    if (!path.is_absolute()
        || error
        || homeError
        || resolved == resolvedHome
        || resolved == resolved.root_path())
      return {};
    return path;
  }

  fs::path ensureUserDirectory(std::error_code& error) {
    error.clear();
    const auto directory = userDirectory();
    if (!directory.empty())
      fs::create_directories(directory, error);
    return directory;
  }

  std::vector<Entry> bundled() {
    std::vector<Entry> entries{
        {menu_id::kCreateDocument,
         "Document…",
         paths::assetPath("templates/filemanager/office/blank.odt"),
         "New Document.odt",
         "application/vnd.oasis.opendocument.text"},
        {menu_id::kCreateSpreadsheet,
         "Spreadsheet…",
         paths::assetPath("templates/filemanager/office/blank.ods"),
         "New Spreadsheet.ods",
         "application/vnd.oasis.opendocument.spreadsheet"},
        {menu_id::kCreatePresentation,
         "Presentation…",
         paths::assetPath("templates/filemanager/office/blank.odp"),
         "New Presentation.odp",
         "application/vnd.oasis.opendocument.presentation"},
    };
    std::erase_if(entries, [](const auto& entry) {
      std::error_code error;
      return !fs::is_regular_file(entry.source, error);
    });
    return entries;
  }

  namespace {
    bool available(const fs::path& path) {
      const auto name = path.filename().string();
      if (name.empty() || name.starts_with('.') || !validFileName(name))
        return false;
      std::error_code error;
      return fs::is_regular_file(fs::symlink_status(path, error));
    }
  } // namespace

  std::vector<Entry> user() {
    std::vector<Entry> entries;
    const auto directory = userDirectory();
    if (directory.empty())
      return entries;
    std::error_code error;
    for (fs::directory_iterator it(directory, error), end; !error && it != end;
         it.increment(error)) {
      const auto& path = it->path();
      if (!available(path))
        continue;
      auto name = path.filename().string();
      g_autofree char* displayName = g_filename_display_name(name.c_str());
      entries.push_back({0, displayName, path, std::move(name), {}});
    }
    std::ranges::sort(entries, {}, &Entry::defaultName);
    return entries;
  }

  bool isUserTemplate(const fs::path& path) {
    return path.is_absolute() && path.parent_path() == userDirectory() && available(path);
  }
} // namespace filemanager::document_templates

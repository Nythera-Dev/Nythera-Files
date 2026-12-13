#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace filemanager::document_templates {
  struct Entry {
    int builtinMenuId = 0;
    std::string label;
    std::filesystem::path source;
    std::string defaultName;
    std::string mime;
  };

  std::filesystem::path userDirectory();
  // An empty path indicates that XDG user templates are disabled.
  std::filesystem::path ensureUserDirectory(std::error_code& error);
  std::vector<Entry> bundled();
  std::vector<Entry> user();
  bool isUserTemplate(const std::filesystem::path& path);
} // namespace filemanager::document_templates

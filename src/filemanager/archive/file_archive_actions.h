#pragma once

#include "filemanager/menus/menu_ids.h"

#include <string>
#include <vector>

struct FileEntry;

namespace filemanager {
  class BrowserTab;

  [[nodiscard]] bool
  canRouteArchive(const BrowserTab& tab, const FileEntry& entry, bool afterNativeFailure = false);
  [[nodiscard]] bool canBrowseArchive(const BrowserTab& tab, const FileEntry& entry);

  enum class ArchiveOpenRoute { File, Native, External };
  constexpr ArchiveOpenRoute archiveOpenRoute(bool native, bool preferExternal, bool external) {
    if (external && (preferExternal || !native))
      return ArchiveOpenRoute::External;
    return native ? ArchiveOpenRoute::Native : ArchiveOpenRoute::File;
  }

  struct ArchiveSelection {
    std::string baseName;
    bool canCompress = false;
    bool canExtract = false;
    bool canGzip = false;
    bool canZip = false;
    bool canTarGzip = false;
    bool canWriteHere = false;
  };
  ArchiveSelection archiveSelection(const BrowserTab& tab, const std::vector<std::string>& paths);
} // namespace filemanager

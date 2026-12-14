#pragma once

#include "filemanager/picker/portal.h"

#include <span>

namespace filemanager::picker {
  bool validBasename(std::string_view name);
  std::size_t chooserStemLength(std::string_view name, std::span<const FileFilter> filters);
  std::string applyChooserFilterExtension(
      std::string_view name,
      const FileFilter& active,
      std::span<const FileFilter> filters
  );
  std::string completeChooserSaveName(std::string_view name, const FileFilter& active);
  std::optional<std::size_t> matchingChooserFilter(
      std::string_view name,
      std::span<const FileFilter> filters,
      std::size_t active,
      bool allowWildcard = false
  );

  struct SaveTargets {
    std::vector<std::filesystem::path> paths;
    std::vector<std::filesystem::path> existing;
    bool operator==(const SaveTargets&) const = default;
  };

  // Filesystem queries can block. Run acceptance on a worker thread.
  SaveTargets
  prepareSave(const std::filesystem::path& directory, std::span<const std::string> names);
  std::vector<std::filesystem::path> prepareOpen(
      const std::filesystem::path& directory,
      std::span<const std::filesystem::path> selected,
      bool folders,
      bool multiple
  );
  std::string fileUri(const std::filesystem::path& path);
} // namespace filemanager::picker

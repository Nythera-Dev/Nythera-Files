// Filename and filter behaviour adapted from Luciole v1.0.0 (MIT). See LICENSE.luciole.
#include "filemanager/picker/chooser_policy.h"

#include <algorithm>
#include <format>
#include <gio/gio.h>
#include <limits>
#include <stdexcept>
#include <unordered_set>

namespace fs = std::filesystem;

namespace {
  std::size_t trailingExtensionLength(
      std::string_view name,
      std::span<const filemanager::picker::FileFilter> filters
  ) {
    if (name.empty() || name == "." || name == "..") {
      return 0;
    }
    std::size_t best = 0;
    for (const auto& filter : filters) {
      best = std::max(best, filter.matchedExtensionLength(name));
    }
    if (best > 0) {
      return best;
    }
    return filemanager::picker::knownExtensionLength(name);
  }
} // namespace

std::size_t
filemanager::picker::chooserStemLength(std::string_view name, std::span<const FileFilter> filters) {
  if (const std::size_t extLen = trailingExtensionLength(name, filters); extLen > 0) {
    return name.size() - extLen;
  }
  const auto dot = name.rfind('.');
  return dot != std::string_view::npos && dot > 0 && dot + 1 < name.size() ? dot : name.size();
}

std::string filemanager::picker::applyChooserFilterExtension(
    std::string_view name,
    const FileFilter& active,
    std::span<const FileFilter> filters
) {
  if (name.empty() || name == "." || name == "..") {
    return std::string(name);
  }
  const std::string ext = active.primaryExtension();
  if (ext.empty() || (active.matchedExtensionLength(name) > 0 && active.matches(name, nullptr))) {
    return std::string(name);
  }
  const std::size_t strip = name.ends_with('.') ? 1 : trailingExtensionLength(name, filters);
  return std::format("{}{}", name.substr(0, name.size() - strip), ext);
}

std::string
filemanager::picker::completeChooserSaveName(std::string_view name, const FileFilter& active) {
  if (name.empty()
      || name == "."
      || name == ".."
      || (!name.ends_with('.') && trailingExtensionLength(name, {}) > 0)) {
    return std::string(name);
  }
  const std::string ext = active.primaryExtension();
  if (ext.empty()) {
    return std::string(name);
  }
  const std::string_view stem = name.ends_with('.') ? name.substr(0, name.size() - 1) : name;
  return std::format("{}{}", stem, ext);
}

std::optional<std::size_t> filemanager::picker::matchingChooserFilter(
    std::string_view name,
    std::span<const FileFilter> filters,
    std::size_t active,
    bool allowWildcard
) {
  if (trailingExtensionLength(name, filters) == 0) {
    return std::nullopt;
  }
  if (active < filters.size()
      && filters[active].matches(name, nullptr)
      && !filters[active].primaryExtension().empty()) {
    return active;
  }
  std::optional<std::size_t> bestSpecific;
  std::optional<std::size_t> firstWildcard;
  std::size_t bestPatternCount = std::numeric_limits<std::size_t>::max();
  for (std::size_t i = 0; i < filters.size(); ++i) {
    if (!filters[i].matches(name, nullptr)) {
      continue;
    }
    if (!filters[i].primaryExtension().empty()) {
      if (const std::size_t count = filters[i].patternCount(); count < bestPatternCount) {
        bestPatternCount = count;
        bestSpecific = i;
      }
    } else if (allowWildcard && !firstWildcard) {
      firstWildcard = i;
    }
  }
  return bestSpecific ? bestSpecific : firstWildcard;
}

bool filemanager::picker::validBasename(std::string_view name) {
  return !name.empty()
      && name != "."
      && name != ".."
      && !name.contains('/')
      && !name.contains('\0');
}

namespace {
  fs::file_status checkedStatus(const fs::path& path) {
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (error && error != std::errc::no_such_file_or_directory)
      throw fs::filesystem_error("Could not inspect destination", path, error);
    return status;
  }
} // namespace

filemanager::picker::SaveTargets
filemanager::picker::prepareSave(const fs::path& directory, std::span<const std::string> names) {
  if (!directory.is_absolute() || !fs::is_directory(directory) || names.empty())
    throw std::runtime_error("Choose a destination folder.");
  std::unordered_set<std::string> reserved;
  for (const auto& name : names) {
    if (!validBasename(name))
      throw std::runtime_error("Each destination needs a valid filename.");
    reserved.insert(name);
  }

  std::unordered_set<std::string> seen;
  SaveTargets result;
  result.paths.reserve(names.size());
  for (const auto& name : names) {
    if (!seen.insert(name).second) {
      const auto stem = chooserStemLength(name, {});
      for (std::size_t suffix = 1;; ++suffix) {
        auto candidate = std::format("{}({}){}", name.substr(0, stem), suffix, name.substr(stem));
        if (reserved.contains(candidate) || fs::exists(checkedStatus(directory / candidate)))
          continue;
        result.paths.push_back(directory / candidate);
        reserved.insert(std::move(candidate));
        break;
      }
      continue;
    }

    const auto path = directory / name;
    const auto status = checkedStatus(path);
    if (fs::exists(status)) {
      if (!fs::is_regular_file(status) && !(fs::is_symlink(status) && fs::is_regular_file(path)))
        throw std::runtime_error("An existing destination is not a regular file.");
      result.existing.push_back(path);
    }
    result.paths.push_back(path);
  }
  return result;
}

std::vector<fs::path> filemanager::picker::prepareOpen(
    const fs::path& directory,
    std::span<const fs::path> selected,
    bool folders,
    bool multiple
) {
  if (selected.empty() && folders && directory.is_absolute() && fs::is_directory(directory))
    return {directory};
  if (selected.empty() || (!multiple && selected.size() != 1))
    throw std::runtime_error(folders ? "Choose a folder." : "Choose a file.");
  for (const auto& path : selected) {
    if (!path.is_absolute() || !(folders ? fs::is_directory(path) : fs::is_regular_file(path)))
      throw std::runtime_error(folders ? "Choose folders only." : "Choose regular files only.");
  }
  return {selected.begin(), selected.end()};
}

std::string filemanager::picker::fileUri(const fs::path& path) {
  g_autoptr(GFile) file = g_file_new_for_path(path.c_str());
  g_autofree char* uri = g_file_get_uri(file);
  return uri;
}

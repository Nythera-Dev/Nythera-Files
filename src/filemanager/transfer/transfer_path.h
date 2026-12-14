#pragma once

#include <filesystem>

namespace filemanager {

  [[nodiscard]] inline std::filesystem::path
  normalizeTransferPath(const std::filesystem::path& path) {
    if (path.empty())
      return {};
    auto normalized = path.lexically_normal();
    if (normalized.has_filename() && normalized.filename() == ".")
      normalized = normalized.parent_path();
    const auto text = normalized.string();
    if (text.size() > 1 && text.ends_with('/'))
      return std::filesystem::path(text.substr(0, text.size() - 1));
    return normalized;
  }

} // namespace filemanager

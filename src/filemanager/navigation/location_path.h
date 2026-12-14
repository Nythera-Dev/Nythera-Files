#pragma once

#include <filesystem>
#include <gio/gio.h>
#include <string>
#include <string_view>

namespace filemanager {

  [[nodiscard]] inline bool isRecentTabPath(const std::filesystem::path& path) {
    return path == "recent:" || path == "recent:/";
  }

  [[nodiscard]] inline bool isNetworkTabPath(const std::filesystem::path& path) {
    return path == "network:" || path == "network:/";
  }

  inline std::string smbServerHost(const std::string& uri) {
    if (!std::string_view(uri).starts_with("smb://"))
      return {};
    g_autoptr(GUri) parsed = g_uri_parse(uri.c_str(), G_URI_FLAGS_HAS_PASSWORD, nullptr);
    if (parsed == nullptr
        || g_uri_get_host(parsed) == nullptr
        || g_uri_get_password(parsed) != nullptr)
      return {};
    const std::string_view path(g_uri_get_path(parsed));
    if (path.empty() || path == "/")
      return g_uri_get_host(parsed);
    return {};
  }

  [[nodiscard]] inline bool isTrashTabPath(const std::filesystem::path& path) {
    return path == "trash:" || path.string().starts_with("trash:/");
  }

  [[nodiscard]] inline std::filesystem::path normalizeTabPath(const std::filesystem::path& path) {
    if (isRecentTabPath(path))
      return "recent:/";
    if (isNetworkTabPath(path))
      return "network:/";
    if (!smbServerHost(path.native()).empty())
      return path;
    if (path.empty() || isTrashTabPath(path))
      return path == "trash:" ? std::filesystem::path("trash:/") : path.lexically_normal();
    auto normalized = path.lexically_normal();
    if (normalized.filename().empty()
        && normalized.has_parent_path()
        && normalized != normalized.root_path())
      normalized = normalized.parent_path();
    return normalized;
  }

} // namespace filemanager

#pragma once

#include <filesystem>
#include <gio/gio.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace filemanager {
  struct FileBreadcrumb {
    std::string label;
    std::filesystem::path path;
  };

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
    if (parsed == nullptr || g_uri_get_host(parsed) == nullptr || g_uri_get_password(parsed) != nullptr)
      return {};
    const std::string_view path(g_uri_get_path(parsed));
    if (path.empty() || path == "/")
      return g_uri_get_host(parsed);
    return {};
  }

  inline std::filesystem::path smbGvfsMountRoot(const std::filesystem::path& path) {
    if (!path.is_absolute())
      return {};
    const auto gvfs = std::filesystem::path(g_get_user_runtime_dir()) / "gvfs";
    const auto relative = path.lexically_relative(gvfs);
    if (!relative.empty() && relative.begin()->native().starts_with("smb-share:"))
      return gvfs / *relative.begin();
    return {};
  }

  inline std::string fileLocationText(const std::filesystem::path& path) {
    if (!smbGvfsMountRoot(path).empty()) {
      g_autoptr(GFile) file = g_file_new_for_path(path.c_str());
      g_autofree gchar* uri = g_file_get_uri(file);
      if (uri != nullptr && std::string_view(uri).starts_with("smb://"))
        return uri;
    }
    return path.string();
  }

  inline std::vector<FileBreadcrumb> smbBreadcrumbs(
      const std::filesystem::path& path, const std::filesystem::path& mountRoot, const std::string& mountUri
  ) {
    if (!std::string_view(mountUri).starts_with("smb://"))
      return {};
    g_autoptr(GUri) uri = g_uri_parse(mountUri.c_str(), G_URI_FLAGS_HAS_PASSWORD, nullptr);
    if (uri == nullptr || g_uri_get_host(uri) == nullptr)
      return {};
    std::string host(g_uri_get_host(uri));
    if (host.ends_with(".local"))
      host.resize(host.size() - std::string_view(".local").size());
    auto share = std::string_view(g_uri_get_path(uri));
    if (!share.starts_with('/'))
      return {};
    share.remove_prefix(1);
    share = share.substr(0, share.find('/'));
    if (host.empty() || share.empty())
      return {};

    g_autofree gchar* serverUri = g_uri_join_with_user(
        G_URI_FLAGS_HAS_PASSWORD, "smb", g_uri_get_user(uri), nullptr, nullptr, g_uri_get_host(uri),
        g_uri_get_port(uri), "/", nullptr, nullptr
    );
    std::vector<FileBreadcrumb> crumbs{{std::move(host), serverUri}, {std::string(share), mountRoot}};
    auto current = mountRoot;
    for (const auto& part : path.lexically_relative(mountRoot)) {
      if (part.empty() || part == ".")
        continue;
      current /= part;
      crumbs.push_back({part.string(), current});
    }
    return crumbs;
  }

  inline std::vector<FileBreadcrumb> fileBreadcrumbs(const std::filesystem::path& path) {
    if (auto host = smbServerHost(path.native()); !host.empty())
      return {{std::move(host), path}};
    if (const auto mountRoot = smbGvfsMountRoot(path); !mountRoot.empty()) {
      auto crumbs = smbBreadcrumbs(path, mountRoot, fileLocationText(mountRoot));
      if (!crumbs.empty())
        return crumbs;
    }
    const bool trash = path == "trash:" || path.string().starts_with("trash:/");
    const bool recent = isRecentTabPath(path);
    if (recent)
      return {{"Recent", std::filesystem::path("recent:/")}};
    if (isNetworkTabPath(path))
      return {{"Network", std::filesystem::path("network:/")}};
    auto normalized = path.lexically_normal();
    std::filesystem::path current = trash ? std::filesystem::path("trash:/") : normalized.root_path();
    std::vector<FileBreadcrumb> crumbs;
    if (!current.empty())
      crumbs.push_back({trash ? "Wastebin" : "/", current});
    for (const auto& part : normalized.relative_path()) {
      // A trailing directory separator is an empty filesystem component, not a
      // destination. The URI scheme is likewise not a child of its virtual root.
      if (part.empty() || part == "." || (trash && part == "trash:"))
        continue;
      current /= part;
      crumbs.push_back({part.string(), current});
    }
    return crumbs;
  }
} // namespace filemanager

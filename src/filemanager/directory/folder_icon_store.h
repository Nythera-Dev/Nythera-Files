#pragma once

#include <filesystem>
#include <gio/gio.h>
#include <string>
#include <vector>

namespace filemanager::folder_icons {

  enum class StoragePreference { Local, Directory };

  struct IconAssociation {
    // Themed icons are stored by name. Image associations are stored as paths.
    std::string icon;
    bool themed = true;
    bool operator==(const IconAssociation&) const = default;
  };

  // Files-specific association storage and .directory compatibility. Calls are
  // synchronous and safe to invoke from a worker; callers should keep remote
  // filesystem I/O off the UI thread.
  class FolderIconStore {
  public:
    explicit FolderIconStore(std::filesystem::path databasePath = {});

    // Returns candidate associations in precedence order. For a symlink this
    // is its independent Local association, followed by its target's sidecar
    // and Local association. Missing image files remain represented here.
    [[nodiscard]] std::vector<IconAssociation> resolve(const std::filesystem::path& path) const;

    [[nodiscard]] bool
    set(const std::filesystem::path& path,
        const IconAssociation& association,
        StoragePreference preference,
        GError** error = nullptr);
    [[nodiscard]] bool restoreDefault(const std::filesystem::path& path, GError** error = nullptr);

    // Called only after a confirmed move/rename. Remaps association rows for
    // the path and descendants, and updates image references moved with them.
    [[nodiscard]] bool remapMovedPath(
        const std::filesystem::path& rawOld,
        const std::filesystem::path& rawNew,
        GError** error = nullptr
    );

    // Clears the bounded in-memory .directory cache, or one path's entry.
    void invalidate(const std::filesystem::path& path = {});

  private:
    std::filesystem::path m_databasePath;
  };

} // namespace filemanager::folder_icons

#pragma once

#include "filemanager/directory/folder_icon_store.h"

#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <optional>
#include <unordered_map>

namespace nythera::files {
  class WorkScheduler;
}

namespace filemanager::folder_icons {
  // Main-loop bridge for shared artwork consumers and the Properties editor.
  class FolderIconService : public std::enable_shared_from_this<FolderIconService> {
  public:
    using Read = std::function<void(std::vector<IconAssociation>)>;
    using Written = std::function<void(bool, std::string)>;

    FolderIconService(std::filesystem::path database, std::function<void()> changed);
    ~FolderIconService();

    void resolve(std::filesystem::path path, Read completed);
    void apply(
        std::filesystem::path path,
        std::optional<IconAssociation> association,
        StoragePreference preference,
        Written completed
    );
    void remap(std::filesystem::path oldPath, std::filesystem::path newPath);

  private:
    void startLookup(const std::filesystem::path& path);
    void watch(const std::filesystem::path& directory, GFileMonitor* monitor);
    void scheduleRefresh();
    void refresh();

    struct Watch {
      std::filesystem::path directory;
      GFileMonitor* monitor;
    };
    std::shared_ptr<FolderIconStore> m_store;
    std::shared_ptr<nythera::files::WorkScheduler> m_scheduler;
    std::function<void()> m_changed;
    std::unordered_map<std::filesystem::path, std::vector<Read>> m_pending;
    std::list<Watch> m_watches;
    std::filesystem::path m_database;
    GFileMonitor* m_databaseMonitor = nullptr;
    std::uint64_t m_generation = 0;
    guint m_refreshSource = 0;
  };
} // namespace filemanager::folder_icons

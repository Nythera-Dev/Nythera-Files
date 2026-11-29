#include "filemanager/performance_policy.h"

#include "core/files/storage_identity.h"

#include <algorithm>
#include <filesystem>
#include <gio/gio.h>
#include <unordered_set>

namespace filemanager {
  namespace {

    std::string homeWastebinLocation() {
      const char* dataHome = g_get_user_data_dir();
      if (dataHome && *dataHome)
        return (std::filesystem::path(dataHome) / "Trash").string();
      const char* home = g_get_home_dir();
      if (home && *home)
        return (std::filesystem::path(home) / ".local" / "share" / "Trash").string();
      return {};
    }

  } // namespace

  std::shared_ptr<nythera::files::WorkScheduler> applicationWorkScheduler() {
    static std::weak_ptr<nythera::files::WorkScheduler> existing;
    if (auto scheduler = existing.lock())
      return scheduler;
    auto scheduler = std::make_shared<nythera::files::WorkScheduler>();
    existing = scheduler;
    return scheduler;
  }

  bool usesScheduledTransferPool(FileOperationKind kind) noexcept {
    switch (kind) {
    case FileOperationKind::Copy:
    case FileOperationKind::Duplicate:
    case FileOperationKind::Move:
    case FileOperationKind::Compress:
    case FileOperationKind::Extract:
    case FileOperationKind::TrashToHome:
    case FileOperationKind::WastebinAutoCleanup:
      return true;
    default:
      return false;
    }
  }

  nythera::files::WorkPriority operationPriority(FileOperationKind kind) noexcept {
    if (kind == FileOperationKind::WastebinAutoCleanup)
      return nythera::files::WorkPriority::Background;
    return nythera::files::WorkPriority::Interactive;
  }

  std::vector<std::string> resolveOperationDrives(
      FileOperationKind kind, std::span<const std::string> sources, const std::string& destination,
      const StorageDriveResolver& resolver
  ) {
    std::vector<std::string> locations;
    locations.reserve(std::min<std::size_t>(sources.size(), 32) + 2);

    if (sources.size() > 32) {
      std::unordered_set<std::string> parentDirs;
      for (const auto& source : sources) {
        if (source.empty())
          continue;
        if (source.find("://") != std::string::npos) {
          if (source.starts_with("file://"))
            parentDirs.insert(source);
          continue;
        }
        const auto parent = std::filesystem::path(source).parent_path();
        const auto probe = parent.empty() ? source : parent.string();
        if (parentDirs.insert(probe).second)
          locations.push_back(probe);
      }
    } else {
      for (const auto& source : sources) {
        if (!source.empty())
          locations.push_back(source);
      }
    }

    if (!destination.empty())
      locations.push_back(destination);

    if (kind == FileOperationKind::TrashToHome || kind == FileOperationKind::WastebinAutoCleanup) {
      if (auto trash = homeWastebinLocation(); !trash.empty())
        locations.push_back(std::move(trash));
    }

    if (!resolver)
      return nythera::files::identifyContentionDrives(locations);

    std::vector<std::string> drives;
    std::unordered_set<std::string> seenLocations;
    seenLocations.reserve(locations.size());
    for (const auto& location : locations) {
      if (location.empty() || !seenLocations.insert(location).second)
        continue;
      auto drive = resolver(location);
      if (!drive.empty())
        drives.push_back(std::move(drive));
    }
    std::ranges::sort(drives);
    drives.erase(std::unique(drives.begin(), drives.end()), drives.end());
    return drives;
  }

} // namespace filemanager

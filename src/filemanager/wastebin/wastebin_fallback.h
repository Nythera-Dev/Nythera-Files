#pragma once

#include <cstdint>
#include <ctime>
#include <filesystem>
#include <functional>
#include <gio/gio.h>
#include <optional>
#include <string>

namespace filemanager::wastebin_fallback {

  enum class MountWastebinAttempt { NotApplicable, Unavailable, Failed, Moved };

  struct TrashFailureDiagnosis {
    bool eligibleForHomeFallback = false;
    bool sourcePermissionDenied = false;
    std::filesystem::path mountRoot;
    std::filesystem::path trashDirPath;
    std::string summary;
    std::string technicalDetail;
  };

  struct ReservedTrashEntry {
    std::string trashName;
    std::filesystem::path infoPath;
    std::filesystem::path filesPath;
  };

  [[nodiscard]] std::filesystem::path homeWastebinRoot();
  [[nodiscard]] std::filesystem::path mountRootForPath(const std::filesystem::path& path);
  [[nodiscard]] bool productionWastebinForbidden() noexcept;
  [[nodiscard]] bool
  validateIsolatedHomeWastebinRoot(const std::filesystem::path& trashRoot, std::string& reasonOut);
  [[nodiscard]] bool
  validateIsolatedTrashTarget(const std::filesystem::path& sourcePath, std::string& reasonOut);

  [[nodiscard]] TrashFailureDiagnosis diagnoseTrashFailure(
      const std::filesystem::path& sourcePath,
      const GError* gioError,
      MountWastebinAttempt attempt = MountWastebinAttempt::NotApplicable
  );

  MountWastebinAttempt retryInMountWastebin(
      const std::filesystem::path& sourcePath,
      GCancellable* cancellable,
      GError** error
  );
  bool trashInExistingMountWastebin(
      const std::filesystem::path& sourcePath,
      const std::filesystem::path& mountRoot,
      GCancellable* cancellable,
      GError** error
  );

  bool ensureHomeWastebinDirs(
      std::filesystem::path& rootOut,
      std::filesystem::path& infoDirOut,
      std::filesystem::path& filesDirOut,
      GError** error
  );

  [[nodiscard]] std::string encodeTrashInfoPath(const std::filesystem::path& absolutePath);
  [[nodiscard]] std::string formatTrashDeletionDate(std::time_t timestamp);

  bool reserveHomeTrashEntry(
      const std::filesystem::path& originalAbsolutePath,
      ReservedTrashEntry& out,
      GError** error
  );

  [[nodiscard]] std::optional<std::uint64_t> queryAvailableBytes(const std::filesystem::path& path);
  [[nodiscard]] std::string formatByteSize(std::uint64_t bytes);

  [[nodiscard]] int invokeTrashHook(const char* sourcePath) noexcept;

} // namespace filemanager::wastebin_fallback

void setWastebinAvailableSpaceHookForTesting(
    std::function<std::optional<std::uint64_t>(const char*)> hook
);
void setFileOperationTrashHookForTesting(std::function<int(const char*)> hook);

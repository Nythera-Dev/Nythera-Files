#pragma once

#include "filemanager/operations/file_operation_engine.h"
#include "filemanager/operations/file_operation_kind.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace filemanager::wastebin_operations {
  struct FallbackOffer {
    std::vector<std::string> sources;
    std::string mountPath;
    std::string trashDirectory;
    std::string diagnostic;
    bool sourcePermissionDenied = false;
  };
  // Optional provider seam for isolated tests. Production operations use GIO's
  // trash:// backend; callbacks receive trash URIs and native destination paths.
  struct Backend {
    std::function<bool(GCancellable*, std::vector<std::string>&, std::string&)> enumerateTopLevel;
    std::function<bool(const std::string&, GCancellable*, std::string&, std::string&)> originalPath;
    std::function<std::optional<std::uint64_t>(const char*)> availableSpace;
    // Return a filesystem error to reject this path, or zero to proceed with GIO.
    std::function<int(const char*)> trashError;
  };

  struct Result : file_operation_engine::Result {
    std::string customTitle;
    std::optional<std::size_t> requestedCount;
    std::size_t skippedEntries = 0;
    std::optional<FallbackOffer> trashFallback;
  };

  struct SmbTrashEntry {
    std::string uri;
    std::string originalPath;
    std::shared_ptr<GFileInfo> info;
  };

  [[nodiscard]] std::vector<SmbTrashEntry> listSmbTrashEntries(GCancellable* cancellable);
  [[nodiscard]] std::string smbTrashItemId(std::string_view leaf);

  Result execute(
      FileOperationKind kind,
      const std::vector<std::string>& sources,
      const std::string& destinationDirectory,
      const Backend& backend,
      const file_operation_engine::ConflictResolver& conflictResolver,
      const file_operation_engine::TransferCallbacks& transferCallbacks,
      GCancellable* cancellable,
      file_operation_engine::FileTransferPauseState* pause
  );

  struct ExpiredItem {
    std::string uri;
    std::optional<std::int64_t> deletedAtUnixSec;
  };

  struct AutoCleanupBackend {
    std::function<bool(GCancellable*, std::vector<ExpiredItem>&, std::string&)> listTopLevel;
    std::function<bool(const std::string& uri, GCancellable*, std::string&)> deleteItem;
  };

  struct AutoCleanupResult {
    bool ok = false;
    std::size_t inspected = 0;
    std::size_t removed = 0;
    std::size_t skippedMissingDate = 0;
    std::size_t failed = 0;
    std::string error;
  };

  [[nodiscard]] std::optional<std::int64_t> parseTrashDeletionDate(std::string_view text);

  AutoCleanupResult runAutoCleanup(
      int maxAgeDays,
      std::int64_t nowUnixSec,
      const AutoCleanupBackend& backend = {},
      GCancellable* cancellable = nullptr
  );

  struct AutoCleanupExecutionOptions {
    int maxAgeDays = 30;
    std::int64_t nowUnixSec = 0;
    std::int64_t minIntervalSec = 3600;
    bool ignoreCooldown = false;
    std::string policyToken;
    std::filesystem::path statePath;
    std::filesystem::path lockPath;
    AutoCleanupBackend backend;
  };

  struct AutoCleanupExecutionResult {
    bool ok = false;
    bool cancelled = false;
    bool deferred = false;
    std::string message;
    AutoCleanupResult autoCleanupResult;
  };

  AutoCleanupExecutionResult
  executeAutoCleanup(const AutoCleanupExecutionOptions& options, GCancellable* cancellable);

  Result executeLocked(
      FileOperationKind kind,
      const std::vector<std::string>& sources,
      const std::string& destinationDirectory,
      const std::filesystem::path& lockPath,
      const Backend& backend,
      const file_operation_engine::ConflictResolver& conflictResolver,
      const file_operation_engine::TransferCallbacks& transferCallbacks,
      GCancellable* cancellable,
      file_operation_engine::FileTransferPauseState* pause
  );
} // namespace filemanager::wastebin_operations

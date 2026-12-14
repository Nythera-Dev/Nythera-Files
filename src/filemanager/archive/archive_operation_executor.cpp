#include "filemanager/archive/archive_operation_executor.h"

#include <cstring>
#include <filesystem>
#include <utility>

namespace filemanager {
  ArchiveExecutionResult executeArchiveOperation(ArchiveExecutionRequest request) {
    ArchiveExecutionResult out;
    out.destination = std::move(request.destination);

#ifdef NYTHERA_FILES_ARCHIVES
    namespace archives = archive_backend;
    file_operation_engine::TransferMeasure progress;
    const auto checkpoint = [&](const std::function<void(bool)>& helper) {
      if (!request.pause->checkpoint(request.cancellable, [&](bool paused) {
            if (helper)
              helper(paused);
            if (request.transferCallbacks.acknowledgePause)
              request.transferCallbacks.acknowledgePause(paused);
          }))
        g_cancellable_cancel(request.cancellable);
    };
    const archives::Callbacks callbacks{
        .resolveConflict = std::move(request.conflictResolver),
        .checkpoint =
            [&] {
              if (request.transferCallbacks.boundary)
                request.transferCallbacks.boundary(progress.bytes);
              checkpoint({});
            },
        .progress =
            [&](std::uint64_t bytes, std::uint64_t items) {
              progress = {.bytes = bytes, .items = items};
              if (request.transferCallbacks.report)
                request.transferCallbacks.report(bytes, 0, items, 0, 0);
            },
        .password = [&] -> std::function<std::optional<std::string>(bool)> {
          if (request.password)
            return [&](bool retry) { return request.password(retry, request.cancellable); };
          if (request.fallbackPassword)
            return [&](bool retry) {
              return request.fallbackPassword(request.sources.front(), retry, request.cancellable);
            };
          return {};
        }(),
        .helperCheckpoint = checkpoint,
    };
    archives::Result archiveResult;
    if (request.kind == FileOperationKind::Compress) {
      std::vector<std::filesystem::path> sources(request.sources.begin(), request.sources.end());
      archiveResult = archives::compress(
          sources,
          out.destination,
          request.format,
          request.level,
          request.cancellable,
          callbacks,
          request.encryption
      );
      if (!request.encryption.password.empty()) {
        explicit_bzero(request.encryption.password.data(), request.encryption.password.size());
        request.encryption.password.clear();
      }
      if (!archiveResult.completedEntries.empty())
        out.destination = archiveResult.completedEntries.front().path;
    } else if (request.selection) {
      archiveResult = archives::extractSelected(
          *request.selection,
          out.destination,
          request.cancellable,
          callbacks
      );
    } else {
      archiveResult = archives::extract(
          request.sources.front(),
          out.destination,
          request.cancellable,
          callbacks,
          request.extraction
      );
    }
    out.skippedEntries = archiveResult.skippedEntries.size();
    out.processedMeasure = archiveResult.processedMeasure;
    static_cast<file_operation_engine::Result&>(out) = std::move(archiveResult);
#else
    if (!request.encryption.password.empty()) {
      explicit_bzero(request.encryption.password.data(), request.encryption.password.size());
      request.encryption.password.clear();
    }
    out.ok = false;
    out.message = "Archive support is disabled in this build.";
#endif
    return out;
  }
} // namespace filemanager

#pragma once

#include "filemanager/archive/archive_backend.h"
#include "filemanager/operations/file_operation_engine.h"
#include "filemanager/operations/file_operation_kind.h"

#include <cstddef>
#include <functional>
#include <gio/gio.h>
#include <optional>
#include <string>
#include <vector>

namespace filemanager {
  struct ArchiveExecutionRequest {
    FileOperationKind kind = FileOperationKind::Compress;
    const std::vector<std::string>& sources;
    std::string destination;
    archive_backend::Format format = archive_backend::Format::Zip;
    archive_backend::Level level = archive_backend::Level::Balanced;
    archive_backend::Extraction extraction = archive_backend::Extraction::Direct;
    std::optional<archive_backend::Selection> selection;
    archive_backend::EncryptionOptions encryption;
    std::function<std::optional<std::string>(bool, GCancellable*)> password;
    std::function<std::optional<std::string>(const std::string&, bool, GCancellable*)>
        fallbackPassword;
    file_operation_engine::ConflictResolver conflictResolver;
    file_operation_engine::TransferCallbacks transferCallbacks;
    file_operation_engine::FileTransferPauseState* pause = nullptr;
    GCancellable* cancellable = nullptr;
  };

  struct ArchiveExecutionResult : file_operation_engine::Result {
    std::size_t skippedEntries = 0;
    file_operation_engine::TransferMeasure processedMeasure;
    std::string destination;
  };

  ArchiveExecutionResult executeArchiveOperation(ArchiveExecutionRequest request);
} // namespace filemanager

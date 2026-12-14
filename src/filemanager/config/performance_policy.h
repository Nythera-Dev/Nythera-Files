#pragma once

#include "core/files/work_scheduler.h"
#include "filemanager/operations/file_operation_kind.h"

#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace filemanager {

  using StorageDriveResolver = std::function<std::string(const std::string& location)>;

  [[nodiscard]] std::shared_ptr<nythera::files::WorkScheduler> applicationWorkScheduler();

  [[nodiscard]] bool usesScheduledTransferPool(FileOperationKind kind) noexcept;

  [[nodiscard]] nythera::files::WorkPriority operationPriority(FileOperationKind kind) noexcept;

  [[nodiscard]] std::vector<std::string> resolveOperationDrives(
      FileOperationKind kind,
      std::span<const std::string> sources,
      const std::string& destination,
      const StorageDriveResolver& resolver = {}
  );

} // namespace filemanager

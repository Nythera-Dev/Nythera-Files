#pragma once

#include "filemanager/admin/admin_session_client.h"
#include "filemanager/operations/file_operation_engine.h"
#include "filemanager/operations/file_operation_kind.h"
#include "filemanager/properties/property_operations.h"

#include <functional>
#include <gio/gio.h>
#include <string>
#include <vector>

namespace filemanager {
  struct AdminOperationExecutionContext {
    FileOperationKind kind = FileOperationKind::Copy;
    const std::vector<std::string>& sources;
    std::string destination;
    file_operation_engine::TransferMeasure totalMeasure;
    file_operation_engine::TransferMeasure completedMeasure;
    std::function<std::vector<AdminServerFrame>()> waitForFrames;
    std::function<bool()> start;
    std::function<bool(bool)> pause;
    std::function<bool(std::uint64_t, const file_operation_engine::ConflictDecision&)>
        replyToConflict;
    file_operation_engine::ConflictResolver conflictResolver;
    file_operation_engine::TransferCallbacks transferCallbacks;
    std::function<bool()> pendingPause;
    std::function<void(bool)> onPaused;
    GCancellable* cancellable = nullptr;
  };

  struct AdminExecutionResult : file_operation_engine::Result {
    PropertyResult metadata;
    bool adminSkipSelected = false;
    bool outcomeUncertain = false;
    std::string customTitle;
    std::string destination;
    file_operation_engine::TransferMeasure totalMeasure;
    file_operation_engine::TransferMeasure completedMeasure;
  };

  AdminExecutionResult executeAdminOperation(AdminOperationExecutionContext context);
} // namespace filemanager

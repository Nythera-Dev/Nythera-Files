#include "filemanager/admin/admin_operation_executor.h"

#include <format>
#include <utility>

namespace filemanager {
  namespace {
    bool isTransferKind(FileOperationKind kind) {
      return kind == FileOperationKind::Copy
          || kind == FileOperationKind::Duplicate
          || kind == FileOperationKind::Move;
    }
  } // namespace

  AdminExecutionResult executeAdminOperation(AdminOperationExecutionContext context) {
    AdminExecutionResult result;
    result.destination = std::move(context.destination);
    result.totalMeasure = context.totalMeasure;
    result.completedMeasure = context.completedMeasure;

    if (context.start) {
      const bool pendingPause = context.pendingPause ? context.pendingPause() : false;
      if (context.start() && pendingPause && context.pause)
        (void)context.pause(true);
    }

    for (;;) {
      auto frames = context.waitForFrames();
      for (auto& frame : frames) {
        switch (frame.kind) {
        case AdminServerFrameKind::OpProgress:
          if (context.transferCallbacks.report) {
            context.transferCallbacks.report(
                frame.completedBytes,
                frame.totalBytes,
                frame.completedItems,
                frame.totalItems,
                frame.speed
            );
          }
          result.completedMeasure = {frame.completedBytes, frame.completedItems};
          result.totalMeasure = {frame.totalBytes, frame.totalItems};
          break;
        case AdminServerFrameKind::OpVerificationProgress:
          if (context.transferCallbacks.verificationProgress)
            context.transferCallbacks
                .verificationProgress(frame.verifying, frame.completedBytes, frame.totalBytes);
          break;
        case AdminServerFrameKind::OpVerificationResult:
          result.verification.push_back(std::move(frame.verification));
          break;
        case AdminServerFrameKind::OpFailedTransfer:
          result.failedTransfers.push_back(std::move(frame.failedTransfer));
          break;
        case AdminServerFrameKind::OpPaused:
          if (context.onPaused)
            context.onPaused(frame.paused);
          else if (context.transferCallbacks.acknowledgePause)
            context.transferCallbacks.acknowledgePause(frame.paused);
          break;
        case AdminServerFrameKind::OpConflict:
          if (!g_cancellable_is_cancelled(context.cancellable)) {
            const auto decision = context.conflictResolver
                ? context.conflictResolver(
                      frame.sourcePath,
                      frame.destinationPath,
                      frame.hasRemaining,
                      frame.conflictMetadata,
                      context.cancellable
                  )
                : file_operation_engine::ConflictDecision{};
            if (!g_cancellable_is_cancelled(context.cancellable)) {
              const bool replied = context.replyToConflict(frame.conflictId, decision);
              result.adminSkipSelected |= replied
                  && isTransferKind(context.kind)
                  && decision.action == file_operation_engine::ConflictAction::Skip;
            }
          }
          break;
        case AdminServerFrameKind::OpCompletedEntry:
          result.completedEntries.push_back(std::move(frame.completedEntry));
          break;
        case AdminServerFrameKind::OpMovedSource:
          result.movedSources.push_back(std::move(frame.sourcePath));
          break;
        case AdminServerFrameKind::OpResult:
          if (context.kind == FileOperationKind::Properties) {
            result.metadata = frame.properties.value_or(
                PropertyResult{
                    .cancelled = frame.status == AdminStatusCode::Cancelled,
                    .error = frame.detail
                }
            );
          }
          result.ok = frame.status == AdminStatusCode::Ok;
          result.cancelled = frame.status == AdminStatusCode::Cancelled;
          result.mutated = frame.mutated;
          result.message = std::move(frame.detail);
          result.customDescription = std::move(frame.customDescription);
          result.outcomeUncertain = frame.outcomeUncertain;
          if (frame.outcomeUncertain) {
            result.customTitle = std::string(operationName(context.kind)) + " outcome uncertain";
            result.customDescription = result.message;
          } else if (context.kind != FileOperationKind::Delete) {
            result.completedMeasure = {frame.completedBytes, frame.completedItems};
            result.totalMeasure = {frame.totalBytes, frame.totalItems};
          }
          if (result.customDescription.empty()) {
            if (context.kind == FileOperationKind::Delete
                && result.completedMeasure.items != context.sources.size()
                && (result.ok || result.completedMeasure.items > 0)) {
              result.customDescription = std::format(
                  "{} of {} selected items deleted",
                  result.completedMeasure.items,
                  context.sources.size()
              );
              if (!result.message.empty())
                result.customDescription += ". " + result.message;
            } else if (result.cancelled && !isTransferKind(context.kind)) {
              result.customDescription = result.message;
            }
          }
          if (result.ok && !frame.destinationPath.empty())
            result.destination = std::move(frame.destinationPath);
          return result;
        default:
          break;
        }
      }
    }
  }
} // namespace filemanager

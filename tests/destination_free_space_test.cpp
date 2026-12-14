#include "filemanager/admin/admin_helper_session.h"
#include "filemanager/admin/admin_session_client.h"
#include "filemanager/operations/file_operation_engine.h"
#include "filemanager/operations/file_operation_manager.h"
#include "filemanager/operations/fs_compat.h"
#include "filemanager/operations/job_view_reporter.h"
#include "filemanager/wastebin/wastebin_fallback.h"
#include "test_isolation.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <gio/gio.h>
#include <glib.h>
#include <linux/fs.h>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

void setFileOperationRenameNoReplaceHookForTesting(
    std::function<int(const char*, const char*)> hook
);
void setFileOperationRemoveEntryHookForTesting(std::function<int(const char*)> hook);
void setFileOperationAvailableSpaceHookForTesting(
    std::function<std::optional<std::uint64_t>(const char*)> hook
);
void setFileOperationCopyWriteHookForTesting(std::function<int(const char*, const char*)> hook);
void setWastebinAvailableSpaceHookForTesting(
    std::function<std::optional<std::uint64_t>(const char*)> hook
);

namespace {
  namespace fs = std::filesystem;
  namespace engine = filemanager::file_operation_engine;
  using namespace filemanager;

  struct HookResetGuard {
    ~HookResetGuard() {
      setFileOperationRenameNoReplaceHookForTesting({});
      setFileOperationRemoveEntryHookForTesting({});
      setFileOperationAvailableSpaceHookForTesting({});
      setFileOperationCopyWriteHookForTesting({});
      setWastebinAvailableSpaceHookForTesting({});
    }
  };

  void writeBytes(const fs::path& path, std::string_view data) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    out.close();
    TEST_CHECK(out.good());
  }

  std::string readBytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    TEST_CHECK(in.good());
    return {std::istreambuf_iterator<char>(in), {}};
  }

  bool hasStagingEntries(const fs::path& dir) {
    if (!fs::exists(dir))
      return false;
    return std::ranges::any_of(fs::directory_iterator(dir), [](const auto& entry) {
      const auto name = entry.path().filename().string();
      return name.starts_with(".nythera-partial-")
          || name.starts_with(".nythera-restore-")
          || name.starts_with(".nythera-trash-partial-");
    });
  }

  struct WaitState {
    GMainLoop* loop = nullptr;
    FileOperationManager* manager = nullptr;
    std::uint64_t id = 0;
    bool ok = false;
  };

  gboolean pollOperation(gpointer data) {
    auto* wait = static_cast<WaitState*>(data);
    for (const auto& op : wait->manager->operations()) {
      if (op.id == wait->id && op.finished) {
        wait->ok = op.succeeded;
        g_main_loop_quit(wait->loop);
        return G_SOURCE_REMOVE;
      }
    }
    return G_SOURCE_CONTINUE;
  }

  bool waitFor(FileOperationManager& manager, std::uint64_t id) {
    TEST_CHECK(id != 0);
    WaitState state{.loop = g_main_loop_new(nullptr, FALSE), .manager = &manager, .id = id};
    const guint timer = g_timeout_add(10, pollOperation, &state);
    (void)timer;
    g_main_loop_run(state.loop);
    g_main_loop_unref(state.loop);
    return state.ok;
  }

  FileOperationManager::Operation findOp(const FileOperationManager& manager, std::uint64_t id) {
    for (const auto& op : manager.operations()) {
      if (op.id == id)
        return op;
    }
    TEST_CHECK(false);
    return {};
  }

  template <typename Predicate> void pumpUntil(Predicate&& predicate, int timeoutMs = 5000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!predicate() && std::chrono::steady_clock::now() < deadline) {
      if (!g_main_context_iteration(nullptr, FALSE))
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    while (g_main_context_iteration(nullptr, FALSE)) {
    }
    TEST_CHECK(predicate());
  }

  struct InProcessHelperFixture {
    std::atomic<int> activeHelpers{0};
    std::atomic<int> totalSpawned{0};
    std::atomic<int> totalExited{0};

    AdminTransportLauncher makeLauncher(
        const AdminHelperSessionConfig& config = {.helperPid = 4242, .invokingUid = 1000}
    ) {
      return [this, config](GCancellable* cancellable) -> AdminTransportLaunchResult {
        AdminTransportLaunchResult out;
        if (g_cancellable_is_cancelled(cancellable) != FALSE) {
          out.cancelled = true;
          out.failureReason = AdminSessionFailureReason::AuthCancelled;
          return out;
        }
        int clientToHelper[2]{-1, -1};
        int helperToClient[2]{-1, -1};
        if (::pipe2(clientToHelper, O_CLOEXEC) != 0 || ::pipe2(helperToClient, O_CLOEXEC) != 0) {
          if (clientToHelper[0] >= 0) {
            ::close(clientToHelper[0]);
            ::close(clientToHelper[1]);
          }
          out.failureReason = AdminSessionFailureReason::TransportError;
          out.error = "pipe2 failed";
          return out;
        }
        struct PipeState {
          InProcessHelperFixture* owner = nullptr;
          int clientWriteFd = -1;
          int clientReadFd = -1;
          int helperInFd = -1;
          int helperOutFd = -1;
          std::mutex mutex;
          std::thread helperThread;
          int exitCode = 0;

          ~PipeState() {
            closeClientWrite();
            if (helperThread.joinable())
              helperThread.join();
            std::scoped_lock lock(mutex);
            if (clientReadFd >= 0)
              ::close(clientReadFd);
            if (helperInFd >= 0)
              ::close(helperInFd);
            if (helperOutFd >= 0)
              ::close(helperOutFd);
          }

          void closeClientWrite() {
            std::scoped_lock lock(mutex);
            if (clientWriteFd >= 0) {
              ::close(clientWriteFd);
              clientWriteFd = -1;
            }
          }

          int waitExit() {
            closeClientWrite();
            if (helperThread.joinable())
              helperThread.join();
            return exitCode;
          }
        };

        auto state = std::make_shared<PipeState>();
        state->owner = this;
        state->helperInFd = clientToHelper[0];
        state->clientWriteFd = clientToHelper[1];
        state->clientReadFd = helperToClient[0];
        state->helperOutFd = helperToClient[1];
        ++activeHelpers;
        ++totalSpawned;

        state->helperThread = std::thread([this, state, config] {
          const auto sessionRes =
              runAdminHelperSession(state->helperInFd, state->helperOutFd, config);
          state->exitCode = (sessionRes.handshakeCompleted
                             && (sessionRes.reason == AdminHelperSessionExitReason::CleanShutdown
                                 || sessionRes.reason == AdminHelperSessionExitReason::ClientEof))
              ? 0
              : 1;
          {
            std::scoped_lock lock(state->mutex);
            if (state->helperOutFd >= 0) {
              ::close(state->helperOutFd);
              state->helperOutFd = -1;
            }
            if (state->helperInFd >= 0) {
              ::close(state->helperInFd);
              state->helperInFd = -1;
            }
          }
          --activeHelpers;
          ++totalExited;
        });

        auto channel = std::make_unique<AdminTransportChannel>();
        channel->readFd = state->clientReadFd;
        channel->writeFd = state->clientWriteFd;
        channel->closeWrite = [state] { state->closeClientWrite(); };
        channel->abortTransport = [state] { state->closeClientWrite(); };
        channel->waitForExit = [state] { return state->waitExit(); };
        out.channel = std::move(channel);
        return out;
      };
    }
  };

  void testInsufficientCapacityTransfers(const fs::path& root) {
    HookResetGuard hooks;
    const auto srcDir = root / "insufficient-src";
    const auto dstDir = root / "insufficient-dst";
    fs::create_directories(srcDir);
    fs::create_directories(dstDir);

    const auto fileA = srcDir / "alpha.bin";
    const auto fileB = srcDir / "beta.bin";
    const std::string payloadA(2048, 'A');
    const std::string payloadB(2048, 'B');
    writeBytes(fileA, payloadA);
    writeBytes(fileB, payloadB);

    FileOperationManager manager;

    // 1. Single-file Copy rejected when available < required.
    setFileOperationAvailableSpaceHookForTesting([](const char*) -> std::optional<std::uint64_t> {
      return 1024;
    });
    const auto copyFailId = manager.copy({fileA.string()}, dstDir.string());
    TEST_CHECK(!waitFor(manager, copyFailId));
    const auto copyOp = findOp(manager, copyFailId);
    TEST_CHECK(copyOp.resultDescription.contains("Insufficient free space"));
    TEST_CHECK(copyOp.resultDescription.contains("2.0 KiB required"));
    TEST_CHECK(copyOp.resultDescription.contains("1.0 KiB available"));
    TEST_CHECK(!fs::exists(dstDir / "alpha.bin"));
    TEST_CHECK(!hasStagingEntries(dstDir));

    // 2. Duplicate rejected when available < required.
    const auto dupFailId = manager.duplicate({fileA.string()}, srcDir.string());
    TEST_CHECK(!waitFor(manager, dupFailId));
    TEST_CHECK(findOp(manager, dupFailId).resultDescription.contains("Insufficient free space"));
    TEST_CHECK(!fs::exists(srcDir / "alpha (copy).bin"));
    TEST_CHECK(!hasStagingEntries(srcDir));

    // 3. Direct-move fallback (EXDEV) rejected when available < required; source preserved.
    setFileOperationRenameNoReplaceHookForTesting([&](const char* src, const char* dst) -> int {
      if (src != nullptr && std::string(src) == fileA.string()) {
        errno = EXDEV;
        return -1;
      }
      return static_cast<int>(
          syscall(SYS_renameat2, AT_FDCWD, src, AT_FDCWD, dst, RENAME_NOREPLACE)
      );
    });
    const auto moveFallbackFailId = manager.move({fileA.string()}, dstDir.string());
    TEST_CHECK(!waitFor(manager, moveFallbackFailId));
    TEST_CHECK(
        findOp(manager, moveFallbackFailId).resultDescription.contains("Insufficient free space")
    );
    TEST_CHECK(readBytes(fileA) == payloadA);
    TEST_CHECK(!fs::exists(dstDir / "alpha.bin"));
    setFileOperationRenameNoReplaceHookForTesting({});

    // 4. Multi-file non-conflicting Copy [A, B] where each fits individually (2048 <= 3072)
    //    but combined (4096 > 3072) fails upfront before copying A.
    setFileOperationAvailableSpaceHookForTesting([](const char*) -> std::optional<std::uint64_t> {
      return 3072;
    });
    const auto batchFailId = manager.copy({fileA.string(), fileB.string()}, dstDir.string());
    TEST_CHECK(!waitFor(manager, batchFailId));
    const auto batchOp = findOp(manager, batchFailId);
    TEST_CHECK(batchOp.resultDescription.contains("Insufficient free space"));
    TEST_CHECK(batchOp.resultDescription.contains("4.0 KiB required"));
    TEST_CHECK(!fs::exists(dstDir / "alpha.bin"));
    TEST_CHECK(!fs::exists(dstDir / "beta.bin"));
    TEST_CHECK(!hasStagingEntries(dstDir));
  }

  void testConflictsMergesAndReplacementStaging(const fs::path& root) {
    HookResetGuard hooks;
    const auto srcDir = root / "conflict-src";
    const auto dstDir = root / "conflict-dst";
    fs::create_directories(srcDir);
    fs::create_directories(dstDir);

    const auto fileA = srcDir / "a.bin";
    const auto fileB = srcDir / "b.bin";
    const std::string payloadA(2048, 'A');
    const std::string payloadB(2048, 'B');
    const std::string existingB = "existing-b-keep";
    writeBytes(fileA, payloadA);
    writeBytes(fileB, payloadB);
    writeBytes(dstDir / "b.bin", existingB);

    // 1. [A, B] where B conflicts and is Skipped succeeds when available == 2048 (fits A).
    setFileOperationAvailableSpaceHookForTesting([](const char*) -> std::optional<std::uint64_t> {
      return 2048;
    });
    {
      FileOperationManager manager;
      manager.setConflictResolver(
          [&](const std::string& src, const std::string&, bool, const auto&, auto*) {
            TEST_CHECK(src == fileB.string());
            return FileOperationManager::ConflictDecision{
                .action = FileOperationManager::ConflictAction::Skip
            };
          }
      );
      const auto id = manager.copy({fileA.string(), fileB.string()}, dstDir.string());
      TEST_CHECK(waitFor(manager, id));
      TEST_CHECK(readBytes(dstDir / "a.bin") == payloadA);
      TEST_CHECK(readBytes(dstDir / "b.bin") == existingB);
    }

    // 2. Replace conflict requires full incoming payload during replacement staging;
    //    existing target must remain untouched when available < incoming size.
    const auto replaceSrc = srcDir / "rep.bin";
    const auto replaceDst = dstDir / "rep.bin";
    writeBytes(replaceSrc, std::string(2048, 'R'));
    writeBytes(replaceDst, std::string(2048, 'O'));
    setFileOperationAvailableSpaceHookForTesting([](const char*) -> std::optional<std::uint64_t> {
      return 1024;
    });
    {
      FileOperationManager manager;
      manager.setConflictResolver(
          [&](const std::string&, const std::string&, bool, const auto&, auto*) {
            return FileOperationManager::ConflictDecision{
                .action = FileOperationManager::ConflictAction::Replace
            };
          }
      );
      const auto id = manager.copy({replaceSrc.string()}, dstDir.string());
      TEST_CHECK(!waitFor(manager, id));
      TEST_CHECK(findOp(manager, id).resultDescription.contains("Insufficient free space"));
      TEST_CHECK(readBytes(replaceDst) == std::string(2048, 'O'));
      TEST_CHECK(!hasStagingEntries(dstDir));
    }

    // 3. Merged directory: large conflicting child is Skipped, smaller new child fits.
    const auto mergeSrc = srcDir / "merge-folder";
    const auto mergeDst = dstDir / "merge-folder";
    writeBytes(mergeSrc / "big.bin", std::string(4096, 'X'));
    writeBytes(mergeSrc / "small.bin", std::string(1024, 'Y'));
    writeBytes(mergeDst / "big.bin", "existing-big");
    setFileOperationAvailableSpaceHookForTesting([](const char*) -> std::optional<std::uint64_t> {
      return 1024;
    });
    {
      FileOperationManager manager;
      manager.setConflictResolver(
          [&](const std::string& src, const std::string&, bool, const auto&, auto*) {
            if (src == mergeSrc.string())
              return FileOperationManager::ConflictDecision{
                  .action = FileOperationManager::ConflictAction::Merge
              };
            return FileOperationManager::ConflictDecision{
                .action = FileOperationManager::ConflictAction::Skip
            };
          }
      );
      const auto id = manager.copy({mergeSrc.string()}, dstDir.string());
      TEST_CHECK(waitFor(manager, id));
      TEST_CHECK(readBytes(mergeDst / "small.bin") == std::string(1024, 'Y'));
      TEST_CHECK(readBytes(mergeDst / "big.bin") == "existing-big");
    }
  }

  void testSufficientCapacityAndNoPayloadCheckOnSameFsMoveOrRename(const fs::path& root) {
    HookResetGuard hooks;
    const auto srcDir = root / "sufficient-src";
    const auto dstDir = root / "sufficient-dst";
    fs::create_directories(srcDir);
    fs::create_directories(dstDir);

    const auto fileA = srcDir / "exact.bin";
    const std::string payload(1536, 'E');
    writeBytes(fileA, payload);

    FileOperationManager manager;

    // 1. Copy succeeds when available == required.
    setFileOperationAvailableSpaceHookForTesting([](const char*) -> std::optional<std::uint64_t> {
      return 1536;
    });
    TEST_CHECK(waitFor(manager, manager.copy({fileA.string()}, dstDir.string())));
    TEST_CHECK(readBytes(dstDir / "exact.bin") == payload);

    // 2. Duplicate succeeds when available >= required.
    TEST_CHECK(waitFor(manager, manager.duplicate({fileA.string()}, srcDir.string())));
    TEST_CHECK(readBytes(srcDir / "exact (copy).bin") == payload);

    // 3. Same-filesystem Move (non-conflicting & Replace) succeeds even with 0 available bytes.
    setFileOperationAvailableSpaceHookForTesting([](const char*) -> std::optional<std::uint64_t> {
      return 0;
    });
    const auto moveFile = srcDir / "samefs-move.bin";
    writeBytes(moveFile, payload);
    TEST_CHECK(waitFor(manager, manager.move({moveFile.string()}, dstDir.string())));
    TEST_CHECK(!fs::exists(moveFile));
    TEST_CHECK(readBytes(dstDir / "samefs-move.bin") == payload);

    // 4. Rename succeeds even with 0 available bytes.
    const auto renamedTarget = dstDir / "renamed.bin";
    TEST_CHECK(waitFor(
        manager,
        manager.rename((dstDir / "samefs-move.bin").string(), renamedTarget.string())
    ));
    TEST_CHECK(readBytes(renamedTarget) == payload);
  }

  void testConcurrentTransfersAndRuntimeOutOfSpace(const fs::path& root) {
    HookResetGuard hooks;
    const auto srcDir = root / "concurrent-src";
    const auto dstDir = root / "concurrent-dst";
    fs::create_directories(srcDir);
    fs::create_directories(dstDir);

    const auto file1 = srcDir / "one.bin";
    const auto file2 = srcDir / "two.bin";
    writeBytes(file1, std::string(4096, '1'));
    writeBytes(file2, std::string(4096, '2'));

    // 1. Concurrent transfers: first consumes available space; second observes fresh reduced
    // capacity.
    {
      std::atomic<std::uint64_t> available{4096};
      std::atomic<bool> firstEnteredCopy{false};
      std::atomic<bool> releaseFirst{false};

      setFileOperationAvailableSpaceHookForTesting(
          [&](const char*) -> std::optional<std::uint64_t> {
            return available.load(std::memory_order_acquire);
          }
      );
      setFileOperationCopyWriteHookForTesting([&](const char* src, const char*) -> int {
        if (src != nullptr && std::string(src) == file1.string()) {
          available.store(512, std::memory_order_release);
          firstEnteredCopy.store(true, std::memory_order_release);
          while (!releaseFirst.load(std::memory_order_acquire))
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return 0;
      });

      FileOperationManager manager;
      const auto id1 = manager.copy({file1.string()}, dstDir.string());
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (!firstEnteredCopy.load(std::memory_order_acquire)
             && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      TEST_CHECK(firstEnteredCopy.load(std::memory_order_acquire));

      const auto id2 = manager.copy({file2.string()}, dstDir.string());
      releaseFirst.store(true, std::memory_order_release);

      TEST_CHECK(waitFor(manager, id1));
      TEST_CHECK(!waitFor(manager, id2));
      const auto op2 = findOp(manager, id2);
      TEST_CHECK(op2.resultDescription.contains("Insufficient free space"));
      TEST_CHECK(op2.resultDescription.contains("512 B available"));
      TEST_CHECK(readBytes(dstDir / "one.bin") == std::string(4096, '1'));
      TEST_CHECK(!fs::exists(dstDir / "two.bin"));
      TEST_CHECK(!hasStagingEntries(dstDir));
    }

    // 2. Runtime ENOSPC during Copy with Replace preserves existing destination, source, and cleans
    // up staging.
    {
      setFileOperationAvailableSpaceHookForTesting([](const char*) -> std::optional<std::uint64_t> {
        return 256;
      });
      const auto existingTarget = dstDir / "two.bin";
      writeBytes(existingTarget, "keep-existing-target");

      // First preflight sees plenty of space (8192); runtime copyWrite fails with ENOSPC,
      // then post-cleanup fresh query returns 256.
      std::atomic<int> spaceQueries{0};
      setFileOperationAvailableSpaceHookForTesting(
          [&](const char*) -> std::optional<std::uint64_t> {
            return spaceQueries.fetch_add(1, std::memory_order_relaxed) == 0 ? 8192 : 256;
          }
      );
      setFileOperationCopyWriteHookForTesting([](const char*, const char*) -> int {
        return ENOSPC;
      });

      FileOperationManager manager;
      manager.setConflictResolver([](const auto&, const auto&, bool, const auto&, auto*) {
        return FileOperationManager::ConflictDecision{
            .action = FileOperationManager::ConflictAction::Replace
        };
      });
      const auto id = manager.copy({file2.string()}, dstDir.string());
      TEST_CHECK(!waitFor(manager, id));
      const auto op = findOp(manager, id);
      TEST_CHECK(op.resultDescription.contains("Insufficient free space"));
      TEST_CHECK(op.resultDescription.contains("4.0 KiB required"));
      TEST_CHECK(op.resultDescription.contains("256 B available"));
      TEST_CHECK(readBytes(existingTarget) == "keep-existing-target");
      TEST_CHECK(readBytes(file2) == std::string(4096, '2'));
      TEST_CHECK(!hasStagingEntries(dstDir));
    }
  }

  void testAdministratorModeSubprocess(const fs::path& root) {
    HookResetGuard hooks;
    const auto srcDir = root / "admin-subproc-src";
    const auto dstDir = root / "admin-subproc-dst";
    fs::create_directories(srcDir);
    fs::create_directories(dstDir);

    const auto realAvail = fs_compat::queryAvailableBytes(dstDir);
    TEST_CHECK(realAvail.has_value());
    constexpr std::uint64_t kExtraBytes = 64ULL * 1024ULL * 1024ULL * 1024ULL;
    const auto maxOffT = static_cast<std::uint64_t>(std::numeric_limits<off_t>::max());
    const std::uint64_t requiredBytes =
        (*realAvail <= maxOffT - kExtraBytes) ? (*realAvail + kExtraBytes) : maxOffT;
    TEST_CHECK(requiredBytes > *realAvail);

    const auto sparseFile = srcDir / "oversized-sparse.bin";
    {
      const int fd = ::open(sparseFile.c_str(), O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0644);
      TEST_CHECK(fd >= 0);
      const int rc = ::ftruncate(fd, static_cast<off_t>(requiredBytes));
      ::close(fd);
      TEST_CHECK(rc == 0);
    }

    struct SubprocessPipeState {
      pid_t childPid = -1;
      int clientWriteFd = -1;
      int clientReadFd = -1;
      std::mutex mutex;
      bool waited = false;
      int exitStatus = -1;

      ~SubprocessPipeState() {
        closeClientWrite();
        (void)waitForExit();
        std::scoped_lock lock(mutex);
        if (clientReadFd >= 0) {
          ::close(clientReadFd);
          clientReadFd = -1;
        }
      }

      void closeClientWrite() {
        std::scoped_lock lock(mutex);
        if (clientWriteFd >= 0) {
          ::close(clientWriteFd);
          clientWriteFd = -1;
        }
      }

      void abortTransport() {
        closeClientWrite();
        if (childPid > 0)
          ::kill(childPid, SIGTERM);
      }

      int waitForExit() {
        closeClientWrite();
        std::scoped_lock lock(mutex);
        if (!waited && childPid > 0) {
          int status = 0;
          while (::waitpid(childPid, &status, 0) < 0 && errno == EINTR) {
          }
          waited = true;
          exitStatus = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
        }
        return exitStatus;
      }
    };

    std::shared_ptr<SubprocessPipeState> procState;
    AdminTransportLauncher launcher = [&](GCancellable* cancellable) -> AdminTransportLaunchResult {
      AdminTransportLaunchResult out;
      if (g_cancellable_is_cancelled(cancellable) != FALSE) {
        out.cancelled = true;
        out.failureReason = AdminSessionFailureReason::AuthCancelled;
        return out;
      }
      int clientToHelper[2]{-1, -1};
      int helperToClient[2]{-1, -1};
      if (::pipe2(clientToHelper, O_CLOEXEC) != 0 || ::pipe2(helperToClient, O_CLOEXEC) != 0) {
        if (clientToHelper[0] >= 0) {
          ::close(clientToHelper[0]);
          ::close(clientToHelper[1]);
        }
        out.failureReason = AdminSessionFailureReason::TransportError;
        out.error = "pipe2 failed";
        return out;
      }
      const pid_t pid = ::fork();
      TEST_CHECK(pid >= 0);
      if (pid == 0) {
        ::close(clientToHelper[1]);
        ::close(helperToClient[0]);
        AdminHelperSessionConfig config;
        config.helperPid = static_cast<std::uint32_t>(::getpid());
        config.invokingUid = ::getuid();
        config.handshakeTimeoutMs = 5000;
        config.creationUmask = static_cast<mode_t>(0022);
        const auto outcome = runAdminHelperSession(clientToHelper[0], helperToClient[1], config);
        ::close(clientToHelper[0]);
        ::close(helperToClient[1]);
        const bool clean = outcome.handshakeCompleted
            && (outcome.reason == AdminHelperSessionExitReason::CleanShutdown
                || outcome.reason == AdminHelperSessionExitReason::ClientEof);
        ::_exit(clean ? 0 : 1);
      }
      ::close(clientToHelper[0]);
      ::close(helperToClient[1]);

      procState = std::make_shared<SubprocessPipeState>();
      procState->childPid = pid;
      procState->clientWriteFd = clientToHelper[1];
      procState->clientReadFd = helperToClient[0];

      auto channel = std::make_unique<AdminTransportChannel>();
      channel->readFd = procState->clientReadFd;
      channel->writeFd = procState->clientWriteFd;
      channel->closeWrite = [procState] { procState->closeClientWrite(); };
      channel->abortTransport = [procState] { procState->abortTransport(); };
      channel->waitForExit = [procState] { return procState->waitForExit(); };
      out.channel = std::move(channel);
      return out;
    };

    auto alive = std::make_shared<bool>(true);
    AdminSessionClient client(TabId{2}, alive);
    client.setTransportLauncher(std::move(launcher));
    bool authenticated = false;
    client.startSessionAsync([&](bool ok, const AdminSessionStatus&) { authenticated = ok; });
    pumpUntil([&] { return authenticated && client.isActive(); });

    FileOperationManager manager;
    FileOperationManager::AdminOperationContext adminCtx{
        .origin =
            {.tabId = TabId{2},
             .sessionGeneration = client.sessionGeneration(),
             .navigation = 1,
             .directory = dstDir},
        .session = client,
        .active = true,
        .canMutate = true,
    };

    // 1. Subprocess helper rejects oversized sparse Copy via real statvfs without any test hook.
    const auto failId = manager.copy({sparseFile.string()}, dstDir.string(), adminCtx);
    TEST_CHECK(!waitFor(manager, failId));
    const auto failOp = findOp(manager, failId);
    TEST_CHECK(failOp.resultDescription.contains("Insufficient free space"));
    TEST_CHECK(failOp.resultDescription.contains(
        fs_compat::formatCapacityBytes(requiredBytes) + " required"
    ));
    TEST_CHECK(failOp.resultDescription.contains("available"));
    TEST_CHECK(!fs::exists(dstDir / "oversized-sparse.bin"));
    TEST_CHECK(!hasStagingEntries(dstDir));
    TEST_CHECK(fs::exists(sparseFile));

    // 2. Subprocess helper allows same-fs Move of the same oversized sparse file without payload
    // check.
    const auto moveId = manager.move({sparseFile.string()}, dstDir.string(), adminCtx);
    TEST_CHECK(waitFor(manager, moveId));
    TEST_CHECK(!fs::exists(sparseFile));
    TEST_CHECK(fs::exists(dstDir / "oversized-sparse.bin"));

    client.shutdown();
    TEST_CHECK(procState != nullptr);
    TEST_CHECK(procState->waitForExit() == 0);
  }

  void testAdministratorMode(const fs::path& root) {
    HookResetGuard hooks;
    const auto srcDir = root / "admin-src";
    const auto dstDir = root / "admin-dst";
    fs::create_directories(srcDir);
    fs::create_directories(dstDir);

    const auto srcFile = srcDir / "protected.bin";
    const std::string payload(2048, 'P');
    writeBytes(srcFile, payload);

    InProcessHelperFixture fixture;
    auto alive = std::make_shared<bool>(true);
    AdminSessionClient client(TabId{1}, alive);
    client.setTransportLauncher(fixture.makeLauncher());
    bool authenticated = false;
    client.startSessionAsync([&](bool ok, const AdminSessionStatus&) { authenticated = ok; });
    pumpUntil([&] { return authenticated && client.isActive(); });

    FileOperationManager manager;
    FileOperationManager::AdminOperationContext adminCtx{
        .origin =
            {.tabId = TabId{1},
             .sessionGeneration = client.sessionGeneration(),
             .navigation = 1,
             .directory = dstDir},
        .session = client,
        .active = true,
        .canMutate = true,
    };

    // 1. Admin Copy fails on insufficient destination space.
    setFileOperationAvailableSpaceHookForTesting([](const char*) -> std::optional<std::uint64_t> {
      return 512;
    });
    const auto adminFailId = manager.copy({srcFile.string()}, dstDir.string(), adminCtx);
    TEST_CHECK(!waitFor(manager, adminFailId));
    const auto failOp = findOp(manager, adminFailId);
    TEST_CHECK(failOp.resultDescription.contains("Insufficient free space"));
    TEST_CHECK(failOp.resultDescription.contains("2.0 KiB required"));
    TEST_CHECK(failOp.resultDescription.contains("512 B available"));
    TEST_CHECK(!fs::exists(dstDir / "protected.bin"));

    // 2. Admin Copy succeeds when space is sufficient.
    setFileOperationAvailableSpaceHookForTesting([](const char*) -> std::optional<std::uint64_t> {
      return 4096;
    });
    const auto adminCopyOkId = manager.copy({srcFile.string()}, dstDir.string(), adminCtx);
    TEST_CHECK(waitFor(manager, adminCopyOkId));
    TEST_CHECK(readBytes(dstDir / "protected.bin") == payload);

    // 3. Admin same-fs Move succeeds even when available == 0.
    setFileOperationAvailableSpaceHookForTesting([](const char*) -> std::optional<std::uint64_t> {
      return 0;
    });
    const auto moveSrc = srcDir / "admin-move.bin";
    writeBytes(moveSrc, payload);
    const auto adminMoveOkId = manager.move({moveSrc.string()}, dstDir.string(), adminCtx);
    TEST_CHECK(waitFor(manager, adminMoveOkId));
    TEST_CHECK(!fs::exists(moveSrc));
    TEST_CHECK(readBytes(dstDir / "admin-move.bin") == payload);

    client.shutdown();
    pumpUntil([&] { return fixture.activeHelpers.load() == 0; });
  }

  void testWastebinCopyPaths(const fs::path& root) {
    HookResetGuard hooks;
    const auto isolatedXdg = root / "wastebin-xdg";
    const auto trashBacking = root / "wastebin-backing";
    const auto restoreDest = root / "wastebin-restore-dest";
    fs::create_directories(isolatedXdg);
    fs::create_directories(trashBacking);
    fs::create_directories(restoreDest);
    nythera::test::ScopedEnvVar xdgGuard("XDG_DATA_HOME", isolatedXdg.string());

    // 1. Wastebin Restore (EXDEV copy fallback + Replace) fails when insufficient space and
    // restores backup.
    const auto trashItem = trashBacking / "item.bin";
    const auto restoreTarget = restoreDest / "item.bin";
    writeBytes(trashItem, std::string(2048, 'W'));
    writeBytes(restoreTarget, "existing-restore-target");

    FileOperationManager::WastebinBackend backend;
    backend.originalPath =
        [&](const std::string& uri, GCancellable*, std::string& outPath, std::string&) {
          if (uri == "mocktrash://item") {
            outPath = restoreTarget.string();
            return true;
          }
          return false;
        };
    FileOperationManager manager({}, backend);
    manager.setConflictResolver([](const auto&, const auto&, bool, const auto&, auto*) {
      return FileOperationManager::ConflictDecision{
          .action = FileOperationManager::ConflictAction::Replace
      };
    });

    setFileOperationRenameNoReplaceHookForTesting([&](const char* src, const char* dst) -> int {
      if (src != nullptr && std::string(src) == trashItem.string()) {
        errno = EXDEV;
        return -1;
      }
      return static_cast<int>(
          syscall(SYS_renameat2, AT_FDCWD, src, AT_FDCWD, dst, RENAME_NOREPLACE)
      );
    });
    setFileOperationAvailableSpaceHookForTesting([](const char*) -> std::optional<std::uint64_t> {
      return 512;
    });

    const auto restoreFailId = manager.restore({trashItem.string()});
    // Wait: restore() checks isTrashUri unless backend.originalPath is set; use mocktrash:// URI
    // via a backend that resolves to local path? Note gioMoveWithBackup inspects GFile* from
    // g_file_new_for_uri. Let's use file:// URI for trashItem so GFile points to trashItem while
    // backend.originalPath maps it.
    (void)restoreFailId;

    FileOperationManager::WastebinBackend fileBackend;
    const std::string trashUri = "file://" + trashItem.string();
    fileBackend.originalPath =
        [&](const std::string& uri, GCancellable*, std::string& outPath, std::string&) {
          if (uri == trashUri) {
            outPath = restoreTarget.string();
            return true;
          }
          return false;
        };
    FileOperationManager restoreMgr({}, fileBackend);
    restoreMgr.setConflictResolver([](const auto&, const auto&, bool, const auto&, auto*) {
      return FileOperationManager::ConflictDecision{
          .action = FileOperationManager::ConflictAction::Replace
      };
    });

    const auto rFail = restoreMgr.restore({trashUri});
    TEST_CHECK(!waitFor(restoreMgr, rFail));
    const auto rFailOp = findOp(restoreMgr, rFail);
    TEST_CHECK(rFailOp.resultDescription.contains("Insufficient free space"));
    TEST_CHECK(readBytes(restoreTarget) == "existing-restore-target");
    TEST_CHECK(readBytes(trashItem) == std::string(2048, 'W'));
    TEST_CHECK(!hasStagingEntries(restoreDest));

    // 2. Wastebin Restore succeeds via EXDEV copy fallback when space is sufficient.
    setFileOperationAvailableSpaceHookForTesting([](const char*) -> std::optional<std::uint64_t> {
      return 4096;
    });
    const auto rOk = restoreMgr.restore({trashUri});
    TEST_CHECK(waitFor(restoreMgr, rOk));
    TEST_CHECK(readBytes(restoreTarget) == std::string(2048, 'W'));
    TEST_CHECK(!fs::exists(trashItem));

    // 3. Same-fs Wastebin Restore succeeds even when available == 0.
    setFileOperationRenameNoReplaceHookForTesting({});
    setFileOperationAvailableSpaceHookForTesting([](const char*) -> std::optional<std::uint64_t> {
      return 0;
    });
    const auto sameFsTrashItem = trashBacking / "samefs.bin";
    const auto sameFsRestoreTarget = restoreDest / "samefs.bin";
    const std::string sameFsUri = "file://" + sameFsTrashItem.string();
    writeBytes(sameFsTrashItem, "samefs-restore");
    FileOperationManager::WastebinBackend sameFsBackend;
    sameFsBackend.originalPath =
        [&](const std::string& uri, GCancellable*, std::string& outPath, std::string&) {
          if (uri == sameFsUri) {
            outPath = sameFsRestoreTarget.string();
            return true;
          }
          return false;
        };
    FileOperationManager sameFsMgr({}, sameFsBackend);
    TEST_CHECK(waitFor(sameFsMgr, sameFsMgr.restore({sameFsUri})));
    TEST_CHECK(readBytes(sameFsRestoreTarget) == "samefs-restore");
    TEST_CHECK(!fs::exists(sameFsTrashItem));

    // 4. TrashToHome multi-item batch where item 2 loses space before its staged copy.
    const auto homeSrcDir = root / "home-trash-src";
    const auto item1 = homeSrcDir / "one.bin";
    const auto item2 = homeSrcDir / "two.bin";
    writeBytes(item1, std::string(1024, '1'));
    writeBytes(item2, std::string(1024, '2'));

    std::atomic<int> homeSpaceCalls{0};
    setWastebinAvailableSpaceHookForTesting([&](const char*) -> std::optional<std::uint64_t> {
      const int call = homeSpaceCalls.fetch_add(1, std::memory_order_relaxed);
      return call < 2 ? 4096 : 256;
    });
    setFileOperationRenameNoReplaceHookForTesting([&](const char* src, const char* dst) -> int {
      if (src != nullptr
          && (std::string(src) == item1.string() || std::string(src) == item2.string())) {
        errno = EXDEV;
        return -1;
      }
      return static_cast<int>(
          syscall(SYS_renameat2, AT_FDCWD, src, AT_FDCWD, dst, RENAME_NOREPLACE)
      );
    });
    FileOperationManager homeMgr;
    const auto homeId = homeMgr.trashToHomeWastebin({item1.string(), item2.string()});
    TEST_CHECK(!waitFor(homeMgr, homeId));
    const auto homeOp = findOp(homeMgr, homeId);
    TEST_CHECK(homeOp.resultDescription.contains("Insufficient free space in Home Wastebin"));
    TEST_CHECK(!fs::exists(item1));
    TEST_CHECK(readBytes(item2) == std::string(1024, '2'));
    TEST_CHECK(!fs::exists(isolatedXdg / "Trash" / "info" / "two.bin.trashinfo"));
  }

  void testJobViewReporting(const fs::path& root) {
    GError* busError = nullptr;
    GDBusConnection* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, &busError);
    g_clear_error(&busError);
    if (bus == nullptr)
      return;

    struct MockJobView {
      std::mutex mutex;
      bool requested = false;
      bool sawInsufficientInfo = false;
      bool terminated = false;
      guint32 terminateStatus = 99;
      std::string terminateMessage;
      guint serverRegId = 0;
      guint viewRegId = 0;
      guint nameOwnerId = 0;
    } mock;

    static constexpr auto serverXml = R"(
      <node>
        <interface name='org.kde.JobViewServerV2'>
          <method name='requestView'>
            <arg type='s' name='appName' direction='in'/>
            <arg type='i' name='capabilities' direction='in'/>
            <arg type='a{sv}' name='hints' direction='in'/>
            <arg type='o' name='objectPath' direction='out'/>
          </method>
        </interface>
      </node>)";
    static constexpr auto viewXml = R"(
      <node>
        <interface name='org.kde.JobViewV3'>
          <method name='update'>
            <arg type='a{sv}' name='properties' direction='in'/>
          </method>
          <method name='terminate'>
            <arg type='u' name='errorCode' direction='in'/>
            <arg type='s' name='errorMessage' direction='in'/>
            <arg type='a{sv}' name='hints' direction='in'/>
          </method>
        </interface>
      </node>)";

    GDBusNodeInfo* serverNode = g_dbus_node_info_new_for_xml(serverXml, nullptr);
    GDBusNodeInfo* viewNode = g_dbus_node_info_new_for_xml(viewXml, nullptr);

    const GDBusInterfaceVTable serverVTable{
        [](GDBusConnection*,
           const gchar*,
           const gchar*,
           const gchar*,
           const gchar* method,
           GVariant*,
           GDBusMethodInvocation* invocation,
           gpointer userData) {
          auto* state = static_cast<MockJobView*>(userData);
          if (g_str_equal(method, "requestView")) {
            {
              std::scoped_lock lock(state->mutex);
              state->requested = true;
            }
            g_dbus_method_invocation_return_value(invocation, g_variant_new("(o)", "/JobView/1"));
          }
        },
        nullptr,
        nullptr,
        {nullptr}
    };
    const GDBusInterfaceVTable viewVTable{
        [](GDBusConnection*,
           const gchar*,
           const gchar*,
           const gchar*,
           const gchar* method,
           GVariant* params,
           GDBusMethodInvocation* invocation,
           gpointer userData) {
          auto* state = static_cast<MockJobView*>(userData);
          if (g_str_equal(method, "update")) {
            GVariantIter* iter = nullptr;
            g_variant_get(params, "(a{sv})", &iter);
            const gchar* key = nullptr;
            GVariant* val = nullptr;
            while (g_variant_iter_loop(iter, "{&sv}", &key, &val)) {
              if (g_str_equal(key, "infoMessage")
                  && g_variant_is_of_type(val, G_VARIANT_TYPE_STRING)) {
                const std::string info = g_variant_get_string(val, nullptr);
                if (info.contains("Insufficient free space")
                    && info.contains("2.0 KiB required")
                    && info.contains("512 B available")) {
                  std::scoped_lock lock(state->mutex);
                  state->sawInsufficientInfo = true;
                }
              }
            }
            g_variant_iter_free(iter);
            g_dbus_method_invocation_return_value(invocation, nullptr);
          } else if (g_str_equal(method, "terminate")) {
            guint32 code = 0;
            const gchar* msg = nullptr;
            GVariant* hints = nullptr;
            g_variant_get(params, "(u&s@a{sv})", &code, &msg, &hints);
            {
              std::scoped_lock lock(state->mutex);
              state->terminated = true;
              state->terminateStatus = code;
              state->terminateMessage = msg != nullptr ? msg : "";
            }
            g_variant_unref(hints);
            g_dbus_method_invocation_return_value(invocation, nullptr);
          }
        },
        nullptr,
        nullptr,
        {nullptr}
    };

    mock.serverRegId = g_dbus_connection_register_object(
        bus,
        "/JobViewServer",
        serverNode->interfaces[0],
        &serverVTable,
        &mock,
        nullptr,
        nullptr
    );
    mock.viewRegId = g_dbus_connection_register_object(
        bus,
        "/JobView/1",
        viewNode->interfaces[0],
        &viewVTable,
        &mock,
        nullptr,
        nullptr
    );
    bool nameAcquired = false;
    mock.nameOwnerId = g_bus_own_name_on_connection(
        bus,
        "org.kde.JobViewServer",
        G_BUS_NAME_OWNER_FLAGS_NONE,
        [](GDBusConnection*, const gchar*, gpointer data) { *static_cast<bool*>(data) = true; },
        nullptr,
        &nameAcquired,
        nullptr
    );
    pumpUntil([&] { return nameAcquired; });

    {
      HookResetGuard hooks;
      const auto srcDir = root / "jobview-src";
      const auto dstDir = root / "jobview-dst";
      fs::create_directories(srcDir);
      fs::create_directories(dstDir);
      const auto srcFile = srcDir / "jv.bin";
      writeBytes(srcFile, std::string(2048, 'J'));

      setFileOperationAvailableSpaceHookForTesting([](const char*) -> std::optional<std::uint64_t> {
        return 512;
      });
      FileOperationManager manager;
      pumpUntil([&] {
        // Give the bus name watcher a moment to observe org.kde.JobViewServer.
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return true;
      });
      const auto id = manager.copy({srcFile.string()}, dstDir.string());
      TEST_CHECK(!waitFor(manager, id));
      pumpUntil([&] {
        std::scoped_lock lock(mock.mutex);
        return mock.terminated;
      });
      std::scoped_lock lock(mock.mutex);
      TEST_CHECK(mock.requested);
      TEST_CHECK(mock.sawInsufficientInfo);
      TEST_CHECK(mock.terminateStatus == 2U);
      TEST_CHECK(mock.terminateMessage.contains("Insufficient free space"));
    }

    g_bus_unown_name(mock.nameOwnerId);
    g_dbus_connection_unregister_object(bus, mock.viewRegId);
    g_dbus_connection_unregister_object(bus, mock.serverRegId);
    g_dbus_node_info_unref(viewNode);
    g_dbus_node_info_unref(serverNode);
    g_object_unref(bus);
  }

  void testAdminJobViewTitleGlyphHints(const fs::path& root) {
    GTestDBus* testBus = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_test_dbus_up(testBus);
    const auto busGuard = nythera::test::makeScopeExit([testBus] {
      g_test_dbus_down(testBus);
      g_object_unref(testBus);
    });
    const gchar* address = g_test_dbus_get_bus_address(testBus);
    TEST_CHECK(address != nullptr && *address != '\0');

    struct Capture {
      std::mutex mutex;
      int requestCount = 0;
      std::string requestTitleGlyph;
      std::string requestTitleGlyphTone;
      bool updateSawTitleGlyph = false;
      std::string updateTitleGlyph;
      std::string updateTitleGlyphTone;
      bool terminated = false;
      std::atomic<bool> serverReady{false};
    } capture;

    static constexpr auto serverXml = R"(
      <node>
        <interface name='org.kde.JobViewServerV2'>
          <method name='requestView'>
            <arg type='s' name='appName' direction='in'/>
            <arg type='i' name='capabilities' direction='in'/>
            <arg type='a{sv}' name='hints' direction='in'/>
            <arg type='o' name='objectPath' direction='out'/>
          </method>
        </interface>
      </node>)";
    static constexpr auto viewXml = R"(
      <node>
        <interface name='org.kde.JobViewV3'>
          <method name='update'>
            <arg type='a{sv}' name='properties' direction='in'/>
          </method>
          <method name='terminate'>
            <arg type='u' name='errorCode' direction='in'/>
            <arg type='s' name='errorMessage' direction='in'/>
            <arg type='a{sv}' name='hints' direction='in'/>
          </method>
        </interface>
      </node>)";

    GMainContext* serverCtx = g_main_context_new();
    GMainLoop* serverLoop = g_main_loop_new(serverCtx, FALSE);
    std::thread serverThread([&] {
      g_main_context_push_thread_default(serverCtx);
      GError* busError = nullptr;
      GDBusConnection* bus = g_dbus_connection_new_for_address_sync(
          address,
          static_cast<GDBusConnectionFlags>(
              G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT
              | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION
          ),
          nullptr,
          nullptr,
          &busError
      );
      g_clear_error(&busError);
      TEST_CHECK(bus != nullptr);

      GDBusNodeInfo* serverNode = g_dbus_node_info_new_for_xml(serverXml, nullptr);
      GDBusNodeInfo* viewNode = g_dbus_node_info_new_for_xml(viewXml, nullptr);

      const GDBusInterfaceVTable serverVTable{
          [](GDBusConnection*,
             const gchar*,
             const gchar*,
             const gchar*,
             const gchar* method,
             GVariant* params,
             GDBusMethodInvocation* invocation,
             gpointer userData) {
            auto* state = static_cast<Capture*>(userData);
            if (g_str_equal(method, "requestView")) {
              const gchar* app = nullptr;
              gint32 caps = 0;
              GVariantIter* iter = nullptr;
              g_variant_get(params, "(&sia{sv})", &app, &caps, &iter);
              const gchar* key = nullptr;
              GVariant* val = nullptr;
              std::string glyph;
              std::string tone;
              while (g_variant_iter_loop(iter, "{&sv}", &key, &val)) {
                if (g_str_equal(key, "x-nythera-title-glyph")
                    && g_variant_is_of_type(val, G_VARIANT_TYPE_STRING))
                  glyph = g_variant_get_string(val, nullptr);
                else if (
                    g_str_equal(key, "x-nythera-title-glyph-tone")
                    && g_variant_is_of_type(val, G_VARIANT_TYPE_STRING)
                )
                  tone = g_variant_get_string(val, nullptr);
              }
              g_variant_iter_free(iter);
              int id = 0;
              {
                std::scoped_lock lock(state->mutex);
                id = ++state->requestCount;
                state->requestTitleGlyph = glyph;
                state->requestTitleGlyphTone = tone;
              }
              const std::string path = "/JobView/" + std::to_string(id);
              g_dbus_method_invocation_return_value(invocation, g_variant_new("(o)", path.c_str()));
            }
          },
          nullptr,
          nullptr,
          {nullptr}
      };
      const GDBusInterfaceVTable viewVTable{
          [](GDBusConnection*,
             const gchar*,
             const gchar*,
             const gchar*,
             const gchar* method,
             GVariant* params,
             GDBusMethodInvocation* invocation,
             gpointer userData) {
            auto* state = static_cast<Capture*>(userData);
            if (g_str_equal(method, "update")) {
              GVariantIter* iter = nullptr;
              g_variant_get(params, "(a{sv})", &iter);
              const gchar* key = nullptr;
              GVariant* val = nullptr;
              while (g_variant_iter_loop(iter, "{&sv}", &key, &val)) {
                if (g_str_equal(key, "x-nythera-title-glyph")
                    && g_variant_is_of_type(val, G_VARIANT_TYPE_STRING)) {
                  std::scoped_lock lock(state->mutex);
                  state->updateSawTitleGlyph = true;
                  state->updateTitleGlyph = g_variant_get_string(val, nullptr);
                } else if (
                    g_str_equal(key, "x-nythera-title-glyph-tone")
                    && g_variant_is_of_type(val, G_VARIANT_TYPE_STRING)
                ) {
                  std::scoped_lock lock(state->mutex);
                  state->updateTitleGlyphTone = g_variant_get_string(val, nullptr);
                }
              }
              g_variant_iter_free(iter);
              g_dbus_method_invocation_return_value(invocation, nullptr);
            } else if (g_str_equal(method, "terminate")) {
              std::scoped_lock lock(state->mutex);
              state->terminated = true;
              g_dbus_method_invocation_return_value(invocation, nullptr);
            }
          },
          nullptr,
          nullptr,
          {nullptr}
      };

      const guint serverRegId = g_dbus_connection_register_object(
          bus,
          "/JobViewServer",
          serverNode->interfaces[0],
          &serverVTable,
          &capture,
          nullptr,
          nullptr
      );
      const guint viewRegId1 = g_dbus_connection_register_object(
          bus,
          "/JobView/1",
          viewNode->interfaces[0],
          &viewVTable,
          &capture,
          nullptr,
          nullptr
      );
      const guint viewRegId2 = g_dbus_connection_register_object(
          bus,
          "/JobView/2",
          viewNode->interfaces[0],
          &viewVTable,
          &capture,
          nullptr,
          nullptr
      );
      const guint nameOwnerId = g_bus_own_name_on_connection(
          bus,
          "org.kde.JobViewServer",
          G_BUS_NAME_OWNER_FLAGS_NONE,
          [](GDBusConnection*, const gchar*, gpointer data) {
            static_cast<Capture*>(data)->serverReady.store(true);
          },
          nullptr,
          &capture,
          nullptr
      );

      g_main_loop_run(serverLoop);

      g_bus_unown_name(nameOwnerId);
      g_dbus_connection_unregister_object(bus, viewRegId2);
      g_dbus_connection_unregister_object(bus, viewRegId1);
      g_dbus_connection_unregister_object(bus, serverRegId);
      g_dbus_node_info_unref(viewNode);
      g_dbus_node_info_unref(serverNode);
      g_object_unref(bus);
      g_main_context_pop_thread_default(serverCtx);
    });
    const auto stopServer = nythera::test::makeScopeExit([&] {
      g_main_loop_quit(serverLoop);
      if (serverThread.joinable())
        serverThread.join();
      g_main_loop_unref(serverLoop);
      g_main_context_unref(serverCtx);
    });
    pumpUntil([&] { return capture.serverReady.load(); });

    {
      bool serviceAvailable = false;
      filemanager::JobViewReporter reporter(
          [&](bool available) { serviceAvailable = available; },
          [](std::uint64_t) {},
          [](std::uint64_t) {},
          [](std::uint64_t) {},
          [](std::uint64_t, std::string_view) {}
      );
      pumpUntil([&] { return serviceAvailable && reporter.available(); });

      // 1. Normal transfer must not emit title glyph hints.
      FileOperationManager::Operation normalOp{
          .id = 1,
          .kind = FileOperationManager::Kind::Copy,
          .source = (root / "normal.bin").string(),
          .destination = root.string(),
          .status = "Queued",
      };
      reporter.registerJob(normalOp, true, true);
      reporter.publishJob(normalOp, true);
      pumpUntil([&] {
        std::scoped_lock lock(capture.mutex);
        return capture.requestCount == 1;
      });
      {
        std::scoped_lock lock(capture.mutex);
        TEST_CHECK(capture.requestTitleGlyph.empty());
        TEST_CHECK(capture.requestTitleGlyphTone.empty());
        TEST_CHECK(!capture.updateSawTitleGlyph);
      }
      normalOp.finished = true;
      normalOp.succeeded = true;
      normalOp.resultTitle = "Copy completed";
      reporter.finishJob(normalOp);

      // 2. Administrator Mode transfer must emit shield + error tone on register and update.
      FileOperationManager::Operation adminOp{
          .id = 2,
          .kind = FileOperationManager::Kind::Copy,
          .source = (root / "admin.bin").string(),
          .destination = root.string(),
          .status = "Preparing Administrator operation…",
          .adminOrigin = FileOperationManager::AdminOperationOrigin{
              .tabId = TabId{1},
              .sessionGeneration = 1,
              .navigation = 1,
              .directory = root
          },
      };
      reporter.registerJob(adminOp, true, true);
      reporter.publishJob(adminOp, true);
      pumpUntil([&] {
        std::scoped_lock lock(capture.mutex);
        return capture.requestCount == 2 && capture.updateSawTitleGlyph;
      });
      {
        std::scoped_lock lock(capture.mutex);
        TEST_CHECK(capture.requestTitleGlyph == "shield");
        TEST_CHECK(capture.requestTitleGlyphTone == "error");
        TEST_CHECK(capture.updateTitleGlyph == "shield");
        TEST_CHECK(capture.updateTitleGlyphTone == "error");
      }
      adminOp.finished = true;
      adminOp.succeeded = true;
      adminOp.resultTitle = "Copy completed";
      reporter.finishJob(adminOp);
      pumpUntil([&] {
        std::scoped_lock lock(capture.mutex);
        return capture.terminated;
      });
    }
  }
} // namespace

int main() {
  return nythera::test::runTest([] {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-free-space-test"});
    const auto& root = env.work();
    testAdministratorModeSubprocess(root);
    testInsufficientCapacityTransfers(root);
    testConflictsMergesAndReplacementStaging(root);
    testSufficientCapacityAndNoPayloadCheckOnSameFsMoveOrRename(root);
    testConcurrentTransfersAndRuntimeOutOfSpace(root);
    testAdministratorMode(root);
    testWastebinCopyPaths(root);
    testJobViewReporting(root);
    testAdminJobViewTitleGlyphHints(root);
  });
}

#include "core/files/metadata/capabilities.h"
#include "core/files/metadata/service.h"
#include "core/files/work_scheduler.h"
#include "filemanager/admin/admin_helper_session.h"
#include "filemanager/admin/admin_session_client.h"
#include "filemanager/config/performance_policy.h"
#include "filemanager/operations/file_operation_manager.h"
#include "test_isolation.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

class FileOperationManagerTestAccess {
public:
  static void boundary(
      FileOperationManager& manager,
      std::function<void(std::uint64_t, std::uint64_t)> observer
  ) {
    manager.m_transferBoundary = std::move(observer);
  }
  static void setStorageDriveResolver(
      FileOperationManager& manager,
      filemanager::StorageDriveResolver resolver
  ) {
    manager.m_storageDriveResolver = std::move(resolver);
  }
};

namespace {
  using namespace std::chrono_literals;
  namespace fs = std::filesystem;

  void pump() {
    while (g_main_context_iteration(nullptr, false)) {
    }
  }

  template <class Predicate> void await(Predicate predicate) {
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    while (!predicate() && std::chrono::steady_clock::now() < deadline) {
      pump();
      std::this_thread::sleep_for(2ms);
    }
    pump();
    TEST_CHECK(predicate());
  }

  const FileOperationManager::Operation&
  operation(FileOperationManager& manager, std::uint64_t id) {
    const auto found =
        std::ranges::find(manager.operations(), id, &FileOperationManager::Operation::id);
    TEST_CHECK(found != manager.operations().end());
    return *found;
  }

  void writeFile(const fs::path& path, std::string_view content) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    TEST_CHECK(out.write(content.data(), static_cast<std::streamsize>(content.size())));
  }

  void testCpuDerivedConcurrency(const fs::path& root) {
    std::mutex mutex;
    std::condition_variable cv;
    bool release = false;
    std::atomic_int active = 0;
    std::atomic_int peak = 0;
    std::atomic_int entered = 0;

    auto scheduler = std::make_shared<nythera::files::WorkScheduler>(2);
    FileOperationManager manager({}, {}, scheduler);
    FileOperationManagerTestAccess::setStorageDriveResolver(manager, [](const std::string&) {
      return std::string{};
    });

    const auto srcDir = root / "cpu-src";
    const auto dstDir = root / "cpu-dst";
    fs::create_directories(srcDir);
    fs::create_directories(dstDir);
    writeFile(srcDir / "a.txt", "alpha");
    writeFile(srcDir / "b.txt", "beta");
    writeFile(srcDir / "c.txt", "gamma");

    FileOperationManagerTestAccess::boundary(manager, [&](std::uint64_t, std::uint64_t) {
      const int cur = active.fetch_add(1) + 1;
      int expected = peak.load();
      while (expected < cur && !peak.compare_exchange_weak(expected, cur)) {
      }
      entered.fetch_add(1);
      {
        std::unique_lock lock(mutex);
        cv.wait_for(lock, 15s, [&] { return release; });
      }
      active.fetch_sub(1);
    });

    const auto id1 = manager.copy({(srcDir / "a.txt").string()}, dstDir.string());
    const auto id2 = manager.copy({(srcDir / "b.txt").string()}, dstDir.string());
    const auto id3 = manager.copy({(srcDir / "c.txt").string()}, dstDir.string());

    // Observe the third transfer queued while both workers are held.
    await([&] {
      const auto stats = scheduler->stats();
      return entered.load() == 2 && stats.activeWorkers == 2 && stats.queuedItems == 1;
    });
    TEST_CHECK(peak.load() == 2);

    {
      std::scoped_lock lock(mutex);
      release = true;
    }
    cv.notify_all();

    await([&] {
      return operation(manager, id1).finished
          && operation(manager, id2).finished
          && operation(manager, id3).finished;
    });
    TEST_CHECK(operation(manager, id1).succeeded);
    TEST_CHECK(operation(manager, id2).succeeded);
    TEST_CHECK(operation(manager, id3).succeeded);
    TEST_CHECK(peak.load() == 2);
  }

  void testHddSourceAndDestinationContention(const fs::path& root) {
    auto scheduler = std::make_shared<nythera::files::WorkScheduler>(4);
    FileOperationManager manager({}, {}, scheduler);

    const auto hdd1 = root / "hdd1";
    const auto hdd2 = root / "hdd2";
    const auto ssd = root / "ssd";
    const auto ssdDst = root / "ssd-dst";
    fs::create_directories(hdd1);
    fs::create_directories(hdd2);
    fs::create_directories(ssd);
    fs::create_directories(ssdDst);
    writeFile(hdd1 / "a.txt", "a");
    writeFile(hdd1 / "b.txt", "b");
    writeFile(ssd / "c.txt", "c");
    writeFile(ssd / "d.txt", "d");

    FileOperationManagerTestAccess::setStorageDriveResolver(
        manager,
        [&](const std::string& path) -> std::string {
          if (path.starts_with(hdd1.string()))
            return "physical-hdd-1";
          if (path.starts_with(hdd2.string()))
            return "physical-hdd-2";
          return {};
        }
    );

    std::mutex mutex;
    std::condition_variable cv;
    bool releaseA = false;
    const auto releaseGuard = nythera::test::makeScopeExit([&] {
      {
        std::scoped_lock lock(mutex);
        releaseA = true;
      }
      cv.notify_all();
    });
    std::atomic_bool enteredA = false;
    std::atomic_int enteredBC = 0;

    // Each copy snapshots its observer at submission. The worker can reach
    // the boundary before copy() returns an ID to the test thread.
    FileOperationManagerTestAccess::boundary(manager, [&](std::uint64_t, std::uint64_t) {
      if (!enteredA.exchange(true)) {
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return releaseA; });
      }
    });
    const auto idA = manager.copy({(hdd1 / "a.txt").string()}, hdd2.string());
    FileOperationManagerTestAccess::boundary(manager, {});
    await([&] { return enteredA.load(); });

    FileOperationManagerTestAccess::boundary(manager, [&](std::uint64_t, std::uint64_t) {
      enteredBC.fetch_add(1);
    });
    const auto idB = manager.copy({(hdd1 / "b.txt").string()}, ssd.string());
    const auto idC = manager.copy({(ssd / "c.txt").string()}, hdd2.string());
    FileOperationManagerTestAccess::boundary(manager, {});
    const auto idD = manager.copy({(ssd / "d.txt").string()}, ssdDst.string());

    // SSD -> SSD must complete while hdd1 -> hdd2 is held; hdd1/hdd2 jobs must stay queued.
    await([&] { return operation(manager, idD).finished; });
    TEST_CHECK(operation(manager, idD).succeeded);
    TEST_CHECK(enteredBC.load() == 0);
    TEST_CHECK(!operation(manager, idB).finished);
    TEST_CHECK(!operation(manager, idC).finished);

    {
      std::scoped_lock lock(mutex);
      releaseA = true;
    }
    cv.notify_all();

    await([&] {
      return operation(manager, idA).finished
          && operation(manager, idB).finished
          && operation(manager, idC).finished;
    });
    TEST_CHECK(operation(manager, idA).succeeded);
    TEST_CHECK(operation(manager, idB).succeeded);
    TEST_CHECK(operation(manager, idC).succeeded);
  }

  void testPauseReleasesSlotAndQueuedCancellation(const fs::path& root) {
    // Crossing filesystems ensures GIO invokes progress/boundary callbacks reliably.
    nythera::test::ScopedTempDir varTmp("nythera-perf-pause", "/var/tmp");
    const auto srcDir = root / "pause-src";
    const auto dstDir = varTmp.path() / "pause-dst";
    fs::create_directories(srcDir);
    fs::create_directories(dstDir);

    const auto bigFile = srcDir / "big.bin";
    constexpr std::uint64_t bigSize = 8 * 1024 * 1024;
    const std::string chunk(64 * 1024, 'x');
    {
      std::ofstream out(bigFile, std::ios::binary);
      for (std::uint64_t total = 0; total < bigSize; total += chunk.size())
        out.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
      TEST_CHECK(out.good());
    }
    const auto smallFile = srcDir / "small.txt";
    writeFile(smallFile, "small");

    auto scheduler = std::make_shared<nythera::files::WorkScheduler>(1);
    FileOperationManager manager({}, {}, scheduler);
    FileOperationManagerTestAccess::setStorageDriveResolver(manager, [](const std::string&) {
      return std::string("physical-hdd-pause");
    });

    std::mutex mutex;
    std::condition_variable cv;
    bool releasePauseWait = false;
    std::atomic_bool hitBoundary = false;

    FileOperationManagerTestAccess::boundary(manager, [&](std::uint64_t, std::uint64_t bytes) {
      if (bytes > 0 && bytes < bigSize && !hitBoundary.exchange(true)) {
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return releasePauseWait; });
      }
    });

    const auto idBig = manager.copy({bigFile.string()}, dstDir.string());
    FileOperationManagerTestAccess::boundary(manager, {});
    await([&] { return hitBoundary.load(); });

    const auto idQueuedCancel = manager.copy({smallFile.string()}, (dstDir / "never").string());
    manager.cancel(idQueuedCancel);
    await([&] { return operation(manager, idQueuedCancel).finished; });
    TEST_CHECK(operation(manager, idQueuedCancel).cancelled);
    TEST_CHECK(!fs::exists(dstDir / "never" / "small.txt"));

    const auto idSmall = manager.copy({smallFile.string()}, dstDir.string());
    manager.pause(idBig);
    {
      std::scoped_lock lock(mutex);
      releasePauseWait = true;
    }
    cv.notify_all();

    await([&] { return operation(manager, idBig).paused; });
    await([&] { return operation(manager, idSmall).finished; });
    TEST_CHECK(operation(manager, idSmall).succeeded);

    manager.resume(idBig);
    await([&] { return operation(manager, idBig).finished; });
    TEST_CHECK(operation(manager, idBig).succeeded);
  }

  void testInteractivePrioritisationAndVerification(const fs::path& root) {
    auto scheduler = std::make_shared<nythera::files::WorkScheduler>(1);
    nythera::metadata::Service metadata(
        root / "metadata.sqlite3",
        scheduler,
        {nythera::metadata::documentExtractor()}
    );
    std::vector<std::string> completionOrder;
    FileOperationManager manager(
        [&](const FileOperationManager::Operation& op) {
          if (op.finished)
            completionOrder.emplace_back("copy");
        },
        {},
        scheduler
    );
    FileOperationManagerTestAccess::setStorageDriveResolver(manager, [](const std::string&) {
      return std::string{};
    });
    manager.setTransferVerification(nythera::util::checksum::Algorithm::Sha256);

    const auto doc1 = root / "doc1.txt";
    const auto doc2 = root / "doc2.txt";
    const auto copySrc = root / "copy-src.txt";
    const auto copyDst = root / "copy-dst";
    fs::create_directories(copyDst);
    writeFile(doc1, "one two");
    writeFile(doc2, "three four");
    writeFile(copySrc, "verified payload");

    auto blocker = scheduler->acquireBlocking(nythera::files::WorkPriority::Normal, {});
    TEST_CHECK(blocker.active());

    const auto client = metadata.addClient();
    metadata.submit(
        client,
        {{.location = doc1.string(),
          .mime = "text/plain",
          .roles = {nythera::metadata::Role::Words},
          .priority = nythera::metadata::Priority::Sort},
         {.location = doc2.string(),
          .mime = "text/plain",
          .roles = {nythera::metadata::Role::Words},
          .priority = nythera::metadata::Priority::Prefetch}},
        [&](const nythera::metadata::Request&, const nythera::metadata::Values&) {
          completionOrder.emplace_back("metadata");
        }
    );

    const auto copyId = manager.copy({copySrc.string()}, copyDst.string());

    // Release blocker: interactive transfer must complete before queued prefetch/sort metadata.
    blocker.release();

    await([&] {
      pump();
      metadata.dispatch();
      return operation(manager, copyId).finished && completionOrder.size() == 3;
    });

    const auto& copyOp = operation(manager, copyId);
    TEST_CHECK(copyOp.succeeded);
    TEST_CHECK(completionOrder.front() == "copy");
    TEST_CHECK(copyOp.verification.size() == 1);
    TEST_CHECK(copyOp.verification.front().outcome == filemanager::VerificationOutcome::Verified);
    metadata.removeClient(client);
  }

  struct InProcessHelperFixture {
    std::atomic<int> activeHelpers{0};

    filemanager::AdminTransportLauncher makeLauncher(filemanager::AdminHelperSessionConfig config) {
      return [this, config = std::move(config)](
                 GCancellable* cancellable
             ) -> filemanager::AdminTransportLaunchResult {
        filemanager::AdminTransportLaunchResult out;
        if (g_cancellable_is_cancelled(cancellable) != FALSE) {
          out.cancelled = true;
          out.failureReason = filemanager::AdminSessionFailureReason::AuthCancelled;
          return out;
        }
        int clientToHelper[2]{-1, -1};
        int helperToClient[2]{-1, -1};
        if (::pipe2(clientToHelper, O_CLOEXEC) != 0 || ::pipe2(helperToClient, O_CLOEXEC) != 0) {
          if (clientToHelper[0] >= 0) {
            ::close(clientToHelper[0]);
            ::close(clientToHelper[1]);
          }
          out.failureReason = filemanager::AdminSessionFailureReason::TransportError;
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

        state->helperThread = std::thread([this, state, config] {
          const auto sessionRes =
              filemanager::runAdminHelperSession(state->helperInFd, state->helperOutFd, config);
          state->exitCode =
              (sessionRes.handshakeCompleted
               && (sessionRes.reason == filemanager::AdminHelperSessionExitReason::CleanShutdown
                   || sessionRes.reason == filemanager::AdminHelperSessionExitReason::ClientEof))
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
        });

        auto channel = std::make_unique<filemanager::AdminTransportChannel>();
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

  struct TestAdminTab {
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    filemanager::AdminSessionClient client;

    TestAdminTab(
        filemanager::TabId id,
        InProcessHelperFixture& fixture,
        filemanager::AdminHelperSessionConfig config
    )
        : client(id, alive) {
      client.setTransportLauncher(fixture.makeLauncher(std::move(config)));
      bool ok = false;
      TEST_CHECK(client.startSessionAsync(
          [&](bool authenticated, const filemanager::AdminSessionStatus&) { ok = authenticated; }
      ));
      await([&] { return ok && client.isActive(); });
    }

    ~TestAdminTab() {
      client.shutdown();
      client.waitForSettled();
    }

    FileOperationManager::AdminOperationContext context(const fs::path& dir) {
      return {
          .origin =
              {.tabId = client.tabId(),
               .sessionGeneration = client.sessionGeneration(),
               .navigation = 1,
               .directory = dir},
          .session = client,
          .active = true,
          .canMutate = true,
      };
    }
  };

  void testMixedNormalAndAdminConcurrencyAndDriveContention(const fs::path& root) {
    auto scheduler = std::make_shared<nythera::files::WorkScheduler>(2);
    FileOperationManager manager({}, {}, scheduler);

    const auto hdd1 = root / "mix-hdd1";
    const auto hdd2 = root / "mix-hdd2";
    const auto ssd1 = root / "mix-ssd1";
    const auto ssd2 = root / "mix-ssd2";
    const auto dst = root / "mix-dst";
    fs::create_directories(hdd1);
    fs::create_directories(hdd2);
    fs::create_directories(ssd1);
    fs::create_directories(ssd2);
    fs::create_directories(dst);
    writeFile(hdd1 / "a.txt", "alpha");
    writeFile(hdd1 / "b.txt", "beta");
    writeFile(ssd1 / "c.txt", "gamma");
    writeFile(ssd2 / "d.txt", "delta");
    writeFile(hdd2 / "e.txt", "epsilon");
    writeFile(ssd2 / "f.txt", "zeta");

    FileOperationManagerTestAccess::setStorageDriveResolver(
        manager,
        [&](const std::string& path) -> std::string {
          if (path.starts_with(hdd1.string()))
            return "physical-hdd-1";
          if (path.starts_with(hdd2.string()))
            return "physical-hdd-2";
          return {};
        }
    );

    std::mutex mutex;
    std::condition_variable cv;
    bool releaseAdmin = false;
    bool releaseNormal = false;
    std::atomic_bool adminEntered = false;
    std::atomic_bool normalEntered = false;
    const auto releaseAll = nythera::test::makeScopeExit([&] {
      {
        std::scoped_lock lock(mutex);
        releaseAdmin = true;
        releaseNormal = true;
      }
      cv.notify_all();
    });

    InProcessHelperFixture fixture;
    filemanager::AdminHelperSessionConfig adminCfg1{
        .invokingUid = static_cast<std::uint32_t>(::geteuid())
    };
    adminCfg1.copyCheckpointForTesting = [&](std::uint64_t) {
      if (!adminEntered.exchange(true)) {
        std::unique_lock lock(mutex);
        cv.wait_for(lock, 5s, [&] { return releaseAdmin; });
      }
    };
    filemanager::AdminHelperSessionConfig adminCfg2{
        .invokingUid = static_cast<std::uint32_t>(::geteuid())
    };

    TestAdminTab tab1(filemanager::TabId{1}, fixture, adminCfg1);
    TestAdminTab tab2(filemanager::TabId{2}, fixture, adminCfg2);

    // 1. Admin transfer holds hdd1; normal transfer on hdd1 must stay queued while SSD normal
    // completes.
    const auto adminHddId =
        manager.copy({(hdd1 / "a.txt").string()}, dst.string(), tab1.context(dst));
    await([&] { return adminEntered.load(); });

    const auto normalHddId = manager.copy({(hdd1 / "b.txt").string()}, dst.string());
    const auto normalSsdId = manager.copy({(ssd1 / "c.txt").string()}, dst.string());
    await([&] { return operation(manager, normalSsdId).finished; });
    TEST_CHECK(operation(manager, normalSsdId).succeeded);
    TEST_CHECK(!operation(manager, normalHddId).finished);
    TEST_CHECK(!fs::exists(dst / "b.txt"));

    // Release the first drive before exercising contention in the opposite direction.
    {
      std::scoped_lock lock(mutex);
      releaseAdmin = true;
    }
    cv.notify_all();
    await([&] {
      return operation(manager, adminHddId).finished && operation(manager, normalHddId).finished;
    });
    TEST_CHECK(operation(manager, adminHddId).succeeded);
    TEST_CHECK(operation(manager, normalHddId).succeeded);

    // 2. Normal transfer holds hdd2; admin transfer on hdd2 stays queued while admin on SSD
    // completes.
    fs::create_directories(dst / "sub");
    FileOperationManagerTestAccess::boundary(manager, [&](std::uint64_t, std::uint64_t) {
      if (!normalEntered.exchange(true)) {
        std::unique_lock lock(mutex);
        cv.wait_for(lock, 5s, [&] { return releaseNormal; });
      }
    });
    const auto normalHoldId = manager.copy({(hdd2 / "e.txt").string()}, dst.string());
    FileOperationManagerTestAccess::boundary(manager, {});
    await([&] { return normalEntered.load(); });

    const auto adminBlockedHddId =
        manager.copy({(hdd2 / "e.txt").string()}, (dst / "sub").string(), tab1.context(dst));
    const auto adminSsdId =
        manager.copy({(ssd2 / "d.txt").string()}, dst.string(), tab2.context(dst));
    await([&] { return operation(manager, adminSsdId).finished; });
    TEST_CHECK(operation(manager, adminSsdId).succeeded);
    TEST_CHECK(!operation(manager, adminBlockedHddId).finished);
    TEST_CHECK(!fs::exists(dst / "sub" / "e.txt"));

    {
      std::scoped_lock lock(mutex);
      releaseNormal = true;
    }
    cv.notify_all();
    await([&] {
      return operation(manager, normalHoldId).finished
          && operation(manager, adminBlockedHddId).finished;
    });
    TEST_CHECK(operation(manager, normalHoldId).succeeded);
    TEST_CHECK(operation(manager, adminBlockedHddId).succeeded);

    const auto stats = scheduler->stats();
    TEST_CHECK(stats.activeWorkers == 0);
    TEST_CHECK(stats.queuedItems == 0);
    TEST_CHECK(stats.activeDrives == 0);
  }

  void testAdminQueuedCancellationAndSessionLifecycle(const fs::path& root) {
    auto scheduler = std::make_shared<nythera::files::WorkScheduler>(1);
    FileOperationManager manager({}, {}, scheduler);
    FileOperationManagerTestAccess::setStorageDriveResolver(manager, [](const std::string&) {
      return std::string{};
    });

    const auto srcDir = root / "admin-cancel-src";
    const auto dstDir = root / "admin-cancel-dst";
    fs::create_directories(srcDir);
    fs::create_directories(dstDir);
    writeFile(srcDir / "cancel.txt", "cancel-me");
    writeFile(srcDir / "abort.txt", "abort-me");
    writeFile(srcDir / "finish.txt", "finish-me");

    auto blocker = scheduler->acquireBlocking(nythera::files::WorkPriority::Normal, {});
    TEST_CHECK(blocker.active());
    const auto releaseBlocker = nythera::test::makeScopeExit([&] { blocker.release(); });

    InProcessHelperFixture fixture;
    std::atomic_int checkpointCalls{0};
    filemanager::AdminHelperSessionConfig config{
        .invokingUid = static_cast<std::uint32_t>(::geteuid())
    };
    config.copyCheckpointForTesting = [&](std::uint64_t) { checkpointCalls.fetch_add(1); };

    // 1. Queued admin transfer preserves per-tab safeguard and mount protection, and cancels
    // cleanly.
    {
      TestAdminTab tab(filemanager::TabId{10}, fixture, config);
      const auto id =
          manager.copy({(srcDir / "cancel.txt").string()}, dstDir.string(), tab.context(dstDir));
      TEST_CHECK(id != 0);
      TEST_CHECK(manager.administratorOperationActive(filemanager::TabId{10}));
      TEST_CHECK(manager.usesMount(dstDir));
      TEST_CHECK(
          manager.copy({(srcDir / "abort.txt").string()}, dstDir.string(), tab.context(dstDir)) == 0
      );

      manager.cancel(id);
      await([&] { return operation(manager, id).finished; });
      TEST_CHECK(operation(manager, id).cancelled);
      TEST_CHECK(!manager.administratorOperationActive(filemanager::TabId{10}));
      TEST_CHECK(!manager.usesMount(dstDir));
      TEST_CHECK(checkpointCalls.load() == 0);
      TEST_CHECK(!fs::exists(dstDir / "cancel.txt"));
    }

    // 2. stopSession(true, false) cancels a queued admin transfer promptly even while scheduler is
    // blocked.
    {
      TestAdminTab tab(filemanager::TabId{11}, fixture, config);
      const auto id =
          manager.copy({(srcDir / "abort.txt").string()}, dstDir.string(), tab.context(dstDir));
      TEST_CHECK(id != 0);
      tab.client.stopSession(true, /*finishOperations=*/false);
      await([&] { return operation(manager, id).finished; });
      TEST_CHECK(!operation(manager, id).succeeded);
      TEST_CHECK(operation(manager, id).cancelled);
      TEST_CHECK(!fs::exists(dstDir / "abort.txt"));
    }

    // 3. stopSession(true, true) preserves a queued admin transfer until scheduler capacity frees
    // up.
    {
      TestAdminTab tab(filemanager::TabId{12}, fixture, config);
      const auto id =
          manager.copy({(srcDir / "finish.txt").string()}, dstDir.string(), tab.context(dstDir));
      TEST_CHECK(id != 0);
      tab.client.stopSession(true, /*finishOperations=*/true);
      pump();
      TEST_CHECK(!operation(manager, id).finished);

      blocker.release();
      await([&] { return operation(manager, id).finished; });
      TEST_CHECK(operation(manager, id).succeeded);
      TEST_CHECK(fs::exists(dstDir / "finish.txt"));
    }

    const auto stats = scheduler->stats();
    TEST_CHECK(stats.activeWorkers == 0);
    TEST_CHECK(stats.queuedItems == 0);
    TEST_CHECK(stats.activeDrives == 0);
  }

  void testAdminPauseReleasesSlotAndResumeReacquires(const fs::path& root) {
    auto scheduler = std::make_shared<nythera::files::WorkScheduler>(1);
    FileOperationManager manager({}, {}, scheduler);

    const auto srcDir = root / "admin-pause-src";
    const auto dstDir = root / "admin-pause-dst";
    fs::create_directories(srcDir);
    fs::create_directories(dstDir);
    writeFile(srcDir / "first.txt", "first");
    writeFile(srcDir / "second.txt", "second");
    writeFile(srcDir / "normal1.txt", "n1");
    writeFile(srcDir / "normal2.txt", "n2");

    FileOperationManagerTestAccess::setStorageDriveResolver(manager, [](const std::string&) {
      return std::string("physical-hdd-admin-pause");
    });

    std::mutex mutex;
    std::condition_variable cv;
    bool releaseAdminCheckpoint = false;
    bool releaseNormalHold = false;
    std::atomic_bool hitAdminCheckpoint = false;
    std::atomic_bool hitNormalHold = false;
    const auto releaseAll = nythera::test::makeScopeExit([&] {
      {
        std::scoped_lock lock(mutex);
        releaseAdminCheckpoint = true;
        releaseNormalHold = true;
      }
      cv.notify_all();
    });

    InProcessHelperFixture fixture;
    filemanager::AdminHelperSessionConfig config{
        .invokingUid = static_cast<std::uint32_t>(::geteuid())
    };
    config.copyCheckpointForTesting = [&](std::uint64_t bytes) {
      if (bytes == 5 && fs::exists(dstDir / "first.txt") && !hitAdminCheckpoint.exchange(true)) {
        std::unique_lock lock(mutex);
        cv.wait_for(lock, 5s, [&] { return releaseAdminCheckpoint; });
      }
    };

    TestAdminTab tab(filemanager::TabId{20}, fixture, config);
    const auto adminId = manager.copy(
        {(srcDir / "first.txt").string(), (srcDir / "second.txt").string()},
        dstDir.string(),
        tab.context(dstDir)
    );
    TEST_CHECK(adminId != 0);
    await([&] { return hitAdminCheckpoint.load(); });

    manager.pause(adminId);
    bool pingAck = false;
    TEST_CHECK(tab.client.pingAsync([&](const auto& health) { pingAck = health.ok; }) != 0);
    await([&] { return pingAck; });
    {
      std::scoped_lock lock(mutex);
      releaseAdminCheckpoint = true;
    }
    cv.notify_all();

    await([&] { return operation(manager, adminId).paused; });
    TEST_CHECK(!fs::exists(dstDir / "second.txt"));

    // Pausing must release both the worker slot and the HDD drive lease.
    auto stats = scheduler->stats();
    TEST_CHECK(stats.activeWorkers == 0);
    TEST_CHECK(stats.activeDrives == 0);

    // Normal transfer on the same HDD runs while the admin transfer is paused.
    const auto normalId1 = manager.copy({(srcDir / "normal1.txt").string()}, dstDir.string());
    await([&] { return operation(manager, normalId1).finished; });
    TEST_CHECK(operation(manager, normalId1).succeeded);
    TEST_CHECK(operation(manager, adminId).paused);

    // Hold a second normal transfer in the single slot, then resume adminId:
    // adminId must wait in the scheduler until normalId2 finishes.
    FileOperationManagerTestAccess::boundary(manager, [&](std::uint64_t, std::uint64_t) {
      if (!hitNormalHold.exchange(true)) {
        std::unique_lock lock(mutex);
        cv.wait_for(lock, 5s, [&] { return releaseNormalHold; });
      }
    });
    const auto normalId2 = manager.copy({(srcDir / "normal2.txt").string()}, dstDir.string());
    FileOperationManagerTestAccess::boundary(manager, {});
    await([&] { return hitNormalHold.load(); });

    manager.resume(adminId);
    pump();
    TEST_CHECK(!operation(manager, adminId).finished);
    TEST_CHECK(!fs::exists(dstDir / "second.txt"));

    {
      std::scoped_lock lock(mutex);
      releaseNormalHold = true;
    }
    cv.notify_all();

    await([&] {
      return operation(manager, normalId2).finished && operation(manager, adminId).finished;
    });
    TEST_CHECK(operation(manager, normalId2).succeeded);
    TEST_CHECK(operation(manager, adminId).succeeded);
    TEST_CHECK(fs::exists(dstDir / "second.txt"));

    stats = scheduler->stats();
    TEST_CHECK(stats.activeWorkers == 0);
    TEST_CHECK(stats.queuedItems == 0);
    TEST_CHECK(stats.activeDrives == 0);
  }
} // namespace

int main() {
  return nythera::test::runTest([] {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-perf"});
    testCpuDerivedConcurrency(env.work());
    testHddSourceAndDestinationContention(env.work());
    testPauseReleasesSlotAndQueuedCancellation(env.work());
    testInteractivePrioritisationAndVerification(env.work());
    testMixedNormalAndAdminConcurrencyAndDriveContention(env.work());
    testAdminQueuedCancellationAndSessionLifecycle(env.work());
    testAdminPauseReleasesSlotAndResumeReacquires(env.work());
  });
}

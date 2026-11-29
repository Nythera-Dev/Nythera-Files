#include "core/files/metadata/service.h"
#include "core/files/work_scheduler.h"
#include "filemanager/file_operation_manager.h"
#include "filemanager/performance_policy.h"
#include "test_isolation.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class FileOperationManagerTestAccess {
public:
  static void boundary(FileOperationManager& manager, std::function<void(std::uint64_t, std::uint64_t)> observer) {
    manager.m_transferBoundary = std::move(observer);
  }
  static void setStorageDriveResolver(FileOperationManager& manager, filemanager::StorageDriveResolver resolver) {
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

  const FileOperationManager::Operation& operation(FileOperationManager& manager, std::uint64_t id) {
    const auto found = std::ranges::find(manager.operations(), id, &FileOperationManager::Operation::id);
    TEST_CHECK(found != manager.operations().end());
    return *found;
  }

  void writeFile(const fs::path& path, std::string_view content) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    TEST_CHECK(out.write(content.data(), static_cast<std::streamsize>(content.size())));
  }

  void testCpuDerivedConcurrency(const fs::path& root) {
    auto scheduler = std::make_shared<nythera::files::WorkScheduler>(2);
    FileOperationManager manager({}, {}, scheduler);
    FileOperationManagerTestAccess::setStorageDriveResolver(manager, [](const std::string&) { return std::string{}; });

    const auto srcDir = root / "cpu-src";
    const auto dstDir = root / "cpu-dst";
    fs::create_directories(srcDir);
    fs::create_directories(dstDir);
    writeFile(srcDir / "a.txt", "alpha");
    writeFile(srcDir / "b.txt", "beta");
    writeFile(srcDir / "c.txt", "gamma");

    std::mutex mutex;
    std::condition_variable cv;
    bool release = false;
    std::atomic_int active = 0;
    std::atomic_int peak = 0;
    std::atomic_int entered = 0;

    FileOperationManagerTestAccess::boundary(manager, [&](std::uint64_t, std::uint64_t) {
      const int cur = active.fetch_add(1) + 1;
      int expected = peak.load();
      while (expected < cur && !peak.compare_exchange_weak(expected, cur)) {
      }
      entered.fetch_add(1);
      cv.notify_all();
      {
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return release; });
      }
      active.fetch_sub(1);
    });

    const auto id1 = manager.copy({(srcDir / "a.txt").string()}, dstDir.string());
    const auto id2 = manager.copy({(srcDir / "b.txt").string()}, dstDir.string());
    const auto id3 = manager.copy({(srcDir / "c.txt").string()}, dstDir.string());

    await([&] { return entered.load() == 2; });
    std::this_thread::sleep_for(25ms);
    pump();
    TEST_CHECK(entered.load() == 2);
    TEST_CHECK(peak.load() == 2);

    {
      std::lock_guard lock(mutex);
      release = true;
    }
    cv.notify_all();

    await([&] {
      return operation(manager, id1).finished && operation(manager, id2).finished && operation(manager, id3).finished;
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

    FileOperationManagerTestAccess::setStorageDriveResolver(manager, [&](const std::string& path) -> std::string {
      if (path.starts_with(hdd1.string()))
        return "physical-hdd-1";
      if (path.starts_with(hdd2.string()))
        return "physical-hdd-2";
      return {};
    });

    std::mutex mutex;
    std::condition_variable cv;
    bool releaseA = false;
    const auto releaseGuard = nythera::test::makeScopeExit([&] {
      {
        std::lock_guard lock(mutex);
        releaseA = true;
      }
      cv.notify_all();
    });
    std::atomic_bool enteredA = false;
    std::atomic_int enteredBC = 0;

    std::uint64_t idA = 0;
    std::uint64_t idB = 0;
    std::uint64_t idC = 0;
    FileOperationManagerTestAccess::boundary(manager, [&](std::uint64_t id, std::uint64_t) {
      if (id == idA && !enteredA.exchange(true)) {
        cv.notify_all();
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return releaseA; });
      } else if (id == idB || id == idC) {
        enteredBC.fetch_add(1);
      }
    });

    idA = manager.copy({(hdd1 / "a.txt").string()}, hdd2.string());
    await([&] { return enteredA.load(); });

    idB = manager.copy({(hdd1 / "b.txt").string()}, ssd.string());
    idC = manager.copy({(ssd / "c.txt").string()}, hdd2.string());
    const auto idD = manager.copy({(ssd / "d.txt").string()}, ssdDst.string());

    // SSD -> SSD must complete while hdd1 -> hdd2 is held; hdd1/hdd2 jobs must stay queued.
    await([&] { return operation(manager, idD).finished; });
    TEST_CHECK(operation(manager, idD).succeeded);
    TEST_CHECK(enteredBC.load() == 0);
    TEST_CHECK(!operation(manager, idB).finished);
    TEST_CHECK(!operation(manager, idC).finished);

    {
      std::lock_guard lock(mutex);
      releaseA = true;
    }
    cv.notify_all();

    await([&] {
      return operation(manager, idA).finished && operation(manager, idB).finished && operation(manager, idC).finished;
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
    std::uint64_t idBig = 0;

    FileOperationManagerTestAccess::boundary(manager, [&](std::uint64_t id, std::uint64_t bytes) {
      if (id == idBig && bytes > 0 && bytes < bigSize && !hitBoundary.exchange(true)) {
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return releasePauseWait; });
      }
    });

    idBig = manager.copy({bigFile.string()}, dstDir.string());
    await([&] { return hitBoundary.load(); });

    const auto idQueuedCancel = manager.copy({smallFile.string()}, (dstDir / "never").string());
    manager.cancel(idQueuedCancel);
    await([&] { return operation(manager, idQueuedCancel).finished; });
    TEST_CHECK(operation(manager, idQueuedCancel).cancelled);
    TEST_CHECK(!fs::exists(dstDir / "never" / "small.txt"));

    const auto idSmall = manager.copy({smallFile.string()}, dstDir.string());
    manager.pause(idBig);
    {
      std::lock_guard lock(mutex);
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
    nythera::metadata::Service metadata(root / "metadata.sqlite3", scheduler);
    std::vector<std::string> completionOrder;
    FileOperationManager manager(
        [&](const FileOperationManager::Operation& op) {
          if (op.finished)
            completionOrder.emplace_back("copy");
        },
        {}, scheduler
    );
    FileOperationManagerTestAccess::setStorageDriveResolver(manager, [](const std::string&) { return std::string{}; });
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
        [&](const nythera::metadata::Request&, nythera::metadata::Values) { completionOrder.emplace_back("metadata"); }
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
} // namespace

int main() {
  return nythera::test::runTest([] {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-perf"});
    testCpuDerivedConcurrency(env.work());
    testHddSourceAndDestinationContention(env.work());
    testPauseReleasesSlotAndQueuedCancellation(env.work());
    testInteractivePrioritisationAndVerification(env.work());
  });
}

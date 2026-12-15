#include "config/application_paths.h"
#include "config/config_service.h"
#include "core/files/directory_scanner.h"
#include "core/files/file_display_format.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/config/runtime_file_lock.h"
#include "filemanager/directory/file_sort.h"
#include "filemanager/directory/path_resolution_cache.h"
#include "filemanager/operations/file_operation_manager.h"
#include "filemanager/operations/operation_history.h"
#include "filemanager/places/places_sidebar.h"
#include "filemanager/ui/byte_size_format.h"
#include "filemanager/views/file_list_columns.h"
#include "filemanager/wastebin/wastebin_maintenance_controller.h"
#include "filemanager/wastebin/wastebin_operations.h"
#include "i18n/i18n_service.h"
#include "test_check.h"
#include "test_isolation.h"
#include "ui/dialogs/file_entry_row.h"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <future>
#include <glib.h>
#include <string>
#include <vector>

namespace {
  namespace fs = std::filesystem;
  using namespace filemanager;

  void writeFile(const fs::path& path, std::string_view content) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path);
    TEST_CHECK(out << content);
  }

  void testSizeAndFolderCountPreferences() {
    const nythera::test::ScopedTestEnv env({.prefix = "stage3b-size-format"});
    ConfigService shellConfig(ConfigService::SettingsAccess::InheritanceOnly);
    FileManagerSettings settings(shellConfig);

    TEST_CHECK(settings.sizeFormat() == SizeFormat::Binary);
    TEST_CHECK(settings.showFolderItemCount());

    TEST_CHECK(formatCompactByteSize(1500, SizeFormat::Binary) == "1.5 KiB");
    TEST_CHECK(formatCompactByteSize(1500, SizeFormat::Decimal) == "1.5 kB");
    TEST_CHECK(formatFixedByteSize(1'000'000, SizeFormat::Decimal) == "1.0 MB");

    const FileEntry fileEntry{
        .name = "archive.tar",
        .absPath = env.work() / "archive.tar",
        .isDir = false,
        .size = 2000,
    };
    const FileEntry dirEntry{
        .name = "docs",
        .absPath = env.work() / "docs",
        .isDir = true,
    };

    TEST_CHECK(settings.setSizeFormat(SizeFormat::Decimal));
    TEST_CHECK(settings.setShowFolderItemCount(false));
    const auto fmt = settings.displayFormat();

    TEST_CHECK(
        FileEntryRow::columnText(fileEntry, FileColumn::Size, std::nullopt, {}, true, fmt)
        == "2.0 kB"
    );
    const std::optional<std::uint64_t> suppressedCount =
        settings.showFolderItemCount() ? std::optional<std::uint64_t>{42} : std::nullopt;
    TEST_CHECK(
        FileEntryRow::columnText(dirEntry, FileColumn::Size, suppressedCount, {}, true, fmt) == "—"
    );
  }

  void testDateFormattingConsistencyAndSorting() {
    const nythera::test::ScopedTestEnv env({.prefix = "stage3b-date-format"});
    ConfigService shellConfig(ConfigService::SettingsAccess::InheritanceOnly);
    FileManagerSettings settings(shellConfig);

    std::tm tm{};
    tm.tm_year = 2026 - 1900;
    tm.tm_mon = 6;
    tm.tm_mday = 20;
    tm.tm_hour = 14;
    tm.tm_min = 30;
    tm.tm_sec = 0;
    tm.tm_isdst = -1;
    const auto createdSec = static_cast<std::int64_t>(std::mktime(&tm));
    TEST_CHECK(createdSec > 0);

    const auto nowSys = std::chrono::system_clock::now();
    const auto nowFile = fs::file_time_type::clock::now();
    const auto mtimeFile =
        fs::file_time_type::clock::time_point(nowFile - std::chrono::seconds(90));
    const auto olderFile =
        fs::file_time_type::clock::time_point(nowFile - std::chrono::seconds(3600));

    FileEntry newer{
        .name = "newer.txt",
        .absPath = env.work() / "newer.txt",
        .mtime = mtimeFile,
        .created = static_cast<std::uint64_t>(createdSec),
        .hasCreated = true,
    };
    FileEntry older{
        .name = "older.txt",
        .absPath = env.work() / "older.txt",
        .mtime = olderFile,
        .created = static_cast<std::uint64_t>(createdSec - 600),
        .hasCreated = true,
    };

    // Consistency between file view columnText and Properties unix timestamp formatter
    for (const auto mode :
         {DateTimeFormat::Adaptive,
          DateTimeFormat::Relative,
          DateTimeFormat::Locale,
          DateTimeFormat::Iso,
          DateTimeFormat::Custom}) {
      TEST_CHECK(settings.setDateFormat(mode));
      if (mode == DateTimeFormat::Custom)
        TEST_CHECK(settings.setDateCustomFormat("%Y/%m/%d %H:%M"));
      const auto fmt = settings.displayFormat();
      const auto viewCreated =
          FileEntryRow::columnText(newer, FileColumn::Created, std::nullopt, {}, true, fmt);
      const auto propCreated = nythera::files::formatUnixTimestamp(createdSec, fmt);
      TEST_CHECK(viewCreated == propCreated);

      // Sorting always uses actual FileEntry timestamps regardless of display format
      TEST_CHECK(fileEntryLess(
          older,
          newer,
          FileDialogSortField::Modified,
          FileDialogSortOrder::Ascending,
          true,
          true
      ));
      TEST_CHECK(fileEntryLess(
          newer,
          older,
          FileDialogSortField::Modified,
          FileDialogSortOrder::Descending,
          true,
          true
      ));
    }

    // Relative-time display updates purely from timestamp arithmetic without rescanning
    const nythera::files::FileDisplayFormat relativeFmt{.dateFormat = DateTimeFormat::Relative};
    const std::int64_t t0 = 1'700'000'000;
    TEST_CHECK(nythera::files::formatUnixTimestamp(t0, relativeFmt, t0 + 30) == "Just now");
    TEST_CHECK(nythera::files::formatUnixTimestamp(t0, relativeFmt, t0 + 180) == "3 minutes ago");
  }

  void testWastebinAutoCleanup() {
    const nythera::test::ScopedTestEnv env({.prefix = "stage3b-wastebin-cleanup"});
    ConfigService shellConfig(ConfigService::SettingsAccess::InheritanceOnly);
    FileManagerSettings settings(shellConfig);

    // Disabled by default
    TEST_CHECK(!settings.wastebinAutoCleanupEnabled());
    TEST_CHECK(settings.wastebinAutoCleanupDays() == 30);
    TEST_CHECK(!settings.confirmMoveToWastebin());
    TEST_CHECK(settings.confirmEmptyWastebin());

    // parseTrashDeletionDate checks
    const auto parsed = wastebin_operations::parseTrashDeletionDate("2026-10-01T10:15:30");
    TEST_CHECK(parsed.has_value());
    TEST_CHECK(!wastebin_operations::parseTrashDeletionDate("not-a-date"));
    TEST_CHECK(!wastebin_operations::parseTrashDeletionDate("2026-10-01"));

    // Fail-closed guard when production Wastebin is forbidden and no backend is provided
    const auto guarded = wastebin_operations::runAutoCleanup(30, *parsed + 40 * 86400);
    TEST_CHECK(!guarded.ok);
    TEST_CHECK(guarded.removed == 0);

    // Isolated backend: age boundary, missing date, and future date
    const std::int64_t nowSec = *parsed + 30 * 86400;
    std::vector<std::string> deletedUris;
    wastebin_operations::AutoCleanupBackend backend{
        .listTopLevel =
            [&](GCancellable*, std::vector<wastebin_operations::ExpiredItem>& out, std::string&) {
              out.push_back({"trash:///exact-30d", nowSec - 30 * 86400});
              out.push_back({"trash:///old-45d", nowSec - 45 * 86400});
              out.push_back({"trash:///recent-29d", nowSec - 29 * 86400});
              out.push_back({"trash:///missing-date", std::nullopt});
              out.push_back({"trash:///future-date", nowSec + 3600});
              return true;
            },
        .deleteItem =
            [&](const std::string& uri, GCancellable*, std::string&) {
              deletedUris.push_back(uri);
              return true;
            },
    };
    const auto result = wastebin_operations::runAutoCleanup(30, nowSec, backend);
    TEST_CHECK(result.ok);
    TEST_CHECK(result.inspected == 5);
    TEST_CHECK(result.removed == 2);
    TEST_CHECK(result.skippedMissingDate == 1);
    TEST_CHECK(result.failed == 0);
    TEST_CHECK(deletedUris.size() == 2);
    TEST_CHECK(deletedUris[0] == "trash:///exact-30d");
    TEST_CHECK(deletedUris[1] == "trash:///old-45d");
  }

  void testUndoRedoPreferencesAndUpperBound() {
    const nythera::test::ScopedTestEnv env({.prefix = "stage3b-undo-redo"});

    OperationHistory history;
    TEST_CHECK(history.enabled());
    TEST_CHECK(history.historyLimit() == OperationHistory::kDefaultHistoryLimit);

    const auto makeEntry = [](int i) {
      OperationHistory::Entry e{};
      e.kind = FileOperationKind::CreateFile;
      e.destination = "/tmp/item_" + std::to_string(i);
      e.resultRevision.inode = static_cast<std::uint64_t>(i + 1);
      return e;
    };

    // Disabling clears existing stacks and prevents recording
    history.append({makeEntry(1), makeEntry(2)});
    TEST_CHECK(history.undoCount() == 2);
    history.setEnabled(false);
    TEST_CHECK(history.undoCount() == 0);
    TEST_CHECK(!history.canReplay(true));
    history.append({makeEntry(3)});
    TEST_CHECK(history.undoCount() == 0);

    // Re-enable and verify dynamic shrink
    history.setEnabled(true);
    history.setHistoryLimit(10);
    std::vector<OperationHistory::Entry> batch10;
    batch10.reserve(10);
    for (int i = 0; i < 10; ++i)
      batch10.push_back(makeEntry(i));
    history.append(std::move(batch10));
    TEST_CHECK(history.undoCount() == 10);
    history.setHistoryLimit(3);
    TEST_CHECK(history.undoCount() == 3);
    TEST_CHECK(history.next(true).destination == "/tmp/item_9");

    // Safe upper bound stress test at 256 entries using real filesystem create/undo/redo
    history.setHistoryLimit(OperationHistory::kMaxHistoryLimit);
    TEST_CHECK(history.historyLimit() == 256);

    const fs::path root = env.work() / "undo-stress";
    fs::create_directories(root);
    std::vector<OperationHistory::Entry> stressEntries;
    stressEntries.reserve(300);
    const auto parentId = file_operation_engine::parentIdentity((root / "probe").string());
    for (int i = 0; i < 300; ++i) {
      const fs::path file = root / ("f_" + std::to_string(i) + ".txt");
      writeFile(file, "x");
      const auto rev = file_operation_engine::revision(file.string());
      OperationHistory::record(
          stressEntries,
          FileOperationKind::CreateFile,
          {},
          file.string(),
          std::nullopt,
          rev,
          {},
          parentId,
          {},
          std::vector<std::uint8_t>{'x'}
      );
    }
    TEST_CHECK(stressEntries.size() == 300);
    history.append(std::move(stressEntries));
    TEST_CHECK(history.undoCount() == 256);
    TEST_CHECK(history.next(true).destination == (root / "f_299.txt").string());

    // Replay all 256 undo entries and then redo them back
    for (int i = 0; i < 256; ++i) {
      TEST_CHECK(history.canReplay(true));
      auto entry = history.beginReplay(true);
      GError* error = nullptr;
      const bool ok = OperationHistory::replay(entry, true, nullptr, &error);
      g_clear_error(&error);
      TEST_CHECK(ok);
      history.finishReplay(true, ok, false, entry);
    }
    TEST_CHECK(history.undoCount() == 0);
    TEST_CHECK(history.redoCount() == 256);
    for (int i = 0; i < 256; ++i) {
      TEST_CHECK(history.canReplay(false));
      auto entry = history.beginReplay(false);
      GError* error = nullptr;
      const bool ok = OperationHistory::replay(entry, false, nullptr, &error);
      g_clear_error(&error);
      TEST_CHECK(ok);
      history.finishReplay(false, ok, false, entry);
    }
    TEST_CHECK(history.undoCount() == 256);
    TEST_CHECK(history.redoCount() == 0);
  }

  template <typename Pred> void pumpMainContextUntil(Pred&& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!done()) {
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      if (!g_main_context_iteration(nullptr, FALSE))
        g_usleep(1000);
    }
  }

  void testWastebinCrossProcessCoordinationAndTeardown() {
    const nythera::test::ScopedTestEnv env({.prefix = "stage3b-wastebin-coord"});
    ConfigService shellConfig(ConfigService::SettingsAccess::InheritanceOnly);
    FileManagerSettings settings(shellConfig);
    FilesRuntimeState runtimeState;
    const fs::path lockPath = runtimeState.wastebinLockPath();
    TEST_CHECK(!lockPath.empty());

    // 1. Cross-process lock contention: auto-cleanup defers cleanly without calling backend or
    // updating timestamp.
    {
      FileOperationManager ops;
      ops.setWastebinLockPath(lockPath);
      auto externalLock = RuntimeFileLock::tryAcquire(lockPath);
      TEST_CHECK(externalLock.locked());

      bool backendCalled = false;
      bool completed = false;
      bool wasDeferred = false;
      const auto opId = ops.autoCleanupWastebin({
          .maxAgeDays = 30,
          .nowUnixSec = 1'000'000,
          .minIntervalSec = 3600,
          .ignoreCooldown = false,
          .statePath = runtimeState.statePath(),
          .backend =
              {
                  .listTopLevel =
                      [&](GCancellable*,
                          std::vector<wastebin_operations::ExpiredItem>&,
                          std::string&) {
                        backendCalled = true;
                        return true;
                      },
              },
          .completed = [&](const wastebin_operations::AutoCleanupResult& res, bool deferred) {
            TEST_CHECK(res.ok);
            wasDeferred = deferred;
            completed = true;
          },
      });
      TEST_CHECK(opId != 0);
      pumpMainContextUntil([&] { return completed; });
      TEST_CHECK(wasDeferred);
      TEST_CHECK(!backendCalled);
      TEST_CHECK(!runtimeState.loadWastebinLastAutoCleanup(true).has_value());
    }

    // 2. Shared scheduling / persisted cooldown across separate FileOperationManager instances.
    {
      FileOperationManager ops1;
      ops1.setWastebinLockPath(lockPath);
      bool completed1 = false;
      bool deferred1 = true;
      std::size_t deletedCount = 0;
      ops1.autoCleanupWastebin({
          .maxAgeDays = 30,
          .nowUnixSec = 1'000'000,
          .minIntervalSec = 3600,
          .ignoreCooldown = false,
          .statePath = runtimeState.statePath(),
          .backend = {
              .listTopLevel =
                  [](GCancellable*,
                     std::vector<wastebin_operations::ExpiredItem>& out,
                     std::string&) {
                    out.push_back(
                        {.uri = "trash:///expired", .deletedAtUnixSec = 1'000'000 - 40 * 86400}
                    );
                    return true;
                  },
              .deleteItem =
                  [&](const std::string&, GCancellable*, std::string&) {
                    ++deletedCount;
                    return true;
                  },
          },
          .completed = [&](const wastebin_operations::AutoCleanupResult& res, bool deferred) {
            TEST_CHECK(res.ok && res.removed == 1);
            deferred1 = deferred;
            completed1 = true;
          },
      });
      pumpMainContextUntil([&] { return completed1; });
      TEST_CHECK(!deferred1);
      TEST_CHECK(deletedCount == 1);
      TEST_CHECK(
          runtimeState.loadWastebinLastAutoCleanup(true) == std::optional<std::int64_t>{1'000'000}
      );

      // Second instance within 1 hour defers cleanly under the lock.
      FileOperationManager ops2;
      ops2.setWastebinLockPath(lockPath);
      bool backend2Called = false;
      bool completed2 = false;
      bool deferred2 = false;
      ops2.autoCleanupWastebin({
          .maxAgeDays = 30,
          .nowUnixSec = 1'000'000 + 1800,
          .minIntervalSec = 3600,
          .ignoreCooldown = false,
          .statePath = runtimeState.statePath(),
          .backend =
              {
                  .listTopLevel =
                      [&](GCancellable*,
                          std::vector<wastebin_operations::ExpiredItem>&,
                          std::string&) {
                        backend2Called = true;
                        return true;
                      },
              },
          .completed = [&](const wastebin_operations::AutoCleanupResult& res, bool deferred) {
            TEST_CHECK(res.ok);
            deferred2 = deferred;
            completed2 = true;
          },
      });
      pumpMainContextUntil([&] { return completed2; });
      TEST_CHECK(deferred2);
      TEST_CHECK(!backend2Called);

      // After 1 hour elapses, cleanup runs again and updates timestamp.
      bool completed3 = false;
      bool deferred3 = true;
      ops2.autoCleanupWastebin({
          .maxAgeDays = 30,
          .nowUnixSec = 1'000'000 + 3600,
          .minIntervalSec = 3600,
          .ignoreCooldown = false,
          .statePath = runtimeState.statePath(),
          .backend =
              {
                  .listTopLevel = [](GCancellable*,
                                     std::vector<wastebin_operations::ExpiredItem>&,
                                     std::string&) { return true; },
              },
          .completed = [&](const wastebin_operations::AutoCleanupResult& res, bool deferred) {
            TEST_CHECK(res.ok);
            deferred3 = deferred;
            completed3 = true;
          },
      });
      pumpMainContextUntil([&] { return completed3; });
      TEST_CHECK(!deferred3);
      TEST_CHECK(
          runtimeState.loadWastebinLastAutoCleanup(true) == std::optional<std::int64_t>{1'003'600}
      );
    }

    // 2b. Cross-process preference-change deduplication via policyToken.
    {
      FileOperationManager ops1;
      ops1.setWastebinLockPath(lockPath);
      bool backend1Called = false;
      bool completed1 = false;
      bool deferred1 = true;
      ops1.autoCleanupWastebin({
          .maxAgeDays = 14,
          .nowUnixSec = 1'010'000,
          .minIntervalSec = 3600,
          .ignoreCooldown = false,
          .policyToken = "days=14@12345:678",
          .statePath = runtimeState.statePath(),
          .backend =
              {
                  .listTopLevel =
                      [&](GCancellable*,
                          std::vector<wastebin_operations::ExpiredItem>&,
                          std::string&) {
                        backend1Called = true;
                        return true;
                      },
              },
          .completed = [&](const wastebin_operations::AutoCleanupResult& res, bool deferred) {
            TEST_CHECK(res.ok);
            deferred1 = deferred;
            completed1 = true;
          },
      });
      pumpMainContextUntil([&] { return completed1; });
      TEST_CHECK(backend1Called);
      TEST_CHECK(!deferred1);
      const auto rec1 = runtimeState.loadWastebinAutoCleanupRecord(true);
      TEST_CHECK(rec1.has_value());
      TEST_CHECK(rec1->timestampSec == 1'010'000);
      TEST_CHECK(rec1->policyToken == "days=14@12345:678");

      // Second instance observing the same preference change defers with zero backend calls.
      FileOperationManager ops2;
      ops2.setWastebinLockPath(lockPath);
      bool backend2Called = false;
      bool completed2 = false;
      bool deferred2 = false;
      ops2.autoCleanupWastebin({
          .maxAgeDays = 14,
          .nowUnixSec = 1'010'005,
          .minIntervalSec = 3600,
          .ignoreCooldown = false,
          .policyToken = "days=14@12345:678",
          .statePath = runtimeState.statePath(),
          .backend =
              {
                  .listTopLevel =
                      [&](GCancellable*,
                          std::vector<wastebin_operations::ExpiredItem>&,
                          std::string&) {
                        backend2Called = true;
                        return true;
                      },
              },
          .completed = [&](const wastebin_operations::AutoCleanupResult& res, bool deferred) {
            TEST_CHECK(res.ok);
            deferred2 = deferred;
            completed2 = true;
          },
      });
      pumpMainContextUntil([&] { return completed2; });
      TEST_CHECK(deferred2);
      TEST_CHECK(!backend2Called);

      // Distinct preference change runs once and updates the persisted policyToken.
      bool backend3Called = false;
      bool completed3 = false;
      bool deferred3 = true;
      ops2.autoCleanupWastebin({
          .maxAgeDays = 7,
          .nowUnixSec = 1'010'010,
          .minIntervalSec = 3600,
          .ignoreCooldown = false,
          .policyToken = "days=7@12346:678",
          .statePath = runtimeState.statePath(),
          .backend =
              {
                  .listTopLevel =
                      [&](GCancellable*,
                          std::vector<wastebin_operations::ExpiredItem>&,
                          std::string&) {
                        backend3Called = true;
                        return true;
                      },
              },
          .completed = [&](const wastebin_operations::AutoCleanupResult& res, bool deferred) {
            TEST_CHECK(res.ok);
            deferred3 = deferred;
            completed3 = true;
          },
      });
      pumpMainContextUntil([&] { return completed3; });
      TEST_CHECK(backend3Called);
      TEST_CHECK(!deferred3);
      const auto rec2 = runtimeState.loadWastebinAutoCleanupRecord(true);
      TEST_CHECK(rec2.has_value());
      TEST_CHECK(rec2->timestampSec == 1'010'010);
      TEST_CHECK(rec2->policyToken == "days=7@12346:678");
    }

    // 3. Competing manual operations, usesMount(), cancellation, and worker teardown.
    {
      bool manualFinished = false;
      bool manualCancelled = false;
      bool emptyEnumerateCalled = false;
      FileOperationManager ops(
          [&](const FileOperationManager::Operation& op) {
            if (op.kind == FileOperationManager::Kind::EmptyWastebin && op.finished) {
              manualFinished = true;
              manualCancelled = op.cancelled;
            }
          },
          {.enumerateTopLevel = [&](GCancellable*, std::vector<std::string>&, std::string&) {
            emptyEnumerateCalled = true;
            return true;
          }}
      );
      ops.setWastebinLockPath(lockPath);

      std::promise<void> entered;
      std::promise<void> release;
      std::shared_future<void> releaseFuture = release.get_future().share();
      bool cleanupDone = false;
      ops.autoCleanupWastebin({
          .maxAgeDays = 30,
          .nowUnixSec = 2'000'000,
          .minIntervalSec = 3600,
          .ignoreCooldown = true,
          .statePath = runtimeState.statePath(),
          .backend =
              {
                  .listTopLevel =
                      [&](GCancellable*,
                          std::vector<wastebin_operations::ExpiredItem>&,
                          std::string&) {
                        entered.set_value();
                        releaseFuture.wait();
                        return true;
                      },
              },
          .completed = [&](const wastebin_operations::AutoCleanupResult&, bool) {
            cleanupDone = true;
          },
      });
      entered.get_future().wait();

      TEST_CHECK(ops.active());
      TEST_CHECK(ops.hasActiveWastebinAutoCleanup());
      TEST_CHECK(ops.usesMount("/mnt/external"));

      // Manual EmptyWastebin starts asynchronously and waits off-thread; cancelling while waiting
      // exits cleanly.
      const auto manualId = ops.emptyWastebin(true);
      TEST_CHECK(manualId != 0);
      ops.cancel(manualId);
      pumpMainContextUntil([&] { return manualFinished; });
      TEST_CHECK(manualCancelled);
      TEST_CHECK(!emptyEnumerateCalled);

      release.set_value();
      pumpMainContextUntil([&] { return cleanupDone; });
      TEST_CHECK(!ops.active());
      TEST_CHECK(!ops.hasActiveWastebinAutoCleanup());

      // Lock must be released on completion.
      {
        auto probe = RuntimeFileLock::tryAcquire(lockPath);
        TEST_CHECK(probe.locked());
      }

      // Worker teardown drains blocked cleanup and releases the lock.
      std::promise<void> entered2;
      std::promise<void> release2;
      std::shared_future<void> releaseFuture2 = release2.get_future().share();
      ops.autoCleanupWastebin({
          .maxAgeDays = 30,
          .nowUnixSec = 3'000'000,
          .minIntervalSec = 3600,
          .ignoreCooldown = true,
          .statePath = runtimeState.statePath(),
          .backend = {
              .listTopLevel = [&](GCancellable* c,
                                  std::vector<wastebin_operations::ExpiredItem>&,
                                  std::string&) {
                entered2.set_value();
                while (c != nullptr
                       && !g_cancellable_is_cancelled(c)
                       && releaseFuture2.wait_for(std::chrono::milliseconds(5))
                           != std::future_status::ready) {
                }
                return true;
              },
          },
      });
      entered2.get_future().wait();
      ops.shutdown();
      auto postShutdownLock = RuntimeFileLock::tryAcquire(lockPath);
      TEST_CHECK(postShutdownLock.locked());
    }

    // 4. Device removal protection when another process holds the Wastebin lock.
    {
      FileOperationManager ops;
      ops.setWastebinLockPath(lockPath);
      PathResolutionCache pathCache;
      std::string statusMsg;
      PlacesSidebarController places(
          settings,
          runtimeState,
          ops,
          pathCache,
          {
              .onStatus = [&](std::string msg) { statusMsg = std::move(msg); },
          }
      );
      auto externalLock = RuntimeFileLock::tryAcquire(lockPath);
      TEST_CHECK(externalLock.locked());
      Place usbPlace;
      usbPlace.identity = "dev:/dev/sdb1";
      usbPlace.label = "USB";
      usbPlace.path = "/mnt/usb";
      usbPlace.mounted = true;
      places.operatePlace(usbPlace, PlaceOperation::Unmount);
      TEST_CHECK(statusMsg == "Wait for Wastebin operations to finish before removing this device");
      TEST_CHECK(!places.hasActiveDeviceOperations());
    }
  }

  void testFilesRuntimeStatePersistenceAndConcurrency() {
    const nythera::test::ScopedTestEnv env({.prefix = "stage3b-runtime-state"});
    FilesRuntimeState a;
    FilesRuntimeState b;

    TEST_CHECK(a.saveSidebarWidth(256.0F));
    TEST_CHECK(a.saveMainWindowGeometry({900, 700, true}));
    TEST_CHECK(b.savePreviewWidth(360.0F));
    TEST_CHECK(b.saveWastebinLastAutoCleanup(1'234'567));

    FilesRuntimeState c;
    TEST_CHECK(c.loadSidebarWidth(220.0F, 150.0F, 500.0F) == 256.0F);
    const auto geom = c.loadMainWindowGeometry();
    TEST_CHECK(geom.has_value() && geom->width == 900 && geom->height == 700 && geom->maximized);
    TEST_CHECK(c.loadPreviewWidth() == 360.0F);
    TEST_CHECK(c.loadWastebinLastAutoCleanup() == std::optional<std::int64_t>{1'234'567});
  }

  void testWastebinPolicyTokenReliability() {
    const nythera::test::ScopedTestEnv env({.prefix = "stage3b-wastebin-policy-token"});
    ConfigService shellConfig(ConfigService::SettingsAccess::InheritanceOnly);

    const fs::path configDir =
        fs::path(FileUtils::applicationConfigDir(FileUtils::Application::Files));
    const fs::path configPath = configDir / "config.toml";
    const fs::path extraPath = configDir / "extra.toml";
    const fs::path lockPath = env.work() / "runtime" / "wastebin.lock";

    auto runCleanupOnce = [&](FileOperationManager& ops,
                              FilesRuntimeState& state,
                              int maxAgeDays,
                              std::int64_t nowUnixSec,
                              const std::string& token,
                              bool& outDeferred,
                              int& runCounter) {
      std::promise<bool> done;
      ops.autoCleanupWastebin({
          .maxAgeDays = maxAgeDays,
          .nowUnixSec = nowUnixSec,
          .minIntervalSec = 3600,
          .ignoreCooldown = false,
          .policyToken = token,
          .statePath = state.statePath(),
          .backend =
              {
                  .listTopLevel =
                      [&](GCancellable*,
                          std::vector<wastebin_operations::ExpiredItem>&,
                          std::string&) {
                        ++runCounter;
                        return true;
                      },
              },
          .completed = [&](const wastebin_operations::AutoCleanupResult&, bool deferred) {
            done.set_value(deferred);
          },
      });
      auto future = done.get_future();
      GMainContext* ctx = g_main_context_default();
      while (future.wait_for(std::chrono::milliseconds(5)) != std::future_status::ready)
        g_main_context_iteration(ctx, FALSE);
      outDeferred = future.get();
    };

    // A. Retention change in an included file triggers cleanup once across two instances.
    writeFile(
        extraPath,
        "[files]\nwastebin_auto_cleanup_enabled = true\nwastebin_auto_cleanup_days = 30\n"
    );
    writeFile(configPath, "[include]\nfiles = [\"extra.toml\"]\n");

    FileManagerSettings s1(shellConfig);
    FileManagerSettings s2(shellConfig);
    FilesRuntimeState state1;
    FilesRuntimeState state2;
    FileOperationManager ops1;
    FileOperationManager ops2;
    ops1.setWastebinLockPath(lockPath);
    ops2.setWastebinLockPath(lockPath);
    WastebinMaintenanceController c1(s1, state1, ops1, {});
    WastebinMaintenanceController c2(s2, state2, ops2, {});

    const std::string token30 = c1.computePreferencePolicyToken();
    TEST_CHECK(token30 == c2.computePreferencePolicyToken());
    int runs1 = 0;
    int runs2 = 0;
    bool deferred = false;
    runCleanupOnce(ops1, state1, s1.wastebinAutoCleanupDays(), 1'000'000, token30, deferred, runs1);
    TEST_CHECK(!deferred && runs1 == 1);

    writeFile(
        extraPath,
        "[files]\nwastebin_auto_cleanup_enabled = true\nwastebin_auto_cleanup_days = 7\n"
    );
    TEST_CHECK(s1.reload());
    TEST_CHECK(s2.reload());
    const std::string token7 = c1.computePreferencePolicyToken();
    TEST_CHECK(s1.wastebinAutoCleanupDays() == 7 && s2.wastebinAutoCleanupDays() == 7);
    TEST_CHECK(token7 == c2.computePreferencePolicyToken());
    TEST_CHECK(token7 != token30);

    runCleanupOnce(ops1, state1, s1.wastebinAutoCleanupDays(), 1'000'010, token7, deferred, runs1);
    TEST_CHECK(!deferred && runs1 == 2);
    runCleanupOnce(
        ops2,
        state2,
        s2.wastebinAutoCleanupDays(),
        1'000'011,
        c2.computePreferencePolicyToken(),
        deferred,
        runs2
    );
    TEST_CHECK(deferred && runs2 == 0);

    // B. Symlink target edit and symlink swap both update policy token and deduplicate across
    // instances.
    const fs::path includedDir = env.work() / "included";
    const fs::path policyA = includedDir / "policy_a.toml";
    const fs::path policyB = includedDir / "policy_b.toml";
    const fs::path policyOff = includedDir / "policy_off.toml";
    const fs::path policyLink = configDir / "policy.toml";
    writeFile(
        policyA,
        "[files]\nwastebin_auto_cleanup_enabled = true\nwastebin_auto_cleanup_days = 30\n"
    );
    writeFile(
        policyB,
        "[files]\nwastebin_auto_cleanup_enabled = true\nwastebin_auto_cleanup_days = 14\n"
    );
    writeFile(
        policyOff,
        "[files]\nwastebin_auto_cleanup_enabled = false\nwastebin_auto_cleanup_days = 30\n"
    );
    fs::remove(extraPath);
    fs::create_symlink(policyA, policyLink);
    writeFile(configPath, "[include]\nfiles = [\"policy.toml\"]\n");

    TEST_CHECK(s1.reload());
    TEST_CHECK(s2.reload());
    const std::string tokenSymA = c1.computePreferencePolicyToken();
    TEST_CHECK(tokenSymA == c2.computePreferencePolicyToken());
    runCleanupOnce(
        ops1,
        state1,
        s1.wastebinAutoCleanupDays(),
        1'000'020,
        tokenSymA,
        deferred,
        runs1
    );
    TEST_CHECK(!deferred && runs1 == 3);

    fs::remove(policyLink);
    fs::create_symlink(policyB, policyLink);
    TEST_CHECK(s1.reload());
    TEST_CHECK(s2.reload());
    const std::string tokenSymB = c1.computePreferencePolicyToken();
    TEST_CHECK(s1.wastebinAutoCleanupDays() == 14 && s2.wastebinAutoCleanupDays() == 14);
    TEST_CHECK(tokenSymB == c2.computePreferencePolicyToken());
    TEST_CHECK(tokenSymB != tokenSymA);
    runCleanupOnce(
        ops1,
        state1,
        s1.wastebinAutoCleanupDays(),
        1'000'030,
        tokenSymB,
        deferred,
        runs1
    );
    TEST_CHECK(!deferred && runs1 == 4);
    runCleanupOnce(
        ops2,
        state2,
        s2.wastebinAutoCleanupDays(),
        1'000'031,
        c2.computePreferencePolicyToken(),
        deferred,
        runs2
    );
    TEST_CHECK(deferred && runs2 == 0);

    // Change only the target timestamp. A size or inode change must not mask
    // a missing mtime check, even on filesystems with coarse timestamps.
    const auto previousWrite = fs::last_write_time(policyB);
    fs::last_write_time(policyB, previousWrite + std::chrono::seconds(2));
    TEST_CHECK(fs::last_write_time(policyB) != previousWrite);
    TEST_CHECK(s1.reload());
    TEST_CHECK(c1.computePreferencePolicyToken() != tokenSymB);

    // C. Disabling and re-enabling (even by swapping back to unmodified policyA) triggers cleanup
    // once.
    fs::remove(policyLink);
    fs::create_symlink(policyOff, policyLink);
    TEST_CHECK(s1.reload());
    TEST_CHECK(s2.reload());
    TEST_CHECK(!s1.wastebinAutoCleanupEnabled() && !s2.wastebinAutoCleanupEnabled());
    c1.sync(false, true);

    fs::remove(policyLink);
    fs::create_symlink(policyA, policyLink);
    TEST_CHECK(s1.reload());
    TEST_CHECK(s2.reload());
    TEST_CHECK(s1.wastebinAutoCleanupEnabled() && s2.wastebinAutoCleanupEnabled());
    const std::string tokenReenabled = c1.computePreferencePolicyToken();
    TEST_CHECK(tokenReenabled == c2.computePreferencePolicyToken());
    runCleanupOnce(
        ops1,
        state1,
        s1.wastebinAutoCleanupDays(),
        1'000'040,
        tokenReenabled,
        deferred,
        runs1
    );
    TEST_CHECK(!deferred && runs1 == 5);
    runCleanupOnce(
        ops2,
        state2,
        s2.wastebinAutoCleanupDays(),
        1'000'041,
        c2.computePreferencePolicyToken(),
        deferred,
        runs2
    );
    TEST_CHECK(deferred && runs2 == 0);

    // D. Unrelated configuration changes in config.toml do not alter the policy token or trigger
    // cleanup.
    writeFile(
        configPath,
        "[include]\nfiles = [\"policy.toml\"]\n\n[files]\nconfirm_move_to_wastebin = true\n"
    );
    TEST_CHECK(s1.reload());
    TEST_CHECK(c1.computePreferencePolicyToken() == tokenReenabled);
    runCleanupOnce(
        ops1,
        state1,
        s1.wastebinAutoCleanupDays(),
        1'000'050,
        c1.computePreferencePolicyToken(),
        deferred,
        runs1
    );
    TEST_CHECK(deferred && runs1 == 5);
  }
} // namespace

int main() {
  i18n::Service::instance().init("en");
  testSizeAndFolderCountPreferences();
  testDateFormattingConsistencyAndSorting();
  testWastebinAutoCleanup();
  testUndoRedoPreferencesAndUpperBound();
  testWastebinCrossProcessCoordinationAndTeardown();
  testFilesRuntimeStatePersistenceAndConcurrency();
  testWastebinPolicyTokenReliability();
  return 0;
}

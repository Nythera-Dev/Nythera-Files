#include "core/files/storage_identity.h"
#include "filemanager/directory/directory_session.h"
#include "filemanager/directory/file_entry_info.h"
#include "filemanager/gio_file_size.h"
#include "test_isolation.h"
#include "test_main_context.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace {
  using nythera::test::pumpUntil;
  namespace fs = std::filesystem;

  void writeBytes(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary);
    TEST_CHECK(out.write(bytes.data(), static_cast<std::streamsize>(bytes.size())));
  }

  const FileEntry* findEntry(const filemanager::DirectorySession& session, std::string_view name) {
    const auto it = std::ranges::find(session.entries(), name, &FileEntry::name);
    return it == session.entries().end() ? nullptr : &*it;
  }

  using namespace std::string_view_literals;
  constexpr auto kPngHeader =
      "\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR\x00\x00\x00\x01\x00\x00\x00\x01\x08\x02\x00\x00\x00"sv;

  void testDirectoryEntrySizeMetadata() {
    g_autoptr(GFileInfo) info = g_file_info_new();
    g_file_info_set_file_type(info, G_FILE_TYPE_REGULAR);
    g_file_info_set_attribute_uint64(info, G_FILE_ATTRIBUTE_TIME_MODIFIED, 0);
    TEST_CHECK(!filemanager::gioFileSize(info));
    TEST_CHECK(filemanager::makeFileEntry(info, "file").size == 0);

    g_file_info_set_size(info, -1);
    TEST_CHECK(filemanager::makeFileEntry(info, "file").size == 0);
    TEST_CHECK(!filemanager::gioFileSize(info));

    g_file_info_set_size(info, 0);
    TEST_CHECK(filemanager::gioFileSize(info) == 0);
    TEST_CHECK(filemanager::makeFileEntry(info, "file").size == 0);

    g_file_info_set_size(info, 123);
    TEST_CHECK(filemanager::makeFileEntry(info, "file").size == 123);
  }

  void testLocalRetainsContentSniffing(const fs::path& dir) {
    bool loaded = false;
    filemanager::DirectorySession session(
        dir,
        filemanager::DirectorySession::Callbacks{
            .onEntriesLoaded = [&](bool) { loaded = true; },
            .isRemoteFilesystem = [](const fs::path&) { return false; },
        }
    );
    session.enumerate(dir);
    pumpUntil([&] { return loaded; });

    const auto* png = findEntry(session, "sample.png");
    TEST_CHECK(png != nullptr);
    TEST_CHECK(png->type == "image/png");

    const auto* sniffed = findEntry(session, "sniffed_no_ext");
    TEST_CHECK(sniffed != nullptr);
    TEST_CHECK(sniffed->type == "image/png");
    session.shutdown();
  }

  void testRemoteUsesFastContentTypeWithoutSniffing(const fs::path& dir) {
    bool loaded = false;
    filemanager::DirectorySession session(
        dir,
        filemanager::DirectorySession::Callbacks{
            .onEntriesLoaded = [&](bool) { loaded = true; },
            .isRemoteFilesystem = [](const fs::path&) { return true; },
        }
    );
    session.enumerate(dir);
    pumpUntil([&] { return loaded; });

    const auto* png = findEntry(session, "sample.png");
    TEST_CHECK(png != nullptr);
    TEST_CHECK(png->type == "image/png");

    const auto* unsniffed = findEntry(session, "sniffed_no_ext");
    TEST_CHECK(unsniffed != nullptr);
    TEST_CHECK(unsniffed->type == "application/octet-stream");
    session.shutdown();
  }

  void testPrivateMountInAdminSession(const fs::path& dir) {
    bool loaded = false;
    int helperCalls = 0;
    filemanager::DirectorySession session(dir, {.onEntriesLoaded = [&](bool) { loaded = true; }});
    session.setPrivilegedBackend({
        .isActive = [] { return true; },
        .requiresUserAccess = [&](const fs::path& path) { return path == dir; },
        .enumerateDirectory =
            [&](const fs::path&, bool, const auto&, const auto&) {
              ++helperCalls;
              return filemanager::kInvalidAdminRequestId;
            },
    });
    session.enumerate(dir);
    pumpUntil([&] { return loaded; });
    TEST_CHECK(session.usesUserMount() && session.isPrivilegedBackendActive());
    TEST_CHECK(helperCalls == 0 && findEntry(session, "sample.png"));
    TEST_CHECK(session.privilegedListingId() == filemanager::kInvalidAdminRequestId);
    session.navigate(dir.parent_path(), true);
    TEST_CHECK(!session.usesUserMount() && helperCalls == 1);
    TEST_CHECK(session.entries().empty());
  }

  void testRemoteFilesystemClassification(const fs::path& dir) {
    TEST_CHECK(!filemanager::isRemoteDirectoryPath(fs::path{}));
    TEST_CHECK(!filemanager::isRemoteDirectoryPath(dir));

    TEST_CHECK(nythera::files::isRemoteFilesystemType("fuse.rclone"));
    TEST_CHECK(nythera::files::isRemoteFilesystemType("fuse.gvfsd-fuse"));
    TEST_CHECK(nythera::files::isRemoteFilesystemType("nfs4"));
    TEST_CHECK(nythera::files::isRemoteFilesystemType("cifs"));
    TEST_CHECK(nythera::files::isRemoteFilesystemType("smb3"));
    TEST_CHECK(!nythera::files::isRemoteFilesystemType("btrfs"));
    TEST_CHECK(!nythera::files::isRemoteFilesystemType("ext4"));
    TEST_CHECK(!nythera::files::isRemoteFilesystemType("tmpfs"));
  }

  void testRemoteMonitorFindsCreatedFile(const fs::path& dir) {
    bool loaded = false;
    std::size_t entriesChanged = 0;
    filemanager::DirectorySession session(
        dir,
        filemanager::DirectorySession::Callbacks{
            .onEntriesLoaded = [&](bool) { loaded = true; },
            .onEntriesChanged = [&] { ++entriesChanged; },
            .isRemoteFilesystem = [](const fs::path&) { return true; },
        }
    );
    session.enumerate(dir);
    pumpUntil([&] { return loaded; });

    const auto createdPath = dir / "created_after_enumeration";
    writeBytes(createdPath, kPngHeader);
    pumpUntil([&] { return findEntry(session, createdPath.filename().string()) != nullptr; });
    TEST_CHECK(
        findEntry(session, createdPath.filename().string())->type == "application/octet-stream"
    );
    TEST_CHECK(entriesChanged > 0);
    session.shutdown();
  }

  void
  testRemoteAndLocalNavigationClassification(const fs::path& localDir, const fs::path& remoteDir) {
    bool loaded = false;
    filemanager::DirectorySession session(
        localDir,
        filemanager::DirectorySession::Callbacks{
            .onEntriesLoaded = [&](bool) { loaded = true; },
            .isRemoteFilesystem = [&](const fs::path& path) { return path == remoteDir; },
        }
    );

    session.enumerate(localDir);
    pumpUntil([&] { return loaded; });
    TEST_CHECK(findEntry(session, "sniffed_no_ext") != nullptr);
    TEST_CHECK(findEntry(session, "sniffed_no_ext")->type == "image/png");

    loaded = false;
    session.navigate(remoteDir, false);
    pumpUntil([&] { return loaded; });
    TEST_CHECK(findEntry(session, "sniffed_no_ext") != nullptr);
    TEST_CHECK(findEntry(session, "sniffed_no_ext")->type == "application/octet-stream");

    loaded = false;
    session.navigate(localDir, false);
    pumpUntil([&] { return loaded; });
    TEST_CHECK(findEntry(session, "sniffed_no_ext") != nullptr);
    TEST_CHECK(findEntry(session, "sniffed_no_ext")->type == "image/png");
    session.shutdown();
  }

  void testEnumerationSpanningMultipleBatches(const fs::path& dir) {
    constexpr std::size_t entryCount = 260;
    for (std::size_t i = 0; i < entryCount; ++i)
      writeBytes(dir / std::format("entry-{:03}", i), kPngHeader);

    std::size_t loadCount = 0;
    filemanager::DirectorySession session(
        dir,
        filemanager::DirectorySession::Callbacks{
            .onEntriesLoaded = [&](bool) { ++loadCount; },
            .isRemoteFilesystem = [](const fs::path&) { return true; },
        }
    );
    session.enumerate(dir);
    pumpUntil([&] { return loadCount > 0; });
    TEST_CHECK(session.entries().size() == entryCount);
    TEST_CHECK(loadCount == 1);
    const auto* const expectedType = "application/octet-stream";
    for (std::size_t i = 0; i < entryCount; ++i) {
      const auto name = std::format("entry-{:03}", i);
      const auto* entry = findEntry(session, name);
      TEST_CHECK(entry != nullptr);
      TEST_CHECK(entry->type == expectedType);
    }
    session.shutdown();
  }

  void testStaleMonitorResultAfterNavigation(const fs::path& dir, const fs::path& destination) {
    bool initialLoadComplete = false;
    bool destinationLoadComplete = false;
    bool navigatedFromMonitorResult = false;
    bool publishedStaleEntry = false;
    filemanager::DirectorySession* sessionPtr = nullptr;
    filemanager::DirectorySession session(
        dir,
        filemanager::DirectorySession::Callbacks{
            .onEntriesLoaded =
                [&](bool) {
                  if (navigatedFromMonitorResult)
                    destinationLoadComplete = true;
                  else
                    initialLoadComplete = true;
                },
            .onEntriesChanged =
                [&] {
                  if (navigatedFromMonitorResult && findEntry(*sessionPtr, "stale_monitor_result"))
                    publishedStaleEntry = true;
                },
            .onMonitorQueryCompleted =
                [&] {
                  if (navigatedFromMonitorResult)
                    return;
                  navigatedFromMonitorResult = true;
                  sessionPtr->navigate(destination, false);
                },
            .isRemoteFilesystem = [](const fs::path&) { return true; },
        }
    );
    sessionPtr = &session;
    session.enumerate(dir);
    pumpUntil([&] { return initialLoadComplete; });

    const auto stalePath = dir / "stale_monitor_result";
    writeBytes(stalePath, kPngHeader);
    pumpUntil([&] { return destinationLoadComplete; });
    TEST_CHECK(!publishedStaleEntry);
    TEST_CHECK(session.path() == destination);
    TEST_CHECK(findEntry(session, "stale_monitor_result") == nullptr);
    TEST_CHECK(findEntry(session, "destination.txt") != nullptr);
    session.shutdown();
  }

  void testNavigationSupersedesOutstandingEnumeration(
      const fs::path& firstDir,
      const fs::path& secondDir
  ) {
    struct DeferredEnumeration {
      std::function<void(const std::vector<filemanager::AdminDirEntryRecord>&)> onBatch;
      std::function<void(bool, bool, const std::string&)> onComplete;
    };
    std::vector<DeferredEnumeration> requests;
    bool loaded = false;
    filemanager::DirectorySession session(
        firstDir,
        filemanager::DirectorySession::Callbacks{
            .onEntriesLoaded = [&](bool) { loaded = true; },
        }
    );
    session.setPrivilegedBackend(
        filemanager::DirectorySession::PrivilegedBackend{
            .isActive = [] { return true; },
            .enumerateDirectory =
                [&](const fs::path&, bool, auto onBatch, auto onComplete) {
                  requests.push_back({std::move(onBatch), std::move(onComplete)});
                  return static_cast<filemanager::AdminRequestId>(requests.size());
                },
            .cancelRequest = [](filemanager::AdminRequestId) {},
        }
    );

    session.enumerate(firstDir);
    session.navigate(secondDir, false);
    TEST_CHECK(requests.size() == 2);

    const std::vector<filemanager::AdminDirEntryRecord> staleBatch{{.name = "stale.txt"}};
    requests[0].onBatch(staleBatch);
    requests[0].onComplete(true, true, {});
    TEST_CHECK(!loaded);
    TEST_CHECK(session.entries().empty());

    const std::vector<filemanager::AdminDirEntryRecord> currentBatch{{.name = "current.txt"}};
    requests[1].onBatch(currentBatch);
    requests[1].onComplete(true, true, {});
    TEST_CHECK(loaded);
    TEST_CHECK(findEntry(session, "current.txt") != nullptr);
    TEST_CHECK(findEntry(session, "stale.txt") == nullptr);
    session.shutdown();
  }
} // namespace

int main() {
  nythera::test::ScopedTestEnv env({.prefix = "nythera-directory-session-test"});
  testDirectoryEntrySizeMetadata();
  const auto dir = env.work() / "enum-fixture";
  fs::create_directories(dir);
  writeBytes(dir / "sample.png", kPngHeader);
  writeBytes(dir / "sniffed_no_ext", kPngHeader);

  testLocalRetainsContentSniffing(dir);
  testRemoteUsesFastContentTypeWithoutSniffing(dir);
  testRemoteFilesystemClassification(dir);

  const auto remoteDir = env.work() / "remote-monitor-fixture";
  const auto secondDir = env.work() / "second-fixture";
  const auto batchDir = env.work() / "batch-fixture";
  const auto staleMonitorDir = env.work() / "stale-monitor-fixture";
  fs::create_directories(remoteDir);
  fs::create_directories(secondDir);
  fs::create_directories(batchDir);
  fs::create_directories(staleMonitorDir);
  writeBytes(remoteDir / "sniffed_no_ext", kPngHeader);
  writeBytes(secondDir / "destination.txt", "destination directory");
  testRemoteMonitorFindsCreatedFile(remoteDir);
  testRemoteAndLocalNavigationClassification(dir, remoteDir);
  testEnumerationSpanningMultipleBatches(batchDir);
  testNavigationSupersedesOutstandingEnumeration(dir, secondDir);
  testStaleMonitorResultAfterNavigation(staleMonitorDir, secondDir);
  testPrivateMountInAdminSession(dir);
  return 0;
}

#include "core/files/storage_identity.h"
#include "filemanager/directory/directory_session.h"
#include "test_isolation.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <gio/gio.h>
#include <string>
#include <string_view>
#include <thread>

namespace {
  using namespace std::chrono_literals;
  namespace fs = std::filesystem;

  void writeBytes(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary);
    TEST_CHECK(out.write(bytes.data(), static_cast<std::streamsize>(bytes.size())));
  }

  template <class Predicate> void await(Predicate predicate) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!predicate() && std::chrono::steady_clock::now() < deadline) {
      while (g_main_context_iteration(nullptr, false)) {
      }
      std::this_thread::sleep_for(2ms);
    }
    while (g_main_context_iteration(nullptr, false)) {
    }
    TEST_CHECK(predicate());
  }

  const FileEntry* findEntry(const filemanager::DirectorySession& session, std::string_view name) {
    const auto it = std::ranges::find(session.entries(), name, &FileEntry::name);
    return it == session.entries().end() ? nullptr : &*it;
  }

  // Minimal 1x1 PNG header + IHDR + IEND so GIO content-type sniffing identifies image/png.
  constexpr std::string_view kPngHeader(
      "\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR\x00\x00\x00\x01\x00\x00\x00\x01\x08\x02\x00\x00\x00",
      33
  );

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
    await([&] { return loaded; });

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
    await([&] { return loaded; });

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
    await([&] { return loaded; });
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
} // namespace

int main() {
  nythera::test::ScopedTestEnv env({.prefix = "nythera-directory-session-test"});
  const auto dir = env.work() / "enum-fixture";
  fs::create_directories(dir);
  writeBytes(dir / "sample.png", kPngHeader);
  writeBytes(dir / "sniffed_no_ext", kPngHeader);

  testLocalRetainsContentSniffing(dir);
  testRemoteUsesFastContentTypeWithoutSniffing(dir);
  testRemoteFilesystemClassification(dir);
  testPrivateMountInAdminSession(dir);
  return 0;
}

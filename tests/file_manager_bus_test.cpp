#include "core/files/resource_paths.h"
#include "filemanager/app/file_manager.h"
#include "filemanager/app/files_identity.h"
#include "test_isolation.h"

#include <chrono>
#include <fstream>

class FileManagerTestAccess {
public:
  static auto& tabs(FileManager& manager) { return manager.m_tabs; }
  static bool
  open(FileManager& manager, bool reveal, const std::vector<std::filesystem::path>& paths) {
    return manager.m_session.openExternalPaths(reveal, paths);
  }
};

namespace {
  namespace fs = std::filesystem;
  constexpr auto kName = "org.freedesktop.FileManager1";

  void waitFor(const auto& predicate) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!predicate()) {
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      if (!g_main_context_iteration(nullptr, FALSE))
        g_usleep(1000);
    }
  }

  bool request(GDBusConnection* bus, const char* method, const char* const* uris) {
    struct Reply {
      bool done = false;
      bool success = false;
    } reply;
    g_dbus_connection_call(
        bus,
        kName,
        "/org/freedesktop/FileManager1",
        kName,
        method,
        g_variant_new("(^ass)", uris, "fixture-token"),
        nullptr,
        G_DBUS_CALL_FLAGS_NO_AUTO_START,
        3000,
        nullptr,
        [](GObject* source, GAsyncResult* result, gpointer data) {
          auto& response = *static_cast<Reply*>(data);
          g_autoptr(GVariant) value =
              g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, nullptr);
          response.success = value != nullptr;
          response.done = true;
        },
        &reply
    );
    waitFor([&] { return reply.done; });
    return reply.success;
  }
} // namespace

int main() {
  return nythera::test::runTest([] {
    const nythera::test::ScopedTestEnv env({
        .prefix = "file-manager-bus",
        .isolateDbusSession = false,
        .requirePrivateDbusSession = true,
        .setXdgDirs = true,
    });
    setApplicationRuntimeIdentity(filesApplicationIdentity());
    const auto firstDir = env.work() / "first";
    const auto secondDir = env.work() / "second";
    const auto first = firstDir / ".screen #1.mp4";
    const auto second = firstDir / ".other.mp4";
    const auto third = secondDir / "folder";
    TEST_CHECK(fs::create_directory(firstDir));
    TEST_CHECK(fs::create_directory(secondDir));
    TEST_CHECK(fs::create_directory(third));
    TEST_CHECK(std::ofstream(first).put('1'));
    TEST_CHECK(std::ofstream(second).put('2'));
    TEST_CHECK(std::ofstream(firstDir / ".unrelated").put('3'));

    FileManager manager(
        FileManager::StartupOptions{.explicitPath = env.work(), .fileManagerActivation = true}
    );
    auto& tabs = FileManagerTestAccess::tabs(manager);
    const auto initial = tabs.activeTabId();
    tabs.activeTab().session.setShowHidden(true);
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    TEST_CHECK(bus);
    filemanager::FileManagerBus service;
    std::string receivedToken;
    TEST_CHECK(service.start(bus, [&](bool reveal, const auto& paths, std::string_view token) {
      receivedToken = token;
      return FileManagerTestAccess::open(manager, reveal, paths);
    }));
    waitFor([&] {
      g_autoptr(GVariant) result = g_dbus_connection_call_sync(
          bus,
          "org.freedesktop.DBus",
          "/org/freedesktop/DBus",
          "org.freedesktop.DBus",
          "NameHasOwner",
          g_variant_new("(s)", kName),
          G_VARIANT_TYPE("(b)"),
          G_DBUS_CALL_FLAGS_NONE,
          1000,
          nullptr,
          nullptr
      );
      gboolean owned = FALSE;
      if (result)
        g_variant_get(result, "(b)", &owned);
      return owned;
    });

    g_autofree char* firstUri = g_filename_to_uri(first.c_str(), nullptr, nullptr);
    g_autofree char* secondUri = g_filename_to_uri(second.c_str(), nullptr, nullptr);
    g_autofree char* thirdUri = g_filename_to_uri(third.c_str(), nullptr, nullptr);
    const char* revealUris[]{firstUri, secondUri, thirdUri, nullptr};
    TEST_CHECK(request(bus, "ShowItems", revealUris));
    TEST_CHECK(receivedToken == "fixture-token");
    TEST_CHECK(tabs.activeTabId() == initial && tabs.tabs().size() == 2);
    TEST_CHECK(tabs.activeTab().session.path() == firstDir);
    waitFor([&] {
      return !tabs.tabs()[0]->session.loading() && !tabs.tabs()[1]->session.loading();
    });
    TEST_CHECK(
        tabs.activeTab().selectedPaths().size() == 2 && tabs.activeTab().selectedPath() == first
    );
    TEST_CHECK(
        tabs.activeTab().isPathSelected(second.native()) && !tabs.activeTab().session.showHidden()
    );
    TEST_CHECK(tabs.activeTab().session.entries().size() == 2);
    TEST_CHECK(
        tabs.tabs()[1]->session.path() == secondDir && tabs.tabs()[1]->selectedPath() == third
    );

    const char* folderUris[]{thirdUri, nullptr};
    TEST_CHECK(request(bus, "ShowFolders", folderUris));
    TEST_CHECK(tabs.tabs().size() == 3 && tabs.activeTab().session.path() == third);
    waitFor([&] { return !tabs.activeTab().session.loading(); });
    const char* remoteUris[]{"file://example.invalid/non-local.mp4", nullptr};
    TEST_CHECK(!request(bus, "ShowItems", remoteUris) && tabs.tabs().size() == 3);
  });
}

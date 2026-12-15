#include "filemanager/app/file_manager.h"
#include "filemanager/properties/properties_window.h"
#include "render/core/image_encoder.h"
#include "test_isolation.h"
#include "ui/controls/button.h"

#include <chrono>
#include <fstream>
#include <thread>

class FileManagerTestAccess {
public:
  static void checkMetadata(FileManager& manager, const std::filesystem::path& path) {
    using namespace std::chrono_literals;
    using namespace nythera::metadata;
    Button metadataTab;
    PropertiesWindow properties(
        manager.m_wayland,
        manager.m_renderContext,
        manager.m_settings,
        manager.m_runtimeState,
        manager.m_operations,
        manager.m_pickerThumbnails,
        [](const std::string&) {}
    );
    properties.m_tabButtons[PropertiesWindow::kMetadataTab] = &metadataTab;
    for (const auto& [mime, directory] :
         {std::pair{std::string("inode/directory"), true},
          std::pair{std::string("application/zip"), false},
          std::pair{std::string("application/octet-stream"), false}}) {
      properties.m_model.m_metadataEntry =
          FileEntry{.absPath = path, .isDir = directory, .type = mime};
      TEST_CHECK(!properties.m_session.metadataTabAvailable());
      properties.m_tab = 2;
      TEST_CHECK(properties.m_session.adjacentTab(properties.m_tab, 4, 1) == 0);
      properties.m_tab = 0;
      TEST_CHECK(properties.m_session.adjacentTab(properties.m_tab, 4, -1) == 2);
      properties.m_tab = PropertiesWindow::kMetadataTab;
      properties.m_session.requestExtendedMetadata(properties.m_tab);
      TEST_CHECK(properties.m_session.m_extendedMetadataClient == 0);
      properties.refreshExtendedMetadata();
      TEST_CHECK(properties.m_tab == 2);
      TEST_CHECK(metadataTab.visible() && !metadataTab.enabled() && metadataTab.opacity() < 1.0F);
    }
    properties.m_tab = 0;
    // Simulate a tab strip constructed before asynchronous file information arrives.
    const auto image = path.parent_path() / "sample.png";
    const std::vector<std::uint8_t> rgba(7 * 3 * 4, 255);
    const auto png = encodePng(rgba.data(), 7, 3);
    std::ofstream(image, std::ios::binary)
        .write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    const auto query = [&](const std::filesystem::path& target) {
      properties.m_session.beginTarget({});
      properties.m_model.resetForTarget(target, nullptr, nullptr, std::nullopt);
      properties.m_session.refreshMetadata();
      const auto until = std::chrono::steady_clock::now() + 3s;
      while (properties.m_model.m_loading && std::chrono::steady_clock::now() < until) {
        g_main_context_iteration(nullptr, false);
        std::this_thread::sleep_for(2ms);
      }
      TEST_CHECK(!properties.m_model.m_loading);
    };
    query(image);
    TEST_CHECK(metadataTab.enabled() && properties.m_session.metadataTabAvailable());
    properties.m_tab = PropertiesWindow::kMetadataTab;
    properties.m_session.requestExtendedMetadata(properties.m_tab);
    const auto until = std::chrono::steady_clock::now() + 3s;
    while (!properties.m_session.m_extendedMetadata && std::chrono::steady_clock::now() < until) {
      properties.m_session.m_extendedMetadataService->dispatch();
      std::this_thread::sleep_for(2ms);
    }
    TEST_CHECK(properties.m_session.m_extendedMetadata);
    const Dimensions expected{7, 3};
    TEST_CHECK(
        std::get<Dimensions>(properties.m_session.m_extendedMetadata->at(Role::ImageDimensions))
        == expected
    );
    query(image.parent_path() / "missing.png");
    TEST_CHECK(!metadataTab.enabled() && !properties.m_session.m_extendedMetadata);
    TEST_CHECK(properties.m_tab == 2);
    properties.m_tab = 0;
    query(path);
    TEST_CHECK(metadataTab.visible() && metadataTab.enabled() && metadataTab.opacity() == 1.0F);
    TEST_CHECK(
        properties.m_session.metadataTabAvailable()
        && properties.m_session.adjacentTab(properties.m_tab, 4, -1)
            == PropertiesWindow::kMetadataTab
    );
    properties.m_session.requestExtendedMetadata(properties.m_tab);
    TEST_CHECK(
        !properties.m_session.m_extendedMetadata
        && properties.m_session.m_extendedMetadataClient == 0
    );
    TEST_CHECK(manager.m_settings.setMetadataCache(false));
    TEST_CHECK(manager.m_settings.setMetadataScope(Scope::Never));
    properties.m_tab = 3;
    properties.m_session.requestExtendedMetadata(properties.m_tab);
    TEST_CHECK(
        properties.m_session.m_extendedMetadata && properties.m_session.m_extendedMetadata->empty()
    );
    TEST_CHECK(properties.m_session.m_extendedMetadataClient == 0);

    TEST_CHECK(manager.m_settings.setMetadataScope(Scope::Local));
    properties.refreshExtendedMetadata();
    properties.m_session.requestExtendedMetadata(properties.m_tab);
    TEST_CHECK(properties.m_session.m_extendedMetadataClient != 0);
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (!properties.m_session.m_extendedMetadata
           && std::chrono::steady_clock::now() < deadline) {
      properties.m_session.m_extendedMetadataService->dispatch();
      std::this_thread::sleep_for(2ms);
    }
    TEST_CHECK(properties.m_session.m_extendedMetadata);
    const auto& values = *properties.m_session.m_extendedMetadata;
    TEST_CHECK(std::get<std::int64_t>(values.at(Role::Words)) == 3);
    TEST_CHECK(std::get<std::int64_t>(values.at(Role::Lines)) == 2);
    TEST_CHECK(!values.contains(Role::VideoDuration));
    properties.close();
    TEST_CHECK(
        !properties.m_session.m_extendedMetadata
        && properties.m_session.m_extendedMetadataClient == 0
    );
  }
};

int main() {
  return nythera::test::runTest([] {
    const nythera::test::ScopedTestEnv env({.prefix = "nythera-properties-extended"});
    const auto path = env.work() / "text.txt";
    std::ofstream(path) << "one two\nthree\n";
    FileManager manager(env.work().string());
    FileManagerTestAccess::checkMetadata(manager, path);
  });
}

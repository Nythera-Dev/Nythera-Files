#include "filemanager/app/file_manager.h"
#include "filemanager/properties/properties_window.h"
#include "render/core/image_encoder.h"
#include "render/scene/input_dispatcher.h"
#include "test_isolation.h"
#include "test_renderer_stub.h"
#include "ui/controls/button.h"
#include "ui/dialogs/file_icon.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <linux/input-event-codes.h>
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

    const auto link = path.parent_path() / "folder-link";
    std::filesystem::create_directory(path.parent_path() / "target");
    std::filesystem::create_directory_symlink("target", link);
    query(link);
    const auto linkDeadline = std::chrono::steady_clock::now() + 3s;
    while (!properties.m_model.m_symlinkToDirectory
           && std::chrono::steady_clock::now() < linkDeadline) {
      g_main_context_iteration(nullptr, false);
      std::this_thread::sleep_for(2ms);
    }
    TEST_CHECK(properties.m_model.m_symlinkToDirectory);
    TEST_CHECK(properties.m_model.m_symlink && !properties.m_model.m_directory);
    TEST_CHECK(properties.m_model.m_path == link);
    TEST_CHECK(std::ranges::contains(properties.m_model.m_iconNames, "folder"));
    TEST_CHECK(!std::ranges::contains(properties.m_model.m_iconNames, "inode-symlink"));

    query(path.parent_path());
    filemanager::test::StubRenderer renderer;
    Flex general;
    general.setDirection(FlexDirection::Vertical);
    general.setAlign(FlexAlign::Stretch);
    filemanager::PropertiesTabWidgets widgets;
    const filemanager::FolderSizeResult folderSize;
    const std::optional<filemanager::MetadataValues> metadata;
    unsigned iconClicks = 0;
    filemanager::PropertiesTabBuilder::buildGeneralTab(
        general,
        properties.m_model,
        {.folderResult = folderSize,
         .extendedMetadata = metadata,
         .settings = manager.m_settings,
         .folderIconEditable = true},
        widgets,
        {.onChooseFolderIcon = [&] { ++iconClicks; }}
    );
    general.arrange(renderer, {0, 0, 520, 700});
    TEST_CHECK(widgets.icon);
    const auto* artwork = widgets.icon->parent();
    const auto* pencil = dynamic_cast<const Button*>(artwork->children().back().get());
    TEST_CHECK(pencil);
    const float pencilX = pencil->x() + pencil->width() / 2.0F;
    const float pencilY = pencil->y() + pencil->height() / 2.0F;
    TEST_CHECK(pencilX >= widgets.icon->width() * 0.85F);
    TEST_CHECK(pencilY >= widgets.icon->height() * 0.85F);
    float x = pencilX, y = pencilY;
    for (const auto* node = artwork; node != nullptr; node = node->parent()) {
      x += node->x();
      y += node->y();
    }
    InputDispatcher dispatcher;
    dispatcher.setSceneRoot(&general);
    TEST_CHECK(dispatcher.inputAreaAt(x, y) == pencil->inputArea());
    dispatcher.pointerEnter(x, y, 1);
    TEST_CHECK(dispatcher.pointerButton(x, y, BTN_LEFT, true, 2, 10, false));
    TEST_CHECK(dispatcher.pointerButton(x, y, BTN_LEFT, false, 3, 20, false));
    TEST_CHECK(iconClicks == 1);
    dispatcher.setSceneRoot(nullptr);

    properties.m_root = std::make_unique<Flex>();
    properties.m_cornerArtwork.attach(*properties.m_root);
    TEST_CHECK(properties.m_cornerArtwork.topArtwork() != nullptr);
    TEST_CHECK(properties.m_cornerArtwork.bottomArtwork() != nullptr);
    properties.close();
    TEST_CHECK(properties.m_cornerArtwork.topArtwork() == nullptr);
    TEST_CHECK(properties.m_cornerArtwork.bottomArtwork() == nullptr);
    properties.m_root = std::make_unique<Flex>();
    properties.m_cornerArtwork.attach(*properties.m_root);
    TEST_CHECK(
        std::ranges::count_if(
            properties.m_root->children(),
            [](const auto& child) {
              return dynamic_cast<const DialogBackgroundArtwork*>(child.get()) != nullptr;
            }
        )
        == 2
    );
    properties.close();
    TEST_CHECK(properties.m_cornerArtwork.topArtwork() == nullptr);
    TEST_CHECK(properties.m_cornerArtwork.bottomArtwork() == nullptr);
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

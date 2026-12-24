#include "filemanager/app/file_manager.h"
#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/directory/folder_icon_service.h"
#include "filemanager/properties/properties_window.h"
#include "system/icon_resolver.h"
#include "test_isolation.h"
#include "test_renderer_stub.h"
#include "ui/controls/icon_picker.h"
#include "ui/controls/select.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/dialogs/file_icon.h"

#include <chrono>
#include <thread>

class FileIconTestAccess {
public:
  static bool shows(const FileIcon& icon, const std::string& name) {
    return !icon.m_iconNames.empty() && icon.m_iconNames.front() == name;
  }
};

namespace {
  VirtualGridView* findGrid(Node& node) {
    if (auto* grid = dynamic_cast<VirtualGridView*>(&node))
      return grid;
    for (const auto& child : node.children())
      if (auto* grid = findGrid(*child))
        return grid;
    return nullptr;
  }

  void collectSelects(Node& node, std::vector<Select*>& out) {
    if (auto* select = dynamic_cast<Select*>(&node))
      out.push_back(select);
    for (const auto& child : node.children())
      collectSelects(*child, out);
  }

  bool hasTooltip(Node& node, std::string_view name) {
    if (auto* area = dynamic_cast<InputArea*>(&node)) {
      const auto content = area->tooltipContent();
      if (const auto* text = std::get_if<std::string>(&content); text && *text == name)
        return true;
    }
    for (const auto& child : node.children())
      if (hasTooltip(*child, name))
        return true;
    return false;
  }

  void waitUntil(auto ready) {
    using namespace std::chrono_literals;
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (!ready() && std::chrono::steady_clock::now() < deadline) {
      g_main_context_iteration(nullptr, false);
      std::this_thread::sleep_for(2ms);
    }
    TEST_CHECK(ready());
  }
} // namespace

class FileManagerTestAccess {
public:
  static void checkApply(FileManager& manager, const std::filesystem::path& root) {
    using namespace filemanager::folder_icons;
    const auto target = root / "target";
    const auto link = root / "link";
    std::filesystem::create_directory(target);
    std::filesystem::create_directory_symlink(target, link);
    auto& window = manager.propertiesWindow();
    filemanager::test::StubRenderer renderer;
    auto& modal = manager.m_modalDialog;
    modal.m_initialLayoutRendererForTest = &renderer;
    modal.m_presentToplevelForTest = [](auto&, auto*, auto) {};
    window.m_window.setSurfaceForTesting(
        std::make_unique<ui::DetachedWindowHost>(
            manager.m_wayland,
            window.m_renderer,
            window.m_animations
        )
    );
    auto& session = window.m_session;
    auto& model = window.m_model;
    const auto open = [&](const auto& path) {
      window.clearFolderIconStage();
      session.beginTarget({});
      model.resetForTarget(path, nullptr, nullptr, std::nullopt);
      session.refreshMetadata();
      waitUntil([&] { return !model.m_loading && (path != link || model.m_symlinkToDirectory); });
      TEST_CHECK(model.m_itemAvailable && !model.permissionsPending());
    };
    const auto apply = [&](std::optional<IconAssociation> choice) {
      const auto before = FolderIconStore(root / "icons.sqlite3").resolve(model.m_path);
      if (choice) {
        if (!before.empty())
          window.m_originalFolderIcon = before.front();
        window.showFolderIconPicker(
            model.m_path,
            session.generation(),
            window.m_originalFolderIcon,
            {},
            {{.name = "folder", .theme = "hicolor", .placesContext = true},
             {.name = choice->icon, .theme = "Papirus-Dark", .placesContext = true}}
        );
        TEST_CHECK(window.m_activeIconPicker);
        auto* grid = findGrid(*window.m_activeIconPicker);
        TEST_CHECK(grid);
        std::vector<Select*> selects;
        collectSelects(*window.m_activeIconPicker, selects);
        TEST_CHECK(selects.size() == 2 && selects[1]->selectedIndex() == 0);
        window.m_activeIconPicker->arrange(renderer, {0, 0, 620, 620});
        TEST_CHECK(hasTooltip(*grid, "folder") && hasTooltip(*grid, choice->icon));
        selects[1]->setSelectedIndex(1);
        window.m_activeIconPicker->arrange(renderer, {0, 0, 620, 620});
        TEST_CHECK(!hasTooltip(*grid, "folder") || !hasTooltip(*grid, choice->icon));
        selects[1]->setSelectedIndex(0);
        window.m_activeIconPicker->arrange(renderer, {0, 0, 620, 620});
        TEST_CHECK(hasTooltip(*grid, "folder") && hasTooltip(*grid, choice->icon));
        grid->setSelectedIndex(1);
        modal.closeDialog(1);
        waitUntil([&] { return !window.m_folderIconPickerOpen; });
        TEST_CHECK(window.m_pendingFolderIcon == choice);
        TEST_CHECK(FolderIconStore(root / "icons.sqlite3").resolve(model.m_path) == before);
      } else {
        window.m_pendingFolderIcon.reset();
        window.m_folderIconStaged = true;
      }
      TEST_CHECK(window.folderIconPending() && !model.permissionsPending());
      session.applyPendingChanges();
      waitUntil([&] { return !session.applying() && !session.refreshing(); });
      TEST_CHECK(window.m_folderIconError.empty());
    };
    const auto saved = [&](const auto& path) {
      return FolderIconStore(root / "icons.sqlite3").resolve(path);
    };

    open(target);
    FileIcon folder;
    folder.setFile(target, true);
    folder.setThemedIconNames({"folder"});
    const IconAssociation music{"folder-music"};
    apply(music);
    TEST_CHECK(saved(target) == std::vector<IconAssociation>{music});
    TEST_CHECK(!window.folderIconPending());
    waitUntil([&] { return FileIconTestAccess::shows(folder, music.icon); });

    open(link);
    FileIcon shortcut;
    shortcut.setFile(link, true);
    shortcut.setSymlinkState(true);
    waitUntil([&] { return FileIconTestAccess::shows(shortcut, music.icon); });
    const IconAssociation pictures{"folder-pictures"};
    apply(pictures);
    TEST_CHECK(saved(link).at(0) == pictures);
    TEST_CHECK(saved(target).at(0) == music);
    waitUntil([&] { return FileIconTestAccess::shows(shortcut, pictures.icon); });
    apply(std::nullopt);
    TEST_CHECK(saved(link).at(0) == music);
    TEST_CHECK(saved(target).at(0) == music);
    waitUntil([&] { return FileIconTestAccess::shows(shortcut, music.icon); });
    modal.m_initialLayoutRendererForTest = nullptr;
    window.close();

    // The same Apply step runs again once a pending rename has been confirmed.
    const auto original = root / "original";
    std::filesystem::create_directory(original);
    open(original);
    model.m_nameDraft = "renamed";
    window.m_pendingFolderIcon = music;
    window.m_folderIconStaged = true;
    session.applyPendingChanges();
    waitUntil([&] { return !session.applying() && !session.refreshing(); });
    TEST_CHECK(model.m_renameError.empty() && !window.folderIconPending());
    TEST_CHECK(std::filesystem::is_directory(root / "renamed"));
    TEST_CHECK(saved(root / "renamed") == std::vector<IconAssociation>{music});
    TEST_CHECK(saved(original).empty());
  }
};

int main() {
  return nythera::test::runTest([] {
    const nythera::test::ScopedTestEnv env({.prefix = "nythera-properties-icon"});
    auto service = std::make_shared<filemanager::folder_icons::FolderIconService>(
        env.work() / "icons.sqlite3",
        [] { FileIcon::invalidateDirectoryMetadata(); }
    );
    const auto cleanup =
        nythera::test::makeScopeExit([] { FileIcon::setDirectoryIconProvider({}); });
    FileIcon::setDirectoryIconProvider([service](const auto& path, std::uint64_t, auto done) {
      service->resolve(path, [done = std::move(done)](const auto& associations) {
        std::vector<std::string> names;
        names.reserve(associations.size());
        for (const auto& association : associations)
          names.push_back(association.icon);
        done(std::move(names));
      });
    });
    FileManager manager(FileManager::StartupOptions{.explicitPath = env.work()}, service);
    FileManagerTestAccess::checkApply(manager, env.work());
  });
}

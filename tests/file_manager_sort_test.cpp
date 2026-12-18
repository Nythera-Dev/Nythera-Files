#include "core/deferred_call.h"
#include "filemanager/app/file_manager.h"
#include "render/scene/input_area.h"
#include "test_isolation.h"
#include "ui/controls/virtual_grid_view.h"
#include "wayland/popup_surface.h"

#include <fstream>
#include <linux/input-event-codes.h>
#include <thread>

class ContextMenuPopupTestAccess {
public:
  static wl_surface* childSurface(ContextMenuPopup& root) {
    root.m_surface = std::make_unique<PopupSurface>(root.m_wayland);
    root.m_wlSurface = reinterpret_cast<wl_surface*>(1);
    root.m_child = std::make_unique<ContextMenuPopup>(root.m_wayland, root.m_renderContext);
    auto& child = *root.m_child;
    child.m_surface = std::make_unique<PopupSurface>(root.m_wayland);
    child.m_wlSurface = reinterpret_cast<wl_surface*>(2);
    child.m_parentPopup = &root;
    return child.m_wlSurface;
  }
  static void
  verifyPersistentColumnToggle(ContextMenuPopup& popup, const ContextMenuControlEntry& entry) {
    popup.m_surface = std::make_unique<PopupSurface>(popup.m_wayland);
    ContextMenuControl control;
    control.setEntries({entry});
    popup.m_menu = &control;
    int activations = 0;
    popup.setOnActivate([&](const auto&) { ++activations; });
    const bool initiallyChecked = entry.checked();
    for (bool checked : {!initiallyChecked, initiallyChecked}) {
      popup.deferActivation(control.entries().front());
      for (auto& callback : DeferredCall::takePending())
        callback();
      TEST_CHECK(popup.isOpen());
      TEST_CHECK(control.entries().front().checked() == checked);
    }
    TEST_CHECK(activations == 2);
    popup.close();
  }
  static void bindLeaf(ContextMenuPopup& root, int id) {
    auto& child = *root.m_child;
    child.m_sceneRoot = std::make_unique<InputArea>();
    auto* area = static_cast<InputArea*>(child.m_sceneRoot.get());
    area->setFrameSize(100, 32);
    area->setOnClick([&child, id](const InputArea::PointerData&) {
      child.deferActivation({.id = id});
    });
    child.m_inputDispatcher.setSceneRoot(area);
    child.setOnActivate([&root](const ContextMenuControlEntry& entry) {
      auto action = root.m_onActivate;
      root.close();
      action(entry);
    });
  }
};

class FileManagerTestAccess {
public:
  static void clickSort(FileManager& manager, int id) {
    manager.m_menus.m_contextMenuPopup =
        std::make_unique<ContextMenuPopup>(manager.m_wayland, manager.m_renderContext);
    auto& menu = *manager.m_menus.m_contextMenuPopup;
    menu.setOnActivate([&manager](const ContextMenuControlEntry& entry) {
      manager.activateContextMenuEntry(entry);
    });
    auto* surface = ContextMenuPopupTestAccess::childSurface(menu);
    ContextMenuPopupTestAccess::bindLeaf(menu, id);
    PointerEvent event{};
    event.surface = surface;
    event.type = PointerEvent::Type::Button;
    event.sx = event.sy = 10;
    event.button = BTN_LEFT;
    event.pressed = true;
    manager.m_input.dispatchPointer(event); // Formerly dismissed the entire menu on child press.
    event.pressed = false;
    manager.m_input.dispatchPointer(event);
    for (auto& callback : DeferredCall::takePending())
      callback();
  }
  static void verifyColumnHeaderMenu(FileManager& manager) {
    const auto entries = manager.m_menus.columnVisibilityEntries(true);
    const auto entry =
        std::ranges::find_if(entries, [](const auto& column) { return column.enabled; });
    TEST_CHECK(entry != entries.end() && entry->keepsMenuOpen());
    ContextMenuPopup popup(manager.m_wayland, manager.m_renderContext);
    ContextMenuPopupTestAccess::verifyPersistentColumnToggle(popup, *entry);
  }
  static void run(FileManager& m, const std::filesystem::path& root) {
    TEST_CHECK(m.m_settings.setAutoSaveFolderView(false));
    FileEntry a{.name = "a", .absPath = root / "a", .size = 4};
    a.mtime = std::filesystem::file_time_type{} + std::chrono::seconds(5);
    a.created = 100;
    a.hasCreated = true;
    a.accessed = 200;
    a.hasAccessed = true;
    a.type = "text/plain";
    FileEntry b{.name = "b", .absPath = root / "b", .size = 1};
    b.mtime = std::filesystem::file_time_type{} + std::chrono::seconds(10);
    b.created = 200;
    b.hasCreated = true;
    b.accessed = 100;
    b.hasAccessed = true;
    b.type = "image/png";
    auto grid = std::make_unique<VirtualGridView>();
    m.m_workspace.m_paneSlots[0].grid = grid.get();
    const auto detachGrid =
        nythera::test::makeScopeExit([&] { m.m_workspace.m_paneSlots[0].grid = nullptr; });
    auto& tab = m.activeTab();
    auto& session = tab.session;
    session.m_foldersFirst = session.m_hiddenLast = false;
    tab.selectSingle(a.absPath, false);
    for (const auto& [id, first] :
         {std::pair{53, "a"}, {54, "b"}, {55, "a"}, {56, "a"}, {57, "b"}, {61, "b"}}) {
      session.entries() = {a, b};
      m.restoreSelection();
      clickSort(m, 58);
      clickSort(m, id);
      TEST_CHECK(session.entries().front().name == first);
      TEST_CHECK(
          m.m_workspace.activeGrid()->selectedIndex()
          && session.entries()[*m.m_workspace.activeGrid()->selectedIndex()].absPath == a.absPath
      );
      TEST_CHECK(tab.isPathSelected(a.absPath.string()));
      clickSort(m, 62);
      TEST_CHECK(session.entries().back().name == first);
      TEST_CHECK(m.m_workspace.activeListHeader().m_sortOrder == FileDialogSortOrder::Descending);
    }
    FileEntry folder{.name = "folder", .absPath = root / "folder", .isDir = true};
    FileEntry hidden{.name = ".hidden", .absPath = root / ".hidden", .size = 2};
    session.entries() = {hidden, b, folder, a};
    clickSort(m, 51); // Folders First, independent of descending.
    TEST_CHECK(session.entries().front().isDir);
    clickSort(m, 52);
    TEST_CHECK(session.entries().back().name == ".hidden");
    clickSort(m, 51);
    clickSort(m, 52);
    session.entries() = {a, b};
    clickSort(m, 54);
    clickSort(m, 58);
    TEST_CHECK(
        m.m_workspace.activeListHeader().m_sortField == FileDialogSortField::Size
        && session.entries().front().name == "b"
    );
    std::ofstream(root / "a", std::ios::trunc); // A real isolated metadata change.
    session.queryMonitoredFile(root / "a");
    waitFor([&] {
      return session.entries().front().name == "a" && session.entries().front().size == 0;
    });
    m.enumerate(root);
    waitFor([&] { return !session.loading(); });
    TEST_CHECK(session.entries().size() == 2 && session.entries().front().name == "a");
    TEST_CHECK(
        m.m_workspace.activeListHeader().m_sortField == FileDialogSortField::Size
        && m.m_workspace.activeListHeader().m_sortOrder == FileDialogSortOrder::Ascending
    );
    TEST_CHECK(
        m.m_workspace.activeGrid()->selectedIndex()
        && session.entries()[*m.m_workspace.activeGrid()->selectedIndex()].absPath == a.absPath
    );
    TEST_CHECK(m.m_settings.loadDirectoryView().sortField == FileDialogSortField::Name);
    TEST_CHECK(m.m_settings.folderViewOverrides().empty());
    clickSort(m, filemanager::menu_id::kSaveFolderView);
    TEST_CHECK(m.m_settings.folderViewOverrides() == std::vector{root.string()});
  }
  template <class Predicate> static void waitFor(Predicate predicate) {
    bool timeout = false;
    const auto timer = g_timeout_add(
        3000,
        [](gpointer data) -> gboolean {
          *static_cast<bool*>(data) = true;
          return G_SOURCE_REMOVE;
        },
        &timeout
    );
    while (!predicate() && !timeout)
      g_main_context_iteration(nullptr, TRUE);
    if (!timeout)
      g_source_remove(timer);
    TEST_CHECK(!timeout && predicate());
  }
  static void
  verifyManualPreferences(FileManager& manager, const std::filesystem::path& configFile) {
    manager.m_settings.setReloadCallback([&](const toml::table& previous) {
      manager.applyFilesPreferences(previous);
    });
    std::ofstream(configFile) << "[files]\nsort_field = 2\nsort_descending = true\n"
                                 "always_show_tab_bar = true\nopen_tabs_in_background = true\n";
    TEST_CHECK(manager.m_settings.reload());
    TEST_CHECK(
        manager.m_workspace.activeListHeader().sortField() == static_cast<FileDialogSortField>(2)
    );
    TEST_CHECK(
        manager.m_workspace.activeListHeader().sortOrder() == FileDialogSortOrder::Descending
    );
    TEST_CHECK(manager.activeTab().viewState.sortField == static_cast<FileDialogSortField>(2));
    TEST_CHECK(manager.m_alwaysShowTabBar && manager.m_openTabsInBackground);
  }
  static void verifyAutoSaveAndReset(FileManager& manager, const std::filesystem::path& root) {
    const auto folder = root / "child";
    std::filesystem::create_directory(folder);
    const auto originalTab = manager.activeTab().id;
    const auto sibling = manager.openFolderInNewTab(root, false);
    TEST_CHECK(manager.m_settings.reset({"files", "auto_save_folder_view"}));
    TEST_CHECK(manager.m_settings.autoSaveFolderView());
    const auto configuredFolders = manager.m_settings.folderViewOverrides();
    const auto savedGlobalWidths = manager.m_settings.loadDirectoryView().widths.widths;
    manager.m_workspace.activeListHeader().m_preferredColumns[filemanager::ViewColumn::Size] =
        217.0F;
    manager.m_workspace.activeListHeader().saveWidths();
    TEST_CHECK(
        manager.m_viewPreferences.directoryViewForPath(root).widths[filemanager::ViewColumn::Size]
        == 217.0F
    );
    TEST_CHECK(manager.m_settings.folderViewOverrides() == configuredFolders);
    TEST_CHECK(
        manager.m_tabs.findTab(sibling)->viewState.widths[filemanager::ViewColumn::Size] == 217.0F
    );
    TEST_CHECK(manager.m_settings.loadDirectoryView().widths.widths == savedGlobalWidths);
    VirtualGridView scaleGrid;
    manager.m_workspace.activeListHeader().attachGrid(&scaleGrid);
    manager.m_viewPreferences.setGridMode(false);
    manager.m_viewPreferences.adjustViewScale(1.2F);
    manager.m_viewPreferences.setGridMode(true);
    TEST_CHECK(manager.m_workspace.activeListHeader().viewScale() == 1.0F);
    manager.m_viewPreferences.adjustViewScale(1.4F);
    manager.m_viewPreferences.setGridMode(false);
    TEST_CHECK(manager.m_workspace.activeListHeader().viewScale() == 1.2F);
    TEST_CHECK(manager.m_tabs.findTab(sibling)->viewState.viewScale == 1.2F);
    TEST_CHECK(manager.m_tabs.findTab(sibling)->viewState.gridScale == 1.4F);
    manager.m_navigation.navigate(folder);
    waitFor([&] { return !manager.activeSession().loading(); });
    TEST_CHECK(manager.m_workspace.activeListHeader().viewScale() == 1.0F);
    TEST_CHECK(!manager.m_workspace.activeListHeader().gridMode());
    manager.m_navigation.navigateBack();
    waitFor([&] { return !manager.activeSession().loading(); });
    TEST_CHECK(
        manager.activeTab().id == originalTab
        && manager.m_workspace.activeListHeader().viewScale() == 1.2F
    );
    manager.m_viewPreferences.setGridMode(true);
    TEST_CHECK(manager.m_workspace.activeListHeader().viewScale() == 1.4F);
    clickSort(manager, filemanager::menu_id::kResetFolderView);
    TEST_CHECK(!manager.m_workspace.activeListHeader().gridMode());
    TEST_CHECK(manager.m_workspace.activeListHeader().viewScale() == 1.0F);
    TEST_CHECK(manager.m_settings.folderViewOverrides().empty());
    TEST_CHECK(manager.m_tabs.findTab(sibling)->viewState == filemanager::TabViewState{});
    manager.m_workspace.activeListHeader().attachGrid(nullptr);
  }
  static void verifyMetadataSort(FileManager& manager, const std::filesystem::path& root) {
    using namespace std::chrono_literals;
    using namespace nythera::metadata;
    const auto first = root / "a-many.txt";
    const auto second = root / "b-few.txt";

    auto& session = manager.activeSession();
    session.entries() = {
        FileEntry{.name = first.filename(), .absPath = first, .type = "text/plain"},
        FileEntry{.name = second.filename(), .absPath = second, .type = "text/plain"},
    };
    const auto field = filemanager::viewSortField(filemanager::ViewColumn::Words);
    manager.m_viewPreferences.setSortField(field);
    if (manager.m_workspace.activeListHeader().sortOrder() == FileDialogSortOrder::Descending)
      manager.m_workspace.activeListHeader().toggleSortOrder();
    TEST_CHECK(session.entries().front().absPath == first);
    manager.m_columnMetadata.m_plan = filemanager::ColumnMetadataController::Plan{
        .tab = manager.m_tabs.activeTabId(),
        .revision = session.metadataRevision(),
        .scope = Scope::Local,
        .persistent = false,
        .prefetch = false,
        .count = session.entries().size(),
        .visible = {{0, first}},
        .sort = Role::Words,
    };
    manager.m_columnMetadata.request();
    const auto until = std::chrono::steady_clock::now() + 4s;
    while (session.entries().front().absPath != second
           && std::chrono::steady_clock::now() < until) {
      manager.m_columnMetadata.dispatch();
      while (g_main_context_iteration(nullptr, false)) {
      }
      std::this_thread::sleep_for(2ms);
    }
    TEST_CHECK(session.entries().front().absPath == second);
    const auto* metadata = session.columnMetadata(second);
    TEST_CHECK(metadata && std::get<std::int64_t>(metadata->at(Role::Words)) == 2);
    manager.m_columnMetadata.reset();
  }

  static void verifyRestored(const FileManager& m) {
    TEST_CHECK(
        m.m_workspace.activeListHeader().m_sortField == FileDialogSortField::Size
        && m.m_workspace.activeListHeader().m_sortOrder == FileDialogSortOrder::Ascending
    );
    TEST_CHECK(!m.activeSession().m_foldersFirst && !m.activeSession().m_hiddenLast);
  }

  static void verifyHeaderDragAndAlignment(FileManager& manager) {
    ScaledRenderer renderer(manager.m_renderContext, 1.0F);
    auto& header = manager.m_workspace.activeListHeader();
    header.detachUi();

    Flex host;
    host.setDirection(FlexDirection::Vertical);
    host.setAlign(FlexAlign::Stretch);
    auto headerNode = header.buildHeader();
    auto* headerPtr = static_cast<Flex*>(host.addChild(std::move(headerNode)));
    auto grid = std::make_unique<VirtualGridView>();
    grid->setFlexGrow(1.0F);
    grid->setColumns(1);
    grid->setCellHeight(28.0F);
    auto* gridPtr = static_cast<VirtualGridView*>(host.addChild(std::move(grid)));
    auto scrollbar = header.buildHorizontalScrollbar();
    auto* scrollbarPtr = static_cast<Flex*>(host.addChild(std::move(scrollbar)));
    header.attachGrid(gridPtr);

    const auto layoutHost = [&] {
      host.setFrameSize(480.0F, 240.0F);
      host.layout(renderer);
      header.applyColumnWidths();
      host.layout(renderer);
      header.arrangeAfterWidthChange(renderer);
      header.positionColumnMarkers();
      header.layoutVisibleMarkers(renderer);
    };
    layoutHost();

    const auto initialSort = header.sortField();
    const auto initialOrder = header.sortOrder();
    const auto sizeBounds = header.m_tableHeader.columnBounds(
        static_cast<ui::TableColumnId>(filemanager::viewColumnIndex(filemanager::ViewColumn::Size)),
        true
    );
    const auto nameBounds = header.m_tableHeader.columnBounds(
        static_cast<ui::TableColumnId>(filemanager::viewColumnIndex(filemanager::ViewColumn::Name)),
        true
    );
    float hx = 0.0F, hy = 0.0F;
    Node::absolutePosition(headerPtr, hx, hy);
    const float startX = hx + (sizeBounds.left + sizeBounds.right) * 0.5F;
    const float startY = hy + headerPtr->height() * 0.5F;
    const float destX = hx + nameBounds.left + 4.0F;

    // Drag Size before Name: must reorder without triggering sort.
    header.handlePointer(
        {.type = PointerEvent::Type::Button, .button = BTN_LEFT, .pressed = true},
        startX,
        startY
    );
    TEST_CHECK(header.handlePointer(
        {.type = PointerEvent::Type::Motion},
        destX,
        startY
    ));
    TEST_CHECK(header.handlePointer(
        {.type = PointerEvent::Type::Button, .button = BTN_LEFT, .pressed = false},
        destX,
        startY
    ));
    TEST_CHECK(header.sortField() == initialSort && header.sortOrder() == initialOrder);
    TEST_CHECK(
        header.visibleColumns().size() >= 2
        && header.visibleColumns()[0] == filemanager::ViewColumn::Size
    );
    layoutHost();

    // Resize Size wide enough to overflow 480px and verify horizontal scrollbar + alignment.
    const auto updatedSizeBounds = header.m_tableHeader.columnBounds(
        static_cast<ui::TableColumnId>(filemanager::viewColumnIndex(filemanager::ViewColumn::Size)),
        true
    );
    const float edgeX = hx + updatedSizeBounds.right + Style::spaceSm * 0.5F;
    TEST_CHECK(header.handlePointer(
        {.type = PointerEvent::Type::Button, .button = BTN_LEFT, .pressed = true},
        edgeX,
        startY
    ));
    TEST_CHECK(header.handlePointer(
        {.type = PointerEvent::Type::Motion},
        edgeX + 360.0F,
        startY
    ));
    TEST_CHECK(header.handlePointer(
        {.type = PointerEvent::Type::Button, .button = BTN_LEFT, .pressed = false},
        edgeX + 360.0F,
        startY
    ));
    layoutHost();
    TEST_CHECK(header.contentWidth() > header.viewportWidth());
    TEST_CHECK(scrollbarPtr->visible());
    TEST_CHECK(header.scrollHorizontally(40.0F));
    layoutHost();
    TEST_CHECK(header.scrollOffset() > 0.0F);

    // Visibility toggle keeps displayed columns aligned.
    header.columnLayout().visible[filemanager::viewColumnIndex(filemanager::ViewColumn::Type)] =
        true;
    header.updateColumnHeaders();
    layoutHost();
    TEST_CHECK(std::ranges::contains(header.visibleColumns(), filemanager::ViewColumn::Type));

    header.detachUi();
  }
};

int main() {
  return nythera::test::runTest([] {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-sort-integration"});
    const auto filesDir = env.work() / "files";
    std::filesystem::create_directory(filesDir);
    std::ofstream(filesDir / "a") << "1234";
    std::ofstream(filesDir / "b") << "1";
    {
      FileManager manager(filesDir.string());
      FileManagerTestAccess::run(manager, filesDir);
      FileManagerTestAccess::verifyColumnHeaderMenu(manager);
    }
    {
      FileManager restored(filesDir.string());
      FileManagerTestAccess::verifyRestored(restored);
      FileManagerTestAccess::verifyAutoSaveAndReset(restored, filesDir);
      FileManagerTestAccess::verifyManualPreferences(
          restored,
          env.config() / "nythera/files/config.toml"
      );
    }
    const auto metadataDir = env.work() / "metadata";
    TEST_CHECK(std::filesystem::create_directory(metadataDir));
    std::ofstream(metadataDir / "a-many.txt") << "one two three four five six seven eight nine ten";
    std::ofstream(metadataDir / "b-few.txt") << "one two";
    FileManager metadataManager(metadataDir.string());
    FileManagerTestAccess::verifyMetadataSort(metadataManager, metadataDir);
    FileManagerTestAccess::verifyHeaderDragAndAlignment(metadataManager);
  });
}

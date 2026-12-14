#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/app/file_manager.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/menus/menu_ids.h"
#include "filemanager/views/file_list_columns.h"
#include "filemanager/views/view_columns.h"
#include "filemanager/workspace/split_layout.h"
#include "filemanager/workspace/tab_manager.h"
#include "render/core/renderer.h"
#include "render/core/texture_manager.h"
#include "render/scene/input_area.h"
#include "render/scene/input_dispatcher.h"
#include "test_check.h"
#include "test_isolation.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/glyph.h"
#include "ui/controls/image.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/dialogs/file_entry_row.h"
#include "ui/dialogs/file_entry_tile.h"
#include "ui/dialogs/file_icon.h"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <gio/gio.h>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <optional>
#include <print>
#include <utility>

class FileManagerTestAccess {
public:
  static void runPendingQueryPaneOwnershipTest() {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-files-pane-query"});
    const auto& path = env.root();
    std::function<void(std::optional<std::uint64_t>)> complete;
    filemanager::TabManager tabs(path, {}, {});
    const auto original = tabs.activeTabId();
    const auto moving = tabs.openTab(path, {}, false, std::nullopt, false);
    auto* pane = tabs.findTab(moving);
    TEST_CHECK(pane);
    pane->m_freeSpaceQueryHook = [&](const auto& requested, auto deliver) {
      TEST_CHECK(requested == path);
      complete = std::move(deliver);
      return true;
    };

    // Both panes show the same path. A pending result follows its owner into the split.
    pane->queryStatusFreeSpaceAsync(path);
    TEST_CHECK(complete);
    TEST_CHECK(tabs.moveTabToSplit(moving, original, filemanager::SplitDirection::Right));
    TEST_CHECK(tabs.focusPane(original));
    const auto before = tabs.activeTab().freeSpaceBytes();
    complete(1234);
    TEST_CHECK(tabs.findTab(moving)->freeSpaceBytes() == 1234);
    TEST_CHECK(tabs.activeTab().freeSpaceBytes() == before);

    // Reusing the same position and directory must not transfer an outstanding request.
    complete = {};
    tabs.findTab(moving)->queryStatusFreeSpaceAsync(path);
    TEST_CHECK(complete);
    TEST_CHECK(tabs.closePane(moving));
    const auto replacement =
        tabs.splitPane(original, filemanager::SplitOrientation::Horizontal, false);
    TEST_CHECK(replacement != filemanager::kInvalidTabId && replacement != moving);
    TEST_CHECK(tabs.activeTabId() == replacement && tabs.activeTab().session.path() == path);
    const auto replacementBefore = tabs.activeTab().freeSpaceBytes();
    complete(5678);
    TEST_CHECK(tabs.activeTab().freeSpaceBytes() == replacementBefore);
    TEST_CHECK(tabs.findTab(original)->freeSpaceBytes() == before);
  }

  static void runSplitIntegrationTests() {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-files-split-fm"});
    const auto dirA = env.root() / "dir-a";
    const auto dirB = env.root() / "dir-b";
    std::filesystem::create_directories(dirA);
    std::filesystem::create_directories(dirB);

    FileManager manager(FileManager::StartupOptions{.explicitPath = dirA});
    const auto pane1 = manager.m_tabs.activeTabId();
    manager.m_workspace.splitActivePane(filemanager::SplitDirection::Right);
    const auto pane2 = manager.m_tabs.activeTabId();
    TEST_CHECK(pane2 != pane1);
    TEST_CHECK(manager.m_tabs.count() == 1);
    TEST_CHECK(manager.m_tabs.totalPaneCount() == 2);

    // Independent navigation, selection, and view state per pane.
    manager.m_tabs.findTab(pane2)->session.navigateLocation(dirB, false);
    manager.m_tabs.findTab(pane1)->selectSingle(dirA / "file1.txt");
    manager.m_tabs.findTab(pane2)->selectSingle(dirB / "file2.txt");
    manager.m_tabs.findTab(pane1)->viewState.gridMode = true;
    manager.m_tabs.findTab(pane2)->viewState.gridMode = false;
    TEST_CHECK(manager.m_tabs.findTab(pane1)->selectedPath() == (dirA / "file1.txt"));
    TEST_CHECK(manager.m_tabs.findTab(pane2)->selectedPath() == (dirB / "file2.txt"));
    TEST_CHECK(manager.m_tabs.findTab(pane1)->viewState.gridMode);
    TEST_CHECK(!manager.m_tabs.findTab(pane2)->viewState.gridMode);

    // Focus switching updates activeTab() and preserves independent state.
    TEST_CHECK(manager.m_tabs.focusPane(pane1));
    TEST_CHECK(manager.activeTab().id == pane1);
    TEST_CHECK(manager.m_tabs.focusPane(pane2));
    TEST_CHECK(manager.activeTab().id == pane2);

    // Session persistence round-trip: save and restore split layout.
    manager.m_session.saveWindowSessionState();
    const auto saved = manager.m_runtimeState.loadLastWindowTabs();
    TEST_CHECK(saved.paths.size() == 1);
    TEST_CHECK(saved.layouts.size() == 1);
    TEST_CHECK(saved.layouts[0].nodes.size() == 3);
    TEST_CHECK(saved.layouts[0].activeLeafIndex == 1);

    // Independent Administrator Mode per pane (simulated state on pane1 only) & tab bar shield.
    auto tabBarNode = manager.m_tabBar.buildUi();
    manager.m_tabs.findTab(pane1)->administratorBrowsing = true;
    TEST_CHECK(!manager.m_tabs.findTab(pane2)->administratorBrowsing);
    manager.m_tabBar.markDirty();
    (void)manager.m_tabBar.rebuildIfDirty();
    TEST_CHECK(manager.m_tabBar.m_slots.size() == 1);
    TEST_CHECK(manager.m_tabBar.m_slots[0].adminShield != nullptr);
    manager.m_tabBar.detachUi();

    // Closing a pane releases its BrowserTab resources.
    std::weak_ptr<bool> closedAlive = manager.m_tabs.findTab(pane1)->alive;
    TEST_CHECK(!closedAlive.expired());
    manager.m_workspace.closeSplitPane(pane1);
    TEST_CHECK(manager.m_tabs.findTab(pane1) == nullptr);
    TEST_CHECK(closedAlive.expired());
    TEST_CHECK(manager.m_tabs.totalPaneCount() == 1);
    TEST_CHECK(!manager.m_tabs.isSplit(pane2));

    // Menu activation path (kSplitLeft, kSplitRight, kSplitUp, kSplitDown, kFocusNextPane,
    // kCloseSplitPane) must route to split handlers without colliding with column fit IDs.
    manager.m_menus.activateEntry({.id = filemanager::menu_id::kSplitRight});
    TEST_CHECK(manager.m_tabs.totalPaneCount() == 2);
    TEST_CHECK(manager.m_tabs.isSplit(manager.activeTab().id));
    TEST_CHECK(
        manager.m_tabs.activeLogicalTab()->root->orientation
        == filemanager::SplitOrientation::Horizontal
    );

    manager.m_menus.activateEntry({.id = filemanager::menu_id::kSplitDown});
    TEST_CHECK(manager.m_tabs.totalPaneCount() == 3);
    const auto* stackedNode = manager.m_tabs.activeLogicalTab()->root->second.get();
    TEST_CHECK(
        stackedNode != nullptr
        && stackedNode->orientation == filemanager::SplitOrientation::Vertical
    );

    const auto focusedBefore = manager.activeTab().id;
    manager.m_menus.activateEntry({.id = filemanager::menu_id::kFocusNextPane});
    TEST_CHECK(manager.activeTab().id != focusedBefore);

    manager.m_menus.activateEntry({.id = filemanager::menu_id::kCloseSplitPane});
    TEST_CHECK(manager.m_tabs.totalPaneCount() == 2);
    manager.m_menus.activateEntry({.id = filemanager::menu_id::kCloseSplitPane});
    TEST_CHECK(manager.m_tabs.totalPaneCount() == 1);
    TEST_CHECK(!manager.m_tabs.isSplit(manager.activeTab().id));
  }

  class StubTextures final : public TextureManager {
  public:
    TextureHandle loadFromFile(const std::string&, int, bool) override { return {}; }
    TextureHandle loadFromEncodedBytes(const std::uint8_t*, std::size_t, bool) override {
      return {};
    }
    TextureHandle loadFromRgba(const std::uint8_t*, int, int, bool) override { return {}; }
    TextureHandle
    loadFromRaw(const std::uint8_t*, std::size_t, int, int, int, PixmapFormat, bool) override {
      return {};
    }
    TextureHandle
    loadFromPixels(const std::uint8_t*, int, int, TextureDataFormat, TextureFilter, bool) override {
      return {};
    }
    TextureHandle createEmpty(int, int, TextureDataFormat, TextureFilter) override { return {}; }
    bool replace(
        TextureHandle&,
        const std::uint8_t*,
        int,
        int,
        TextureDataFormat,
        TextureFilter,
        bool
    ) override {
      return false;
    }
    bool updateSubImage(
        TextureHandle&,
        const std::uint8_t*,
        int,
        int,
        int,
        int,
        TextureDataFormat
    ) override {
      return false;
    }
    void unload(TextureHandle& handle) override { handle = {}; }
    void cleanup() override {}
    void abandonGpuResources() noexcept override {}
    void probeExtensions() override {}
  };

  class StubRenderer final : public Renderer {
  public:
    TextMetrics measureText(
        std::string_view text,
        float fontSize,
        const TextFont&,
        float maxWidth,
        int,
        TextAlign,
        TextEllipsize,
        bool
    ) override {
      const float natural = static_cast<float>(text.size()) * fontSize * 0.5F;
      const float w = maxWidth > 0.0F ? std::min(natural, maxWidth) : natural;
      return TextMetrics{
          .width = w,
          .right = w,
          .bottom = fontSize,
          .inkBottom = fontSize,
          .inkRight = w,
          .capHeight = fontSize * 0.72F,
          .lineCount = text.empty() ? 0 : 1,
      };
    }
    TextMetrics measureFont(float fontSize, const TextFont&) override {
      return TextMetrics{
          .width = fontSize,
          .right = fontSize,
          .bottom = fontSize,
          .inkBottom = fontSize,
          .inkRight = fontSize,
          .capHeight = fontSize * 0.72F,
      };
    }
    void measureTextCursorStops(
        std::string_view text,
        float fontSize,
        const std::vector<std::size_t>& byteOffsets,
        std::vector<float>& outStops,
        const TextFont&
    ) override {
      (void)text;
      outStops.clear();
      for (std::size_t offset : byteOffsets)
        outStops.push_back(static_cast<float>(offset) * fontSize * 0.5F);
    }
    void measureTextCursorStopsWrapped(
        std::string_view,
        float,
        const std::vector<std::size_t>& byteOffsets,
        float,
        std::vector<TextCursorStop>& outStops,
        const TextFont&
    ) override {
      outStops.assign(byteOffsets.size(), TextCursorStop{});
    }
    TextMetrics measureGlyph(char32_t, float fontSize) override {
      return TextMetrics{
          .width = fontSize,
          .right = fontSize,
          .bottom = fontSize,
          .capHeight = fontSize
      };
    }
    TextureManager& textureManager() override { return m_textures; }
    float renderScale() const noexcept override { return 1.0F; }

  private:
    StubTextures m_textures;
  };

  static void runPaneAdapterRenderRegressionTest() {

    nythera::test::ScopedTestEnv env({.prefix = "nythera-files-split-render"});
    const auto dirA = env.root() / "dir-a";
    const auto subFolder = dirA / "SubFolder";
    std::filesystem::create_directories(subFolder / "NestedFolder");
    {
      std::ofstream out(dirA / "alpha.txt");
      out << "hello world";
    }

    FileManager manager(FileManager::StartupOptions{.explicitPath = dirA});
    auto& tab = manager.activeTab();
    tab.session.navigateLocation(dirA, false);
    for (int i = 0; i < 200 && tab.session.loading(); ++i)
      g_main_context_iteration(nullptr, TRUE);
    while (g_main_context_iteration(nullptr, FALSE)) {
    }
    tab.session.sortEntries();
    tab.viewState.gridMode = false;

    StubRenderer renderer;
    Flex root;
    root.setAlign(FlexAlign::Stretch);
    manager.m_workspace.buildSplitWorkspace(root);
    const auto detach =
        nythera::test::makeScopeExit([&] { manager.m_workspace.detachSplitWorkspace(); });
    manager.m_workspace.setPaneAdapterRenderers(&renderer);
    root.setSize(960.0F, 640.0F);
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);

    auto& slot0 = manager.m_workspace.m_paneSlots[0];
    TEST_CHECK(slot0.adapter != nullptr);
    TEST_CHECK(slot0.adapter->itemCount() == 2);

    auto collectLabelTexts = [](const Node& node) {
      std::vector<std::string> texts;
      auto visit = [&](auto& self, const Node& current) -> void {
        if (const auto* label = dynamic_cast<const Label*>(&current);
            label && (!label->text().empty()))
          texts.push_back(label->text());

        for (const auto& child : current.children())
          self(self, *child);
      };
      visit(visit, node);
      return texts;
    };

    // Unsplit list mode must bind filename, metadata, and directory icon.
    auto rowNode = slot0.adapter->createTile();
    auto* row = dynamic_cast<FileEntryRow*>(rowNode.get());
    TEST_CHECK(row != nullptr);
    rowNode->setSize(500.0F, 34.0F);
    slot0.adapter->bindTile(*rowNode, 0, false, false);
    TEST_CHECK(row->boundIndex() == 0);
    auto row0Texts = collectLabelTexts(*rowNode);
    TEST_CHECK(std::ranges::find(row0Texts, "SubFolder") != row0Texts.end());
    TEST_CHECK(row->fileIcon() != nullptr);
    slot0.adapter->bindTile(*rowNode, 1, false, false);
    TEST_CHECK(row->boundIndex() == 1);
    auto row1Texts = collectLabelTexts(*rowNode);
    TEST_CHECK(std::ranges::find(row1Texts, "alpha.txt") != row1Texts.end());
    TEST_CHECK(row1Texts.size() >= 2);
    manager.m_viewPreferences.adjustViewScale(4.0F);
    TEST_CHECK(slot0.listHeader->viewScale() == 3.0F);
    manager.m_viewPreferences.adjustViewScale(1.0F);

    // Switching the slot to grid mode via applyPaneViewState resets the adapter cleanly.
    tab.viewState.gridMode = true;
    manager.m_workspace.applyPaneViewState(0);
    auto tileNode = slot0.adapter->createTile();
    auto* tile = dynamic_cast<FileEntryTile*>(tileNode.get());
    TEST_CHECK(tile != nullptr);
    tileNode->setSize(120.0F, 120.0F);
    slot0.adapter->bindTile(*tileNode, 1, false, false);
    TEST_CHECK(tile->boundIndex() == 1);
    auto tileTexts = collectLabelTexts(*tileNode);
    TEST_CHECK(std::ranges::find(tileTexts, "alpha.txt") != tileTexts.end());
    const auto* highlight = dynamic_cast<const Box*>(tile->children().at(0).get());
    const auto* artworkFrame = dynamic_cast<const Box*>(tile->children().at(1).get());
    TEST_CHECK(highlight != nullptr && highlight->visible());
    TEST_CHECK(artworkFrame != nullptr && !artworkFrame->visible());
    tile->setVisualState(false, true, false);
    TEST_CHECK(highlight->style().fill == colorForRole(ColorRole::Hover));
    tile->setVisualState(true, false, false, false, true);
    TEST_CHECK(highlight->style().fill == colorForRole(ColorRole::PrimaryContainer));
    TEST_CHECK(highlight->style().borderWidth == Style::focusRingWidth);
    TEST_CHECK(!artworkFrame->visible());

    const auto gridArtworkSize = [&](float scale, float expectedScale) {
      manager.m_viewPreferences.adjustViewScale(scale);
      TEST_CHECK(slot0.listHeader->viewScale() == expectedScale);
      TEST_CHECK(tab.viewState.gridScale == expectedScale);
      slot0.grid->layout(renderer);
      float iconSize = 0.0F;
      float previewHeight = 0.0F;
      float cellHeight = 0.0F;
      slot0.grid->visitVisibleTiles([&](Node& node, std::size_t index) {
        auto& gridTile = static_cast<FileEntryTile&>(node);
        if (index == 0) {
          iconSize = gridTile.fileIcon()->height();
          cellHeight = node.height();
        } else if (index == 1) {
          gridTile.showThumbnail(renderer, {.id = TextureId(1), .width = 192, .height = 192});
          gridTile.layout(renderer);
          for (const auto& child : gridTile.children()) {
            if (const auto* image = dynamic_cast<const Image*>(child.get());
                image != nullptr && image->visible())
              previewHeight = image->height();
          }
        }
      });
      TEST_CHECK(iconSize > 0.0F && previewHeight > 0.0F);
      return std::array{iconSize, previewHeight, cellHeight};
    };
    const auto normalZoom = gridArtworkSize(1.0F, 1.0F);
    const auto maximumZoom = gridArtworkSize(4.0F, 3.0F);
    TEST_CHECK(manager.m_viewPreferences.directoryViewForPath(dirA).gridScale == 3.0F);
    TEST_CHECK(maximumZoom[0] == 3.0F * normalZoom[0]);
    TEST_CHECK(maximumZoom[1] - normalZoom[1] == maximumZoom[0] - normalZoom[0]);
    TEST_CHECK(maximumZoom[2] - normalZoom[2] == maximumZoom[0] - normalZoom[0]);
    const auto minimumZoom = gridArtworkSize(0.5F, 0.8F);
    TEST_CHECK(minimumZoom[0] < normalZoom[0]);

    tab.viewState.setMode(filemanager::BrowseViewMode::Column);
    tab.selectSingle(subFolder);
    manager.m_workspace.applyPaneViewState(0);
    manager.m_workspace.m_splitContainer->setSize(root.width(), root.height());
    const auto listingGrids = [&] {
      std::vector<const VirtualGridView*> result;
      const auto visit = [&](auto& self, const Node& node) -> void {
        if (!node.visible())
          return;
        if (const auto* grid = dynamic_cast<const VirtualGridView*>(&node))
          result.push_back(grid);
        for (const auto& child : node.children())
          self(self, *child);
      };
      visit(visit, *slot0.container);
      return result;
    };
    const auto containsEntry = [&](const VirtualGridView& grid, std::string_view name) {
      bool found = false;
      grid.visitVisibleTiles([&](Node& tile, std::size_t) {
        const auto labels = collectLabelTexts(tile);
        found |= std::ranges::find(labels, name) != labels.end();
      });
      return found;
    };
    const auto sceneX = [](const Node* node) {
      float x = 0.0F, y = 0.0F;
      Node::absolutePosition(node, x, y);
      return x;
    };
    bool sawParent = false;
    bool sawChild = false;
    for (int attempt = 0; attempt < 200 && !(sawParent && sawChild); ++attempt) {
      manager.m_workspace.syncSplitLayout(renderer);
      for (const auto* grid : listingGrids()) {
        if (grid == slot0.grid)
          continue;
        sawParent |= grid->width() >= 200.0F
            && sceneX(grid) >= sceneX(slot0.container)
            && sceneX(grid) + grid->width() <= sceneX(slot0.grid)
            && containsEntry(*grid, "dir-a");
        sawChild |= grid->width() >= 200.0F && containsEntry(*grid, "NestedFolder");
      }
      if (!(sawParent && sawChild)) {
        while (g_main_context_iteration(nullptr, FALSE)) {
        }
        g_usleep(1000);
      }
    }
    TEST_CHECK(sawParent && sawChild);
    TEST_CHECK(slot0.listHeader->columnMode());
    manager.m_viewPreferences.adjustViewScale(4.0F);
    TEST_CHECK(slot0.listHeader->viewScale() == 3.0F && tab.viewState.viewScale == 3.0F);

    tab.clearSelection();
    manager.m_workspace.syncSplitLayout(renderer);
    const auto grids = listingGrids();
    TEST_CHECK(std::ranges::none_of(grids, [&](const auto* grid) {
      return containsEntry(*grid, "NestedFolder");
    }));
  }

  static void runFocusInvarianceAndHeaderRemovalTest() {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-files-split-focus"});
    const auto dirA = env.root() / "dir-a";
    std::filesystem::create_directories(dirA);

    FileManager manager(FileManager::StartupOptions{.explicitPath = dirA});
    const auto pane1 = manager.m_tabs.activeTabId();
    manager.m_workspace.splitActivePane(filemanager::SplitDirection::Right);
    const auto pane2 = manager.m_tabs.activeTabId();
    TEST_CHECK(pane2 != pane1);

    StubRenderer renderer;
    Flex root;
    Flex rebuiltRoot;
    root.setAlign(FlexAlign::Stretch);
    manager.m_workspace.buildSplitWorkspace(root);
    const auto detach =
        nythera::test::makeScopeExit([&] { manager.m_workspace.detachSplitWorkspace(); });
    manager.m_workspace.setPaneAdapterRenderers(&renderer);
    root.setSize(960.0F, 640.0F);
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);

    auto& slot0 = manager.m_workspace.m_paneSlots[0];
    auto& slot1 = manager.m_workspace.m_paneSlots[1];
    TEST_CHECK(slot0.container != nullptr && slot1.container != nullptr);
    TEST_CHECK(slot0.grid != nullptr && slot1.grid != nullptr);
    TEST_CHECK(slot0.activeBar != nullptr && !slot0.activeBar->participatesInLayout());
    TEST_CHECK(slot1.activeBar != nullptr && !slot1.activeBar->participatesInLayout());
    TEST_CHECK(slot0.adminBadge != nullptr && !slot0.adminBadge->participatesInLayout());
    TEST_CHECK(slot1.adminBadge != nullptr && !slot1.adminBadge->participatesInLayout());
    TEST_CHECK(manager.m_workspace.activeGrid() == slot1.grid);
    TEST_CHECK(&manager.m_workspace.activeListHeader() == slot1.listHeader.get());
    TEST_CHECK(!slot0.activeBar->visible());
    TEST_CHECK(slot1.activeBar->visible());

    // Administrator thumbnails must leave both ordinary panes alone. Shared changes reach both.
    slot0.grid->clearDirty();
    slot1.grid->clearDirty();
    manager.m_workspace.notifyPaneGrids(
        filemanager::WorkspaceController::PaneGridScope::Administrator
    );
    TEST_CHECK(!slot0.grid->layoutDirty() && !slot1.grid->layoutDirty());
    manager.m_workspace.notifyPaneGrids(filemanager::WorkspaceController::PaneGridScope::Bound);
    TEST_CHECK(slot0.grid->layoutDirty() && slot1.grid->layoutDirty());

    const LayoutRect p0Rect{
        slot0.container->x(),
        slot0.container->y(),
        slot0.container->width(),
        slot0.container->height()
    };
    const LayoutRect p1Rect{
        slot1.container->x(),
        slot1.container->y(),
        slot1.container->width(),
        slot1.container->height()
    };
    const LayoutRect
        g0Rect{slot0.grid->x(), slot0.grid->y(), slot0.grid->width(), slot0.grid->height()};
    const LayoutRect
        g1Rect{slot1.grid->x(), slot1.grid->y(), slot1.grid->width(), slot1.grid->height()};
    const LayoutRect divRect{
        manager.m_workspace.m_splitDividers[0].area->x(),
        manager.m_workspace.m_splitDividers[0].area->y(),
        manager.m_workspace.m_splitDividers[0].area->width(),
        manager.m_workspace.m_splitDividers[0].area->height()
    };

    // Switching focus to pane1 and back must not alter any pane or divider dimensions.
    TEST_CHECK(manager.m_tabs.focusPane(pane1));
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);
    TEST_CHECK(manager.m_workspace.activeGrid() == slot0.grid);
    TEST_CHECK(&manager.m_workspace.activeListHeader() == slot0.listHeader.get());
    TEST_CHECK(slot0.activeBar->visible() && !slot1.activeBar->visible());
    TEST_CHECK(std::abs(slot0.container->x() - p0Rect.x) < 0.001F);
    TEST_CHECK(std::abs(slot0.container->y() - p0Rect.y) < 0.001F);
    TEST_CHECK(std::abs(slot0.container->width() - p0Rect.width) < 0.001F);
    TEST_CHECK(std::abs(slot0.container->height() - p0Rect.height) < 0.001F);
    TEST_CHECK(std::abs(slot1.container->width() - p1Rect.width) < 0.001F);
    TEST_CHECK(std::abs(slot1.container->height() - p1Rect.height) < 0.001F);
    TEST_CHECK(std::abs(slot0.grid->y() - g0Rect.y) < 0.001F);
    TEST_CHECK(std::abs(slot0.grid->height() - g0Rect.height) < 0.001F);
    TEST_CHECK(std::abs(slot1.grid->y() - g1Rect.y) < 0.001F);
    TEST_CHECK(std::abs(slot1.grid->height() - g1Rect.height) < 0.001F);
    TEST_CHECK(std::abs(manager.m_workspace.m_splitDividers[0].area->x() - divRect.x) < 0.001F);

    TEST_CHECK(manager.m_tabs.focusPane(pane2));
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);
    TEST_CHECK(manager.m_workspace.activeGrid() == slot1.grid);
    TEST_CHECK(&manager.m_workspace.activeListHeader() == slot1.listHeader.get());
    TEST_CHECK(!slot0.activeBar->visible() && slot1.activeBar->visible());
    TEST_CHECK(std::abs(slot0.grid->height() - g0Rect.height) < 0.001F);
    TEST_CHECK(std::abs(slot1.grid->height() - g1Rect.height) < 0.001F);

    // Rebuilding the scene must keep the logical focus and bind both panes to their new grids.
    manager.m_workspace.detachSplitWorkspace();
    TEST_CHECK(manager.m_workspace.activeGrid() == nullptr);
    TEST_CHECK(manager.m_workspace.gridForPane(pane1) == nullptr);
    TEST_CHECK(manager.m_workspace.gridForPane(pane2) == nullptr);
    rebuiltRoot.setAlign(FlexAlign::Stretch);
    manager.m_workspace.buildSplitWorkspace(rebuiltRoot);
    manager.m_workspace.setPaneAdapterRenderers(&renderer);
    rebuiltRoot.setSize(960.0F, 640.0F);
    rebuiltRoot.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);
    TEST_CHECK(manager.m_tabs.activeTabId() == pane2);
    TEST_CHECK(slot0.grid && slot0.grid == manager.m_workspace.gridForPane(pane1));
    TEST_CHECK(slot1.grid && slot1.grid == manager.m_workspace.gridForPane(pane2));
    TEST_CHECK(manager.m_workspace.activeGrid() == slot1.grid);
    TEST_CHECK(&manager.m_workspace.activeListHeader() == slot1.listHeader.get());
  }

  static void runFolderColumnsAndNarrowPaneTest() {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-files-split-cols"});
    const auto dirA = env.root() / "dir-a";
    const auto dirB = env.root() / "dir-b";
    const auto dirC = env.root() / "dir-c";
    std::filesystem::create_directories(dirA);
    std::filesystem::create_directories(dirB);
    std::filesystem::create_directories(dirC);
    {
      std::ofstream out(dirB / "sample.txt");
      out << "content";
    }

    FileManager manager(FileManager::StartupOptions{.explicitPath = dirC});
    auto waitLoaded = [](filemanager::BrowserTab& tab) {
      for (int i = 0; i < 200 && tab.session.loading(); ++i)
        g_main_context_iteration(nullptr, TRUE);
      while (g_main_context_iteration(nullptr, FALSE)) {
      }
    };

    // Configure distinct folder-level columns for dirA and dirB.
    filemanager::TabViewState viewA = manager.m_viewPreferences.directoryViewForPath(dirA);
    viewA.gridMode = false;
    viewA.columns.visible[filemanager::viewColumnIndex(filemanager::ViewColumn::Size)] = true;
    viewA.columns.visible[filemanager::viewColumnIndex(filemanager::ViewColumn::Modified)] = false;
    TEST_CHECK(manager.m_settings.saveDirectoryView(
        filemanager::FileManagerSettings::folderViewId(manager.m_settings.preferences(), dirA),
        viewA,
        manager.m_settings.loadDirectoryView()
    ));

    filemanager::TabViewState viewB = manager.m_viewPreferences.directoryViewForPath(dirB);
    viewB.gridMode = false;
    viewB.columns.visible[filemanager::viewColumnIndex(filemanager::ViewColumn::Size)] = true;
    viewB.columns.visible[filemanager::viewColumnIndex(filemanager::ViewColumn::Modified)] = true;
    viewB.columns.visible[filemanager::viewColumnIndex(filemanager::ViewColumn::Type)] = true;
    TEST_CHECK(manager.m_settings.saveDirectoryView(
        filemanager::FileManagerSettings::folderViewId(manager.m_settings.preferences(), dirB),
        viewB,
        manager.m_settings.loadDirectoryView()
    ));

    const auto pane1 = manager.m_tabs.activeTabId();
    manager.m_tabs.findTab(pane1)->session.navigateLocation(dirA, false);
    waitLoaded(*manager.m_tabs.findTab(pane1));

    manager.m_workspace.splitActivePane(filemanager::SplitDirection::Right);
    const auto pane2 = manager.m_tabs.activeTabId();
    manager.m_tabs.findTab(pane2)->session.navigateLocation(dirB, false);
    waitLoaded(*manager.m_tabs.findTab(pane2));

    StubRenderer renderer;
    Flex root;
    root.setAlign(FlexAlign::Stretch);
    manager.m_workspace.buildSplitWorkspace(root);
    const auto detach =
        nythera::test::makeScopeExit([&] { manager.m_workspace.detachSplitWorkspace(); });
    manager.m_workspace.setPaneAdapterRenderers(&renderer);
    root.setSize(960.0F, 640.0F);
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);

    auto& slot0 = manager.m_workspace.m_paneSlots[0];
    auto& slot1 = manager.m_workspace.m_paneSlots[1];
    TEST_CHECK(slot0.listHeader->visibleColumns().size() == 2); // Name, Size
    TEST_CHECK(slot1.listHeader->visibleColumns().size() == 4); // Name, Size, Modified, Type

    // Navigate away and back to dirB -> restores dirB's configured columns.
    manager.m_tabs.findTab(pane2)->session.navigateLocation(dirC, false);
    waitLoaded(*manager.m_tabs.findTab(pane2));
    manager.m_tabs.findTab(pane2)->session.navigateLocation(dirB, false);
    waitLoaded(*manager.m_tabs.findTab(pane2));
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);
    TEST_CHECK(slot1.listHeader->visibleColumns().size() == 4);

    // Same folder (using remembered folder view) in both panes -> changing a column in pane1
    // updates pane2 as well.
    manager.m_tabs.findTab(pane1)->session.navigateLocation(dirC, false);
    waitLoaded(*manager.m_tabs.findTab(pane1));
    manager.m_tabs.findTab(pane2)->session.navigateLocation(dirC, false);
    waitLoaded(*manager.m_tabs.findTab(pane2));
    TEST_CHECK(manager.m_tabs.focusPane(pane1));
    manager.m_menus.activateEntry(
        {.id = filemanager::menu_id::kFirstColumnAction
             + static_cast<int>(filemanager::viewColumnIndex(filemanager::ViewColumn::Type))}
    );
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);
    TEST_CHECK(
        std::ranges::contains(slot0.listHeader->visibleColumns(), filemanager::ViewColumn::Type)
    );
    TEST_CHECK(
        std::ranges::contains(slot1.listHeader->visibleColumns(), filemanager::ViewColumn::Type)
    );

    // Narrow pane preserves all configured columns and enables horizontal scrolling.
    root.setSize(440.0F, 480.0F);
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);
    TEST_CHECK(
        std::ranges::contains(slot0.listHeader->visibleColumns(), filemanager::ViewColumn::Type)
    );
    TEST_CHECK(slot0.listHeader->contentWidth() > slot0.listHeader->m_viewportWidth);

    // Wide unsplit saved Name width (e.g. 727px) must compress in split panes so other configured
    // columns (Size, Modified, Type) remain visible in both panes, and restore when unsplit.
    auto& pane1View = manager.m_tabs.findTab(pane1)->viewState;
    pane1View.widths[filemanager::ViewColumn::Name] = 727.0F;
    pane1View.widths[filemanager::ViewColumn::Size] = 79.0F;
    pane1View.widths[filemanager::ViewColumn::Modified] = 140.0F;
    pane1View.widths[filemanager::ViewColumn::Type] = 68.0F;
    pane1View.columns.visible[filemanager::viewColumnIndex(filemanager::ViewColumn::Size)] = true;
    pane1View.columns.visible[filemanager::viewColumnIndex(filemanager::ViewColumn::Modified)] =
        true;
    pane1View.columns.visible[filemanager::viewColumnIndex(filemanager::ViewColumn::Type)] = true;
    manager.m_tabs.findTab(pane2)->viewState = pane1View;
    manager.m_workspace.applyPaneViewState(0);
    manager.m_workspace.applyPaneViewState(1);

    root.setSize(1200.0F, 640.0F);
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);
    for (const auto* slotPtr : {&slot0, &slot1}) {
      const float vpW = slotPtr->listHeader->m_viewportWidth;
      TEST_CHECK(vpW > 400.0F && vpW < 650.0F);
      TEST_CHECK(slotPtr->listHeader->listColumns()[filemanager::ViewColumn::Name] < vpW);
      const auto sizeBounds = filemanager::listColumnBounds(
          filemanager::ViewColumn::Size,
          slotPtr->listHeader->listColumns(),
          slotPtr->listHeader->visibleColumns(),
          Style::spaceSm,
          0.0F,
          slotPtr->listHeader->sidePadding()
      );
      const auto modBounds = filemanager::listColumnBounds(
          filemanager::ViewColumn::Modified,
          slotPtr->listHeader->listColumns(),
          slotPtr->listHeader->visibleColumns(),
          Style::spaceSm,
          0.0F,
          slotPtr->listHeader->sidePadding()
      );
      TEST_CHECK(sizeBounds.right <= vpW);
      TEST_CHECK(modBounds.right <= vpW);
    }

    // Closing back to 1 pane restores the full saved Name width (727px).
    manager.m_workspace.closeSplitPane(pane2);
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);
    TEST_CHECK(
        std::abs(slot0.listHeader->listColumns()[filemanager::ViewColumn::Name] - 727.0F) < 0.01F
    );
  }

  static void runDirectionalSplitAndContextMenuTest() {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-files-split-ctx"});
    const auto dirA = env.root() / "dir-a";
    const auto subDir = dirA / "sub";
    const auto plainFile = dirA / "note.txt";
    std::filesystem::create_directories(subDir);
    {
      std::ofstream out(plainFile);
      out << "hello";
    }

    FileManager manager(FileManager::StartupOptions{.explicitPath = dirA});
    auto& tab = manager.activeTab();
    tab.session.navigateLocation(dirA, false);
    for (int i = 0; i < 200 && tab.session.loading(); ++i)
      g_main_context_iteration(nullptr, TRUE);
    while (g_main_context_iteration(nullptr, FALSE)) {
    }
    tab.session.sortEntries();

    std::optional<std::size_t> dirIdx;
    std::optional<std::size_t> fileIdx;
    for (std::size_t i = 0; i < tab.session.entries().size(); ++i) {
      if (tab.session.entries()[i].absPath == subDir)
        dirIdx = i;
      else if (tab.session.entries()[i].absPath == plainFile)
        fileIdx = i;
    }
    TEST_CHECK(dirIdx.has_value() && fileIdx.has_value());

    tab.selectSingle(subDir);
    const auto dirMenu = manager.m_menus.itemContextMenuEntries(*dirIdx, true);
    tab.selectSingle(plainFile);
    const auto fileMenu = manager.m_menus.itemContextMenuEntries(*fileIdx, true);
    const auto hasOpenInSplit = [](const std::vector<ContextMenuControlEntry>& entries) {
      return std::ranges::find(
                 entries,
                 filemanager::menu_id::kOpenInSplitSubmenu,
                 &ContextMenuControlEntry::id
             )
          != entries.end();
    };
    TEST_CHECK(hasOpenInSplit(dirMenu));
    TEST_CHECK(!hasOpenInSplit(fileMenu));
    TEST_CHECK(!dirMenu.empty() && dirMenu.back().id == filemanager::menu_id::kProperties);

    // Open subDir in Split Left -> new pane is first child of Horizontal root.
    manager.m_menus.m_contextMenuTarget = subDir;
    manager.m_menus.activateEntry({.id = filemanager::menu_id::kOpenInSplitLeft});
    TEST_CHECK(manager.m_tabs.totalPaneCount() == 2);
    const auto* rootNode = manager.m_tabs.activeLogicalTab()->root.get();
    TEST_CHECK(
        rootNode != nullptr && rootNode->orientation == filemanager::SplitOrientation::Horizontal
    );
    TEST_CHECK(rootNode->first != nullptr && rootNode->first->paneId == manager.activeTab().id);
    TEST_CHECK(manager.activeTab().session.path() == subDir);

    // Split Up on focused pane -> new pane is first child of Vertical node.
    const auto prevFocused = manager.activeTab().id;
    manager.m_menus.activateEntry({.id = filemanager::menu_id::kSplitUp});
    TEST_CHECK(manager.m_tabs.totalPaneCount() == 3);
    const auto* leftBranch = manager.m_tabs.activeLogicalTab()->root->first.get();
    TEST_CHECK(
        leftBranch != nullptr && leftBranch->orientation == filemanager::SplitOrientation::Vertical
    );
    TEST_CHECK(leftBranch->first->paneId == manager.activeTab().id);
    TEST_CHECK(leftBranch->second->paneId == prevFocused);
  }

  static void runTabMoveAndPaneCountBadgeTest() {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-files-split-move"});
    const auto homeDir = env.root() / "Home";
    const auto docsDir = env.root() / "Documents";
    const auto extraDir = env.root() / "Extra";
    std::filesystem::create_directories(homeDir);
    std::filesystem::create_directories(docsDir);
    std::filesystem::create_directories(extraDir);

    FileManager manager(FileManager::StartupOptions{.explicitPath = homeDir});
    auto tabBarNode = manager.m_tabBar.buildUi();
    const auto detachTabBar = nythera::test::makeScopeExit([&] { manager.m_tabBar.detachUi(); });

    const auto homeId = manager.m_tabs.activeTabId();
    // Splitting a single tab must NOT force the tab bar visible when alwaysShowTabBar is false.
    manager.m_alwaysShowTabBar = false;
    manager.m_tabBar.markDirty();
    (void)manager.m_tabBar.rebuildIfDirty();
    TEST_CHECK(!manager.m_tabBar.visible());

    // Open Documents as a second tab with custom state.
    const auto docsId = manager.m_tabs.openTab(
        docsDir,
        manager.m_viewPreferences.directoryViewForPath(docsDir),
        false
    );
    TEST_CHECK(docsId != filemanager::kInvalidTabId);
    auto* docsTab = manager.m_tabs.findTab(docsId);
    TEST_CHECK(docsTab != nullptr);
    docsTab->selectSingle(docsDir / "report.txt");
    docsTab->viewState.gridMode = true;
    docsTab->scrollState.offset = 42.0F;
    docsTab->session.setHistory({{extraDir, std::nullopt}}, {});

    // Switch back to Home as the active tab.
    TEST_CHECK(manager.m_tabs.activateTab(homeId));
    (void)manager.m_tabBar.rebuildIfDirty();
    TEST_CHECK(manager.m_tabBar.visible());
    TEST_CHECK(manager.m_tabBar.m_slots.size() == 2);
    TEST_CHECK(manager.m_tabBar.m_slots[0].paneCountBadge != nullptr);
    TEST_CHECK(!manager.m_tabBar.m_slots[0].paneCountBadge->visible());

    // Tab context menu enables Split directions on Documents and disables them on Home (active).
    const auto docsMenu = manager.m_tabBar.tabContextMenuEntries(docsId);
    const auto homeMenu = manager.m_tabBar.tabContextMenuEntries(homeId);
    const auto findTabMenu = [](const std::vector<ContextMenuControlEntry>& entries, int id) {
      return std::ranges::find(entries, id, &ContextMenuControlEntry::id);
    };
    const auto docsSplitRight = findTabMenu(docsMenu, filemanager::menu_id::kTabContextSplitRight);
    const auto homeSplitRight = findTabMenu(homeMenu, filemanager::menu_id::kTabContextSplitRight);
    TEST_CHECK(docsSplitRight != docsMenu.end() && docsSplitRight->enabled);
    TEST_CHECK(homeSplitRight != homeMenu.end() && !homeSplitRight->enabled);

    // Move Documents into Home via Split Right.
    manager.m_tabBar.m_contextMenuTabId = docsId;
    manager.m_menus.activateEntry({.id = filemanager::menu_id::kTabContextSplitRight});
    TEST_CHECK(manager.m_tabs.count() == 1);
    TEST_CHECK(manager.m_tabs.totalPaneCount() == 2);
    TEST_CHECK(manager.m_tabs.findTab(docsId) == docsTab);
    TEST_CHECK(docsTab->session.path() == docsDir);
    TEST_CHECK(docsTab->selectedPath() == (docsDir / "report.txt"));
    TEST_CHECK(docsTab->viewState.gridMode);
    TEST_CHECK(std::abs(docsTab->scrollState.offset - 42.0F) < 0.001F);
    TEST_CHECK(docsTab->session.backHistory().size() == 1);

    (void)manager.m_tabBar.rebuildIfDirty();
    TEST_CHECK(manager.m_tabBar.m_slots.size() == 1);
    TEST_CHECK(manager.m_tabBar.m_slots[0].paneCountBadge->visible());
    TEST_CHECK(manager.m_tabBar.m_slots[0].paneCountLabel->text() == "2");

    // Split up to 3 and 4 panes -> badge updates to "3" and "4", then hides when closed back to 1.
    manager.m_workspace.splitActivePane(filemanager::SplitDirection::Down);
    (void)manager.m_tabBar.rebuildIfDirty();
    TEST_CHECK(manager.m_tabBar.m_slots[0].paneCountLabel->text() == "3");
    manager.m_workspace.splitActivePane(filemanager::SplitDirection::Up);
    (void)manager.m_tabBar.rebuildIfDirty();
    TEST_CHECK(manager.m_tabBar.m_slots[0].paneCountLabel->text() == "4");

    manager.m_workspace.closeSplitPane(manager.activeTab().id);
    manager.m_workspace.closeSplitPane(manager.activeTab().id);
    manager.m_workspace.closeSplitPane(manager.activeTab().id);
    (void)manager.m_tabBar.rebuildIfDirty();
    TEST_CHECK(!manager.m_tabBar.m_slots[0].paneCountBadge->visible());
  }

  static void runHoverCloseButtonTest() {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-files-split-hover-close"});
    const auto dirA = env.root() / "dir-a";
    std::filesystem::create_directories(dirA);

    FileManager manager(FileManager::StartupOptions{.explicitPath = dirA});
    const auto pane1 = manager.m_tabs.activeTabId();

    StubRenderer renderer;
    Flex root;
    root.setAlign(FlexAlign::Stretch);
    manager.m_workspace.buildSplitWorkspace(root);
    const auto detach =
        nythera::test::makeScopeExit([&] { manager.m_workspace.detachSplitWorkspace(); });
    manager.m_workspace.setPaneAdapterRenderers(&renderer);
    root.setSize(960.0F, 640.0F);
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);

    auto& slot0 = manager.m_workspace.m_paneSlots[0];
    auto& slot1 = manager.m_workspace.m_paneSlots[1];
    TEST_CHECK(slot0.closeButton != nullptr);
    TEST_CHECK(!slot0.closeButton->participatesInLayout());
    TEST_CHECK(
        slot0.closeButton->label() != nullptr && slot0.closeButton->label()->text() == "\xC3\x97"
    );

    // Single pane: hovering must never reveal the close button.
    PointerEvent motion{.type = PointerEvent::Type::Motion};
    (void)manager.m_workspace.handleSplitPointer(motion, 100.0F, 100.0F);
    TEST_CHECK(!slot0.closeButton->visible());
    TEST_CHECK(!slot0.closeButton->hitTestVisible());
    TEST_CHECK(std::abs(slot0.closeButton->opacity()) < 0.001F);

    // Split into 2 panes (pane2 is focused).
    manager.m_workspace.splitActivePane(filemanager::SplitDirection::Right);
    const auto pane2 = manager.m_tabs.activeTabId();
    TEST_CHECK(pane2 != pane1);
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);
    TEST_CHECK(!slot0.closeButton->visible());
    TEST_CHECK(!slot1.closeButton->visible());

    // Hover over pane1 (slot0) -> only slot0 close button reveals; focus remains on pane2.
    const float p0x = slot0.container->x() + 40.0F;
    const float p0y = slot0.container->y() + 40.0F;
    (void)manager.m_workspace.handleSplitPointer(motion, p0x, p0y);
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);
    TEST_CHECK(slot0.closeButton->visible());
    TEST_CHECK(slot0.closeButton->hitTestVisible());
    TEST_CHECK(std::abs(slot0.closeButton->opacity() - 1.0F) < 0.001F);
    TEST_CHECK(!slot1.closeButton->visible());
    TEST_CHECK(manager.activeTab().id == pane2);

    // Clicking over slot0's close button must NOT switch focus to pane1 before closing,
    // and delivering the click through InputDispatcher must close pane1 via closeButton->onClick.
    const float closeCenterX = slot0.closeButton->x() + slot0.closeButton->width() * 0.5F;
    const float closeCenterY = slot0.closeButton->y() + slot0.closeButton->height() * 0.5F;
    TEST_CHECK(manager.m_workspace.isPointOverSplitCloseButton(closeCenterX, closeCenterY));
    PointerEvent press{.type = PointerEvent::Type::Button, .button = BTN_LEFT, .pressed = true};
    (void)manager.m_workspace.handleSplitPointer(press, closeCenterX, closeCenterY);
    TEST_CHECK(manager.activeTab().id == pane2);

    InputDispatcher clickDispatcher;
    clickDispatcher.setSceneRoot(&root);
    clickDispatcher.pointerMotion(closeCenterX, closeCenterY, 1);
    TEST_CHECK(
        clickDispatcher.pointerButton(closeCenterX, closeCenterY, BTN_LEFT, true, 2, 100, false)
    );
    TEST_CHECK(
        clickDispatcher.pointerButton(closeCenterX, closeCenterY, BTN_LEFT, false, 3, 120, false)
    );
    TEST_CHECK(manager.m_tabs.totalPaneCount() == 1);
    TEST_CHECK(manager.activeTab().id == pane2);

    // Re-split for remaining hover tests.
    manager.m_workspace.splitActivePane(filemanager::SplitDirection::Right);
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);

    // Move pointer to pane2 (slot1) -> slot0 hides, slot1 reveals; focus unchanged.
    const float p1x = slot1.container->x() + 40.0F;
    const float p1y = slot1.container->y() + 40.0F;
    (void)manager.m_workspace.handleSplitPointer(motion, p1x, p1y);
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);
    TEST_CHECK(!slot0.closeButton->visible());
    TEST_CHECK(slot1.closeButton->visible());

    // Move pointer over divider -> all close buttons hide.
    const auto& div0 = manager.m_workspace.m_splitDividers[0];
    const float divX = div0.area->x() + div0.area->width() * 0.5F;
    const float divY = div0.area->y() + div0.area->height() * 0.5F;
    (void)manager.m_workspace.handleSplitPointer(motion, divX, divY);
    TEST_CHECK(!slot0.closeButton->visible());
    TEST_CHECK(!slot1.closeButton->visible());

    // Re-hover slot1, then PointerEvent::Type::Leave -> hides all close buttons.
    (void)manager.m_workspace.handleSplitPointer(motion, p1x, p1y);
    TEST_CHECK(slot1.closeButton->visible());
    PointerEvent leave{.type = PointerEvent::Type::Leave};
    (void)manager.m_workspace.handleSplitPointer(leave, 0.0F, 0.0F);
    TEST_CHECK(!slot0.closeButton->visible());
    TEST_CHECK(!slot1.closeButton->visible());

    // Close button sits in top-right corner with room to the left for the admin shield in split
    // mode.
    (void)manager.m_workspace.handleSplitPointer(motion, p1x, p1y);
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);
    TEST_CHECK(slot1.closeButton->visible());
    TEST_CHECK(slot1.closeButton->width() == 22.0F && slot1.closeButton->height() == 22.0F);
    TEST_CHECK(slot1.closeButton->x() >= 26.0F);

    // Split up to 4 panes and verify closing via closeSplitPane hides buttons when down to 1.
    manager.m_workspace.splitActivePane(filemanager::SplitDirection::Down);
    manager.m_workspace.splitActivePane(filemanager::SplitDirection::Left);
    TEST_CHECK(manager.m_tabs.totalPaneCount() == 4);
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);
    const auto paneToClose = manager.m_workspace.m_paneSlots[2].paneId;
    manager.m_workspace.closeSplitPane(paneToClose);
    TEST_CHECK(manager.m_tabs.totalPaneCount() == 3);
    manager.m_workspace.closeSplitPane(manager.activeTab().id);
    manager.m_workspace.closeSplitPane(manager.activeTab().id);
    TEST_CHECK(manager.m_tabs.totalPaneCount() == 1);
    root.layout(renderer);
    manager.m_workspace.syncSplitLayout(renderer);
    TEST_CHECK(!slot0.closeButton->visible());
    TEST_CHECK(!slot1.closeButton->visible());
  }

  static void runFolderColumnResizeTest() {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-files-col-resize"});
    const auto level1 = env.root() / "level1";
    const auto level2 = level1 / "level2";
    const auto level3 = level2 / "level3";
    std::filesystem::create_directories(level3);
    {
      std::ofstream out(level1 / "ancestor_very_long_filename_for_elision_check.txt");
      out << "a";
    }
    {
      std::ofstream out(level2 / "active_very_long_filename_for_elision_check.txt");
      out << "b";
    }
    {
      std::ofstream out(level3 / "preview_very_long_filename_for_elision_check.txt");
      out << "c";
    }

    FileManager manager(FileManager::StartupOptions{.explicitPath = level2});
    auto& tab = manager.activeTab();
    auto waitLoaded = [&] {
      for (int i = 0; i < 200 && (tab.session.loading() || tab.session.entries().empty()); ++i) {
        g_main_context_iteration(nullptr, FALSE);
        g_usleep(1000);
      }
      while (g_main_context_iteration(nullptr, FALSE)) {
      }
    };
    tab.session.enumerate(level2);
    waitLoaded();

    StubRenderer renderer;
    Flex root;
    root.setAlign(FlexAlign::Stretch);
    manager.m_workspace.buildSplitWorkspace(root);
    const auto detach =
        nythera::test::makeScopeExit([&] { manager.m_workspace.detachSplitWorkspace(); });
    manager.m_workspace.setPaneAdapterRenderers(&renderer);
    root.setSize(1280.0F, 640.0F);
    root.layout(renderer);
    manager.m_workspace.m_splitContainer->setSize(root.width(), root.height());
    manager.m_workspace.syncSplitLayout(renderer);

    tab.viewState.setMode(filemanager::BrowseViewMode::Column);
    tab.selectSingle(level3);
    manager.m_workspace.applyPaneViewState(0);

    auto& slot0 = manager.m_workspace.m_paneSlots[0];
    const auto collectVisibleGrids = [&] {
      std::vector<const VirtualGridView*> result;
      const auto visit = [&](auto& self, const Node& node) -> void {
        if (!node.visible())
          return;
        if (const auto* grid = dynamic_cast<const VirtualGridView*>(&node))
          result.push_back(grid);
        for (const auto& child : node.children())
          self(self, *child);
      };
      visit(visit, *slot0.container);
      return result;
    };
    const auto collectResizeDividers = [&] {
      std::vector<InputArea*> result;
      const auto visit = [&](auto& self, Node& node) -> void {
        if (!node.visible())
          return;
        if (auto* area = dynamic_cast<InputArea*>(&node);
            area && (area->cursorShape() == WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_COL_RESIZE))
          result.push_back(area);

        for (const auto& child : node.children())
          self(self, *child);
      };
      visit(visit, *slot0.container);
      std::ranges::sort(result, [](const InputArea* a, const InputArea* b) {
        float ax = 0.0F, ay = 0.0F, bx = 0.0F, by = 0.0F;
        Node::absolutePosition(a, ax, ay);
        Node::absolutePosition(b, bx, by);
        return ax < bx;
      });
      return result;
    };
    const auto collectLabelTexts = [](const Node& node) {
      std::vector<std::string> texts;
      const auto visit = [&](auto& self, const Node& current) -> void {
        if (const auto* label = dynamic_cast<const Label*>(&current);
            label && !label->text().empty())
          texts.push_back(label->text());
        for (const auto& child : current.children())
          self(self, *child);
      };
      visit(visit, node);
      return texts;
    };
    const auto containsEntry = [&](const VirtualGridView& grid, std::string_view prefix) {
      bool found = false;
      grid.visitVisibleTiles([&](Node& tile, std::size_t) {
        const auto labels = collectLabelTexts(tile);
        found |= std::ranges::any_of(labels, [&](const std::string& text) {
          return text.starts_with(prefix);
        });
      });
      return found;
    };

    // Ancestors and preview enumerate independently. Wait for every grid used by the resize checks.
    bool ready = false;
    bool hasRoot = false;
    bool hasLevel1 = false;
    bool hasLevel3 = false;
    for (int attempt = 0; attempt < 200 && !ready; ++attempt) {
      manager.m_workspace.syncSplitLayout(renderer);
      const auto grids = collectVisibleGrids();
      hasRoot = false;
      hasLevel1 = false;
      hasLevel3 = false;
      for (const auto* grid : grids) {
        hasRoot |= containsEntry(*grid, "level1");
        hasLevel1 |= containsEntry(*grid, "ancestor_");
        hasLevel3 |= containsEntry(*grid, "preview_");
      }
      ready = hasRoot && hasLevel1 && hasLevel3;
      if (!ready) {
        while (g_main_context_iteration(nullptr, FALSE)) {
        }
        g_usleep(1000);
      }
    }
    TEST_CHECK(hasRoot);
    TEST_CHECK(hasLevel1);
    TEST_CHECK(hasLevel3);

    const auto dividers = collectResizeDividers();
    // Expect at least an internal ancestor divider, the outer ancestor divider, and the preview
    // divider.
    TEST_CHECK(dividers.size() >= 3);

    InputDispatcher dispatcher;
    dispatcher.setSceneRoot(&root);
    auto syncAndLayout = [&] {
      root.layout(renderer);
      manager.m_workspace.syncSplitLayout(renderer);
    };
    std::uint32_t serial = 1;
    std::uint32_t timeMs = 100;
    auto dragDivider = [&](InputArea* div, float deltaX) {
      float dx = 0.0F, dy = 0.0F;
      Node::absolutePosition(div, dx, dy);
      const float startX = dx + div->width() * 0.5F;
      const float y = dy + div->height() * 0.5F;
      dispatcher.pointerEnter(startX, y, serial++);
      dispatcher.pointerButton(startX, y, BTN_LEFT, true, serial++, timeMs, false);
      syncAndLayout();
      dispatcher.pointerMotion(startX + deltaX, y, serial++);
      syncAndLayout();
      dispatcher.pointerButton(startX + deltaX, y, BTN_LEFT, false, serial++, timeMs + 16, false);
      syncAndLayout();
      timeMs += 500;
    };
    auto doubleClickDivider = [&](InputArea* div) {
      float dx = 0.0F, dy = 0.0F;
      Node::absolutePosition(div, dx, dy);
      const float x = dx + div->width() * 0.5F;
      const float y = dy + div->height() * 0.5F;
      dispatcher.pointerEnter(x, y, serial++);
      dispatcher.pointerButton(x, y, BTN_LEFT, true, serial++, timeMs, false);
      dispatcher.pointerButton(x, y, BTN_LEFT, false, serial++, timeMs + 10, false);
      dispatcher.pointerButton(x, y, BTN_LEFT, true, serial++, timeMs + 40, false);
      dispatcher.pointerButton(x, y, BTN_LEFT, false, serial++, timeMs + 50, false);
      syncAndLayout();
      timeMs += 500;
    };

    const auto findGridWith = [&](std::string_view entryName) -> const VirtualGridView* {
      for (const auto* grid : collectVisibleGrids()) {
        if (containsEntry(*grid, entryName))
          return grid;
      }
      return nullptr;
    };

    // 1. Internal ancestor divider: resize env.root() column (left of divider) and verify left edge
    // stays anchored, divider tracks the cursor, scroll offset does not jump, and tile width
    // adapts.
    const auto findAncestorScroll = [&] -> const ScrollView* {
      const ScrollView* found = nullptr;
      const auto visit = [&](auto& self, const Node& node) -> void {
        if (found != nullptr || !node.visible())
          return;
        if (const auto* sv = dynamic_cast<const ScrollView*>(&node);
            sv != nullptr && sv->orientation() == ScrollOrientation::Horizontal) {
          found = sv;
          return;
        }
        for (const auto& child : node.children())
          self(self, *child);
      };
      visit(visit, *slot0.container);
      return found;
    };
    const auto* ancestorScroll = findAncestorScroll();
    TEST_CHECK(ancestorScroll != nullptr);
    const auto* envRootGrid = findGridWith("level1");
    TEST_CHECK(envRootGrid != nullptr);
    const float envRootInitialW = envRootGrid->width();
    float envRootLeftBefore = 0.0F;
    float envRootTopBefore = 0.0F;
    Node::absolutePosition(envRootGrid, envRootLeftBefore, envRootTopBefore);
    InputArea* internalDiv = dividers[dividers.size() - 3];
    float divXBefore = 0.0F;
    float divYBefore = 0.0F;
    Node::absolutePosition(internalDiv, divXBefore, divYBefore);
    const float scrollBefore = ancestorScroll->scrollOffset();

    dragDivider(internalDiv, 64.0F);
    TEST_CHECK(std::abs(envRootGrid->width() - (envRootInitialW + 64.0F)) < 1.5F);
    float envRootLeftAfter = 0.0F;
    float envRootTopAfter = 0.0F;
    Node::absolutePosition(envRootGrid, envRootLeftAfter, envRootTopAfter);
    float divXAfter = 0.0F;
    float divYAfter = 0.0F;
    Node::absolutePosition(internalDiv, divXAfter, divYAfter);
    TEST_CHECK(std::abs(envRootLeftAfter - envRootLeftBefore) < 0.5F);
    TEST_CHECK(std::abs((divXAfter - divXBefore) - 64.0F) < 1.5F);
    TEST_CHECK(std::abs(ancestorScroll->scrollOffset() - scrollBefore) < 0.5F);
    envRootGrid->visitVisibleTiles([&](Node& tile, std::size_t) {
      TEST_CHECK(std::abs(tile.width() - envRootGrid->width()) < 4.0F);
    });

    // Shrinking back keeps left edge anchored and tracks cursor leftward.
    dragDivider(internalDiv, -32.0F);
    TEST_CHECK(std::abs(envRootGrid->width() - (envRootInitialW + 32.0F)) < 1.5F);
    Node::absolutePosition(envRootGrid, envRootLeftAfter, envRootTopAfter);
    TEST_CHECK(std::abs(envRootLeftAfter - envRootLeftBefore) < 0.5F);
    TEST_CHECK(std::abs(ancestorScroll->scrollOffset() - scrollBefore) < 0.5F);

    // Double-click resets env.root() column width.
    doubleClickDivider(internalDiv);
    TEST_CHECK(std::abs(envRootGrid->width() - 224.0F) < 2.0F);

    // 2. Outer ancestor divider: widens level1 + ancestor viewport and shrinks active grid,
    // preserving minimum active width.
    const auto* level1Grid = findGridWith("ancestor_");
    TEST_CHECK(level1Grid != nullptr);
    InputArea* outerAncestorDiv = dividers[dividers.size() - 2];
    const float activeInitialW = slot0.grid->width();
    float activeTileInitialW = 0.0F;
    slot0.grid->visitVisibleTiles([&](Node& tile, std::size_t) {
      activeTileInitialW = tile.width();
    });
    TEST_CHECK(activeTileInitialW > 0.0F);
    dragDivider(outerAncestorDiv, 90.0F);
    TEST_CHECK(std::abs(level1Grid->width() - (224.0F + 90.0F)) < 1.5F);
    TEST_CHECK(slot0.grid->width() < activeInitialW - 50.0F);
    TEST_CHECK(slot0.grid->width() >= 140.0F - 1.0F);
    const float activeShrink = activeInitialW - slot0.grid->width();
    slot0.grid->visitVisibleTiles([&](Node& tile, std::size_t) {
      TEST_CHECK(std::abs((activeTileInitialW - tile.width()) - activeShrink) < 1.5F);
    });

    // 3. Preview divider: dragging left widens preview column and narrows active column.
    const auto* previewGrid = findGridWith("preview_");
    TEST_CHECK(previewGrid != nullptr);
    const float previewInitialW = previewGrid->width();
    InputArea* previewDiv = dividers.back();
    dragDivider(previewDiv, -60.0F);
    TEST_CHECK(std::abs(previewGrid->width() - (previewInitialW + 60.0F)) < 1.5F);
    previewGrid->visitVisibleTiles([&](Node& tile, std::size_t) {
      TEST_CHECK(std::abs(tile.width() - previewGrid->width()) < 4.0F);
    });

    // Double-click resets preview column width.
    doubleClickDivider(previewDiv);
    TEST_CHECK(std::abs(previewGrid->width() - previewInitialW) < 2.0F);

    // 4. Preserving navigation, selection, and per-directory width persistence.
    dragDivider(internalDiv, 48.0F);
    TEST_CHECK(std::abs(envRootGrid->width() - (224.0F + 48.0F)) < 1.5F);
    tab.session.navigateLocation(level1, false);
    waitLoaded();
    tab.viewState.setMode(filemanager::BrowseViewMode::Column);
    manager.m_workspace.applyPaneViewState(0);
    syncAndLayout();
    syncAndLayout();
    TEST_CHECK(tab.session.path() == level1);
    const auto* persistedEnvRootGrid = findGridWith("level1");
    TEST_CHECK(persistedEnvRootGrid != nullptr);
    TEST_CHECK(std::abs(persistedEnvRootGrid->width() - (224.0F + 48.0F)) < 1.5F);
    tab.selectSingle(level1 / "ancestor_very_long_filename_for_elision_check.txt");
    TEST_CHECK(
        tab.selectedPath() == (level1 / "ancestor_very_long_filename_for_elision_check.txt")
    );

    // 5. Switching away from Column View hides all column resize dividers.
    tab.viewState.setMode(filemanager::BrowseViewMode::List);
    manager.m_workspace.applyPaneViewState(0);
    syncAndLayout();
    TEST_CHECK(collectResizeDividers().empty());
  }

  static void runColumnViewPreferenceNavigationTest() {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-files-col-prefs"});
    const auto rootDir = env.root() / "root";
    const auto pictures = rootDir / "pictures";
    const auto vacation = pictures / "vacation";
    const auto work = rootDir / "work";
    const auto notes = work / "notes";
    const auto linkTarget = env.root() / "symlink_target";
    const auto picsLink = rootDir / "pics_link";
    const auto brokenLink = rootDir / "broken_link";
    std::filesystem::create_directories(vacation);
    std::filesystem::create_directories(notes);
    std::filesystem::create_directories(linkTarget);
    {
      std::ofstream out(linkTarget / "symlinked_photo.txt");
      out << "photo";
    }
    std::filesystem::create_directory_symlink(linkTarget, picsLink);
    std::filesystem::create_directory_symlink(rootDir / "missing_target", brokenLink);

    FileManager manager(FileManager::StartupOptions{.explicitPath = rootDir});
    auto& tab = manager.activeTab();
    auto waitLoaded = [&](const std::filesystem::path& expectedPath) {
      for (int i = 0; i < 200 && (tab.session.loading() || tab.session.path() != expectedPath);
           ++i) {
        g_main_context_iteration(nullptr, FALSE);
        g_usleep(1000);
      }
      while (g_main_context_iteration(nullptr, FALSE)) {
      }
    };
    tab.session.enumerate(rootDir);
    waitLoaded(rootDir);

    // Save a Grid View preference for `pictures`; leave `work` with no saved preference (global
    // default List).
    filemanager::TabViewState picturesPref =
        manager.m_viewPreferences.directoryViewForPath(pictures);
    picturesPref.setMode(filemanager::BrowseViewMode::Grid);
    TEST_CHECK(manager.m_settings.saveDirectoryView(
        filemanager::FileManagerSettings::folderViewId(manager.m_settings.preferences(), pictures),
        picturesPref,
        manager.m_settings.loadDirectoryView()
    ));
    TEST_CHECK(manager.m_viewPreferences.hasSavedDirectoryViewMode(pictures));
    TEST_CHECK(!manager.m_viewPreferences.hasSavedDirectoryViewMode(work));
    TEST_CHECK(
        manager.m_viewPreferences.directoryViewForPath(pictures).mode()
        == filemanager::BrowseViewMode::Grid
    );
    TEST_CHECK(
        manager.m_viewPreferences.directoryViewForPath(work).mode()
        == filemanager::BrowseViewMode::List
    );

    StubRenderer renderer;
    Flex root;
    root.setAlign(FlexAlign::Stretch);
    manager.m_workspace.buildSplitWorkspace(root);
    const auto detach =
        nythera::test::makeScopeExit([&] { manager.m_workspace.detachSplitWorkspace(); });
    manager.m_workspace.setPaneAdapterRenderers(&renderer);
    root.setSize(1280.0F, 640.0F);
    root.layout(renderer);
    manager.m_workspace.m_splitContainer->setSize(root.width(), root.height());
    manager.m_workspace.syncSplitLayout(renderer);

    // Enter Column View in rootDir.
    tab.viewState.setMode(filemanager::BrowseViewMode::Column);
    manager.m_workspace.applyPaneViewState(0);
    manager.m_workspace.syncSplitLayout(renderer);

    // 1. Single-click browsing into `pictures` via column selection keeps Column View and preserves
    // saved Grid pref.
    manager.m_viewPreferences.selectColumnEntryNow(0, pictures, vacation);
    waitLoaded(pictures);
    TEST_CHECK(tab.session.path() == pictures);
    TEST_CHECK(tab.viewState.mode() == filemanager::BrowseViewMode::Column);
    TEST_CHECK(
        manager.m_viewPreferences.directoryViewForPath(pictures).mode()
        == filemanager::BrowseViewMode::Grid
    );

    // 2. Return to rootDir in Column View, then double-click / explicitly open `pictures` -> uses
    // saved Grid View.
    manager.m_viewPreferences.selectColumnEntryNow(0, rootDir, pictures);
    waitLoaded(rootDir);
    TEST_CHECK(tab.viewState.mode() == filemanager::BrowseViewMode::Column);
    manager.activatePath(pictures);
    waitLoaded(pictures);
    TEST_CHECK(tab.session.path() == pictures);
    TEST_CHECK(tab.viewState.mode() == filemanager::BrowseViewMode::Grid);

    // 3. Return to rootDir in Column View, then explicitly open `work` (no saved pref) -> stays in
    // Column View.
    manager.m_navigation.navigate(rootDir);
    waitLoaded(rootDir);
    tab.viewState.setMode(filemanager::BrowseViewMode::Column);
    manager.m_workspace.applyPaneViewState(0);
    manager.activatePath(work);
    waitLoaded(work);
    TEST_CHECK(tab.session.path() == work);
    TEST_CHECK(tab.viewState.mode() == filemanager::BrowseViewMode::Column);

    // 4. List View behaviour is preserved: opening `pictures` switches to Grid, opening `work` uses
    // List default.
    tab.viewState.setMode(filemanager::BrowseViewMode::List);
    manager.m_workspace.applyPaneViewState(0);
    manager.m_navigation.navigate(rootDir);
    waitLoaded(rootDir);
    TEST_CHECK(tab.viewState.mode() == filemanager::BrowseViewMode::List);
    manager.activatePath(pictures);
    waitLoaded(pictures);
    TEST_CHECK(tab.viewState.mode() == filemanager::BrowseViewMode::Grid);
    manager.m_navigation.navigate(rootDir);
    waitLoaded(rootDir);
    TEST_CHECK(tab.viewState.mode() == filemanager::BrowseViewMode::List);
    manager.activatePath(work);
    waitLoaded(work);
    TEST_CHECK(tab.viewState.mode() == filemanager::BrowseViewMode::List);

    // 5. Directory symlinks can be browsed in Column View while preserving symlink identity, and
    // broken symlinks do not open a child column.
    manager.m_navigation.navigate(rootDir);
    waitLoaded(rootDir);
    tab.viewState.setMode(filemanager::BrowseViewMode::Column);
    manager.m_workspace.applyPaneViewState(0);
    const auto rootEntries = tab.session.entries();
    const auto linkIt = std::ranges::find(rootEntries, picsLink, &FileEntry::absPath);
    TEST_CHECK(linkIt != rootEntries.end() && linkIt->isDir && linkIt->isSymlink);

    tab.selectSingle(picsLink);
    const auto collectVisibleGrids = [&] {
      std::vector<const VirtualGridView*> result;
      const auto visit = [&](auto& self, const Node& node) -> void {
        if (!node.visible())
          return;
        if (const auto* grid = dynamic_cast<const VirtualGridView*>(&node))
          result.push_back(grid);
        for (const auto& child : node.children())
          self(self, *child);
      };
      visit(visit, *manager.m_workspace.m_paneSlots[0].container);
      return result;
    };
    const auto containsEntry = [](const VirtualGridView& grid, std::string_view prefix) {
      bool found = false;
      grid.visitVisibleTiles([&](Node& tile, std::size_t) {
        const auto visit = [&](auto& self, const Node& current) -> void {
          if (const auto* label = dynamic_cast<const Label*>(&current);
              label != nullptr && label->text().starts_with(prefix))
            found = true;
          for (const auto& child : current.children())
            self(self, *child);
        };
        visit(visit, tile);
      });
      return found;
    };
    bool sawSymlinkChild = false;
    for (int attempt = 0; attempt < 200 && !sawSymlinkChild; ++attempt) {
      manager.m_workspace.syncSplitLayout(renderer);
      for (const auto* grid : collectVisibleGrids()) {
        if (grid != manager.m_workspace.m_paneSlots[0].grid
            && containsEntry(*grid, "symlinked_photo"))
          sawSymlinkChild = true;
      }
      if (!sawSymlinkChild) {
        while (g_main_context_iteration(nullptr, FALSE)) {
        }
        g_usleep(1000);
      }
    }
    TEST_CHECK(sawSymlinkChild);

    manager.m_viewPreferences.selectColumnEntryNow(0, picsLink, picsLink / "symlinked_photo.txt");
    waitLoaded(picsLink);
    TEST_CHECK(tab.session.path() == picsLink);
    TEST_CHECK(tab.viewState.mode() == filemanager::BrowseViewMode::Column);

    manager.m_viewPreferences.selectColumnEntryNow(0, rootDir, brokenLink);
    waitLoaded(rootDir);
    manager.m_workspace.syncSplitLayout(renderer);
    TEST_CHECK(collectVisibleGrids().size() == 1 || [&] {
      // Only ancestor grids + active grid should be visible; no child preview grid for brokenLink.
      const auto grids = collectVisibleGrids();
      float activeX = 0.0F;
      float activeY = 0.0F;
      Node::absolutePosition(manager.m_workspace.m_paneSlots[0].grid, activeX, activeY);
      return std::ranges::none_of(grids, [&](const VirtualGridView* grid) {
        float gx = 0.0F;
        float gy = 0.0F;
        Node::absolutePosition(grid, gx, gy);
        return gx > activeX + 1.0F;
      });
    }());
  }
};

namespace {

  using filemanager::FilesRuntimeState;
  using filemanager::SavedSplitNodeData;
  using filemanager::SavedTabLayout;
  using filemanager::SavedTabsState;
  using filemanager::SplitOrientation;
  using filemanager::TabId;
  using filemanager::TabManager;
  using filemanager::TabViewState;

  void testSplitTreeAndTabManager() {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-files-split-tab"});
    const auto dirA = env.root() / "dir-a";
    const auto dirB = env.root() / "dir-b";
    const auto dirC = env.root() / "dir-c";
    std::filesystem::create_directories(dirA);
    std::filesystem::create_directories(dirB);
    std::filesystem::create_directories(dirC);

    TabManager tabs(dirA, TabViewState{}, {});
    TEST_CHECK(tabs.count() == 1);
    TEST_CHECK(tabs.totalPaneCount() == 1);
    const TabId pane1 = tabs.activeTabId();
    TEST_CHECK(!tabs.isSplit(pane1));
    TEST_CHECK(tabs.canSplit(pane1));

    // Split side-by-side duplicates location and focuses the new pane.
    const TabId pane2 = tabs.splitPane(pane1, SplitOrientation::Horizontal, false);
    TEST_CHECK(pane2 != filemanager::kInvalidTabId);
    TEST_CHECK(tabs.count() == 1);
    TEST_CHECK(tabs.totalPaneCount() == 2);
    TEST_CHECK(tabs.isSplit(pane1));
    TEST_CHECK(tabs.activeTabId() == pane2);
    TEST_CHECK(tabs.findTab(pane2)->session.path() == dirA);
    TEST_CHECK(tabs.findTab(pane2)->session.active());
    TEST_CHECK(tabs.findTab(pane1)->session.active());

    // Independent navigation per pane.
    tabs.findTab(pane2)->session.navigateLocation(dirB, false);
    TEST_CHECK(tabs.findTab(pane1)->session.path() == dirA);
    TEST_CHECK(tabs.findTab(pane2)->session.path() == dirB);

    // Split stacked up to 4 panes total.
    const TabId pane3 = tabs.splitPane(pane2, SplitOrientation::Vertical, false);
    TEST_CHECK(pane3 != filemanager::kInvalidTabId);
    TEST_CHECK(tabs.findTab(pane3)->session.path() == dirB);
    const TabId pane4 = tabs.splitPane(pane1, SplitOrientation::Vertical, false);
    TEST_CHECK(pane4 != filemanager::kInvalidTabId);
    TEST_CHECK(tabs.count() == 1);
    TEST_CHECK(tabs.totalPaneCount() == 4);
    TEST_CHECK(!tabs.canSplit(pane1));

    // 5th pane is rejected.
    const TabId pane5 = tabs.splitPane(pane4, SplitOrientation::Horizontal, false);
    TEST_CHECK(pane5 == filemanager::kInvalidTabId);
    TEST_CHECK(tabs.totalPaneCount() == 4);

    // Focus cycling and resize/reset.
    TEST_CHECK(tabs.focusPane(pane1));
    TEST_CHECK(tabs.activeTabId() == pane1);
    TEST_CHECK(tabs.focusRelativePane(1));
    TEST_CHECK(tabs.activeTabId() != pane1);

    auto* logical = tabs.findLogicalTab(pane1);
    TEST_CHECK(logical != nullptr && logical->root && !logical->root->isLeaf());
    const TabId logicalId = logical->id;
    TEST_CHECK(tabs.resizeSplit(logical->root.get(), 0.72F));
    TEST_CHECK(std::abs(logical->root->fraction - 0.72F) < 0.001F);
    TEST_CHECK(tabs.resetSplitFraction(logical->root.get()));
    TEST_CHECK(std::abs(logical->root->fraction - 0.5F) < 0.001F);

    // Duplicate logical tab preserves all 4 panes and tree layout.
    const TabId dupLogical = tabs.duplicateTab(logicalId);
    TEST_CHECK(dupLogical != filemanager::kInvalidTabId);
    TEST_CHECK(tabs.count() == 2);
    TEST_CHECK(tabs.panesInTab(dupLogical).size() == 4);
    TEST_CHECK(tabs.totalPaneCount() == 8);

    // Close individual panes down to 1 -> returns to normal browsing and frees closed panes.
    const auto dupPanes = tabs.panesInTab(dupLogical);
    std::weak_ptr<bool> closed0 = tabs.findTab(dupPanes[0])->alive;
    TEST_CHECK(tabs.closePane(dupPanes[0]));
    TEST_CHECK(closed0.expired());
    TEST_CHECK(tabs.panesInTab(dupLogical).size() == 3);
    TEST_CHECK(tabs.closePane(dupPanes[1]));
    TEST_CHECK(tabs.panesInTab(dupLogical).size() == 2);
    TEST_CHECK(tabs.closePane(dupPanes[2]));
    TEST_CHECK(tabs.panesInTab(dupLogical).size() == 1);
    TEST_CHECK(!tabs.isSplit(dupLogical));
    TEST_CHECK(!tabs.closePane(dupPanes[3]));

    // Close and reopen split logical tab.
    TEST_CHECK(tabs.closeTab(logicalId));
    TEST_CHECK(tabs.count() == 1);
    TEST_CHECK(tabs.canReopenClosedTab());
    const TabId reopened = tabs.reopenClosedTab();
    TEST_CHECK(reopened != filemanager::kInvalidTabId);
    TEST_CHECK(tabs.count() == 2);
    TEST_CHECK(tabs.panesInTab(reopened).size() == 4);
  }

  void testSplitLayoutPersistence() {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-files-split-persist"});
    const auto dirA = env.root() / "a";
    const auto dirB = env.root() / "b";
    std::filesystem::create_directories(dirA);
    std::filesystem::create_directories(dirB);

    FilesRuntimeState state(env.root() / "state.toml");
    SavedTabsState saved;
    saved.paths = {dirA};
    saved.activeIndex = 0;
    saved.layouts = {
        SavedTabLayout{
            .nodes =
                {
                    SavedSplitNodeData{
                        .orientation = SplitOrientation::Vertical,
                        .fraction = 0.65F,
                        .first = 1,
                        .second = 2,
                    },
                    SavedSplitNodeData{.path = dirA},
                    SavedSplitNodeData{.path = dirB},
                },
            .activeLeafIndex = 1,
        },
    };
    TEST_CHECK(state.saveLastWindowTabs(saved));

    const auto loaded = state.loadLastWindowTabs();
    TEST_CHECK(loaded.paths.size() == 1);
    TEST_CHECK(loaded.paths[0] == dirA);
    TEST_CHECK(loaded.layouts.size() == 1);
    TEST_CHECK(loaded.layouts[0].activeLeafIndex == 1);
    TEST_CHECK(loaded.layouts[0].nodes.size() == 3);
    TEST_CHECK(loaded.layouts[0].nodes[0].orientation == SplitOrientation::Vertical);
    TEST_CHECK(std::abs(loaded.layouts[0].nodes[0].fraction - 0.65F) < 0.001F);
    TEST_CHECK(loaded.layouts[0].nodes[1].path == dirA);
    TEST_CHECK(loaded.layouts[0].nodes[2].path == dirB);
  }

} // namespace

int main() {
  testSplitTreeAndTabManager();
  testSplitLayoutPersistence();
  FileManagerTestAccess::runPendingQueryPaneOwnershipTest();
  FileManagerTestAccess::runSplitIntegrationTests();
  FileManagerTestAccess::runPaneAdapterRenderRegressionTest();
  FileManagerTestAccess::runFocusInvarianceAndHeaderRemovalTest();
  FileManagerTestAccess::runFolderColumnsAndNarrowPaneTest();
  FileManagerTestAccess::runDirectionalSplitAndContextMenuTest();
  FileManagerTestAccess::runTabMoveAndPaneCountBadgeTest();
  FileManagerTestAccess::runHoverCloseButtonTest();
  FileManagerTestAccess::runFolderColumnResizeTest();
  FileManagerTestAccess::runColumnViewPreferenceNavigationTest();
  std::println("file_manager_split_test: all checks passed");
  return 0;
}

#include "core/files/directory_scanner.h"
#include "core/files/display_text.h"
#include "core/input/key_modifiers.h"
#include "filemanager/app/file_manager.h"
#include "filemanager/menus/file_view_menu.h"
#include "filemanager/picker/address_bar_preferences.h"
#include "filemanager/transfer/file_transfer_payload.h"
#include "filemanager/ui/byte_size_format.h"
#include "filemanager/views/file_view_items.h"
#include "filemanager/workspace/tab_presentation.h"
#include "render/animation/motion_service.h"
#include "render/core/renderer.h"
#include "render/core/texture_manager.h"
#include "render/scene/glyph_node.h"
#include "render/scene/input_area.h"
#include "render/scene/rect_node.h"
#include "test_isolation.h"
#include "ui/controls/action_reveal.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/glyph.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/standard_toggle.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "wayland/wayland_seat.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <gio/gio.h>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <memory>
#include <optional>
#include <ranges>
#include <source_location>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#include <wayland-client-protocol.h>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace {

  using TempDir = nythera::test::ScopedTempDir;

  void writeFile(const std::filesystem::path& path, std::string_view contents) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    out.flush();
    TEST_CHECK(out.good());
  }

  template <typename Predicate>
  void pumpUntil(
      Predicate&& predicate,
      int timeoutMs = 5000,
      std::source_location caller = std::source_location::current()
  ) {
    bool timedOut = false;
    const guint timer = g_timeout_add(
        static_cast<guint>(timeoutMs),
        [](gpointer data) -> gboolean {
          *static_cast<bool*>(data) = true;
          return G_SOURCE_REMOVE;
        },
        &timedOut
    );
    while (!predicate() && !timedOut)
      g_main_context_iteration(nullptr, TRUE);
    if (!timedOut)
      g_source_remove(timer);
    if (timedOut || !predicate())
      g_printerr("Timed out at %s:%u\n", caller.file_name(), caller.line());
    TEST_CHECK(!timedOut && predicate());
    while (g_main_context_iteration(nullptr, FALSE)) {
    }
  }

  void pumpMs(guint ms) {
    bool elapsed = false;
    g_timeout_add(
        ms,
        [](gpointer data) -> gboolean {
          *static_cast<bool*>(data) = true;
          return G_SOURCE_REMOVE;
        },
        &elapsed
    );
    while (!elapsed)
      g_main_context_iteration(nullptr, TRUE);
    while (g_main_context_iteration(nullptr, FALSE)) {
    }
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
    explicit StubRenderer(bool insetInk = false) : m_insetInk(insetInk) {}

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
          .inkTop = m_insetInk ? -2.0F : 0.0F,
          .inkBottom = m_insetInk
              ? (text.find_first_of("gjpqy") == std::string_view::npos ? 0.0F : 3.0F)
              : fontSize,
          .inkLeft = m_insetInk ? 1.0F : 0.0F,
          .inkRight = m_insetInk ? w - 2.0F : w,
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
          .left = m_insetInk ? 5.0F : 0.0F,
          .right = m_insetInk ? fontSize - 6.0F : fontSize,
          .top = m_insetInk ? -7.0F : 0.0F,
          .bottom = m_insetInk ? 2.0F : fontSize,
          .capHeight = fontSize,
      };
    }
    TextureManager& textureManager() override { return m_textures; }
    float renderScale() const noexcept override { return 1.0F; }

  private:
    bool m_insetInk;
    StubTextures m_textures;
  };

  const RectNode* backgroundRect(const Node* node) {
    if (node == nullptr)
      return nullptr;
    for (const auto& child : node->children()) {
      if (const auto* rect = dynamic_cast<const RectNode*>(child.get()))
        return rect;
    }
    return nullptr;
  }

  void
  dispatchClick(InputDispatcher& dispatcher, const Node* node, std::uint32_t button = BTN_LEFT) {
    float x = 0.0F;
    float y = 0.0F;
    Node::absolutePosition(node, x, y);
    const float cx = x + node->width() * 0.5F;
    const float cy = y + node->height() * 0.5F;
    dispatcher.pointerMotion(cx, cy, 1);
    dispatcher.pointerButton(cx, cy, button, true, 2, 10, false);
    dispatcher.pointerButton(cx, cy, button, false, 3, 20, false);
  }

} // namespace

class FileOperationManagerTestAccess {
public:
  static void useIsolatedWastebinBackend(FileOperationManager& operations) {
    operations.m_wastebinBackend.enumerateTopLevel =
        [](GCancellable*, std::vector<std::string>&, std::string&) { return true; };
    operations.m_wastebinBackend.originalPath =
        [](const std::string&, GCancellable*, std::string&, std::string& error) {
          error = "Fixture item does not exist.";
          return false;
        };
  }
};

class FileManagerTestAccess {
public:
  struct TabScene {
    StubRenderer renderer;
    std::unique_ptr<Flex> root;
    Flex* navRow = nullptr;
    Node* tabBarNode = nullptr;
    Flex* bottomPane = nullptr;

    TabScene(FileManager& manager, float width, float height, float padding = 0.0F) {
      root = std::make_unique<Flex>();
      root->setDirection(FlexDirection::Vertical);
      root->setAlign(FlexAlign::Stretch);
      root->setGap(0.0F);
      root->setPadding(padding);

      auto nav = std::make_unique<Flex>();
      nav->setMinHeight(32.0F);
      nav->setMaxHeight(32.0F);
      navRow = static_cast<Flex*>(root->addChild(std::move(nav)));

      tabBarNode = root->addChild(manager.m_tabBar.buildUi());

      auto bottom = std::make_unique<Flex>();
      bottom->setFlexGrow(1.0F);
      bottomPane = static_cast<Flex*>(root->addChild(std::move(bottom)));

      manager.m_dispatcher.setSceneRoot(root.get());
      relayout(manager, width, height);
    }

    void relayout(FileManager& manager, float width, float height) {
      (void)manager.m_tabBar.rebuildIfDirty();
      root->setSize(width, height);
      root->layout(renderer);
      manager.m_tabBar.syncLayout(renderer);
    }
  };

  struct SessionGridAdapter final : public VirtualGridAdapter {
    FileManager& manager;
    explicit SessionGridAdapter(FileManager& owner) : manager(owner) {}
    [[nodiscard]] std::size_t itemCount() const override {
      return manager.activeSession().entries().size();
    }
    [[nodiscard]] std::optional<bool> selectedState(std::size_t index) const override {
      const auto& tab = manager.activeTab();
      if (index >= tab.session.entries().size())
        return false;
      return tab.m_selectedPaths.contains(tab.session.entries()[index].absPath.string());
    }
    [[nodiscard]] std::unique_ptr<Node> createTile() override { return std::make_unique<Box>(); }
    void bindTile(Node&, std::size_t, bool, bool) override {}
  };

  struct GridHarness {
    StubRenderer renderer;
    SessionGridAdapter adapter;
    VirtualGridView grid;
    FileManager& manager;
    bool attached = false;

    explicit GridHarness(FileManager& owner, float width = 800.0F, float height = 400.0F)
        : adapter(owner), manager(owner) {
      grid.setAdapter(&adapter);
      grid.setColumns(manager.m_workspace.activeListHeader().gridMode() ? 0 : 1);
      grid.setMinCellWidth(160.0F);
      grid.setCellHeight(30.0F);
      grid.bindScrollState(&manager.activeTab().scrollState);
      grid.setSize(width, height);
      grid.layout(renderer);
      manager.m_workspace.m_paneSlots[0].grid = &grid;
      manager.m_workspace.activeListHeader().attachGrid(&grid);
      attached = true;
    }
    void layout() {
      grid.setSize(grid.width(), grid.height());
      grid.layout(renderer);
    }
    void detach() {
      if (!attached)
        return;
      manager.m_workspace.activeListHeader().attachGrid(nullptr);
      manager.m_workspace.m_paneSlots[0].grid = nullptr;
      grid.bindScrollState(nullptr);
      grid.setAdapter(nullptr);
      attached = false;
    }
    ~GridHarness() { detach(); }
  };

  static void testFilledSelectionContrast(const std::filesystem::path& root) {
    const Palette saved = palette;
    const auto restore = nythera::test::makeScopeExit([&] { setPalette(saved); });
    Palette red = saved;
    red.primary = hex("#CC3344");
    red.onPrimary = red.primary;
    red.onPrimaryContainer = red.primary;
    red.onHover = hex("#AABBCC");
    setPalette(red);

    StubRenderer renderer;
    const FileEntry entry{.name = "Selection", .absPath = root / "Selection"};
    const auto findName = [&](auto&& self, const Node& node) -> const Label* {
      if (const auto* label = dynamic_cast<const Label*>(&node);
          label && label->text() == entry.name)
        return label;
      for (const auto& child : node.children()) {
        if (const auto* match = self(self, *child))
          return match;
      }
      return nullptr;
    };

    const auto white = resolveColorSpec(filemanager::kFilledPrimarySelectionText);
    for (const bool grid : {false, true}) {
      auto item = filemanager::makeFileViewItem(grid, 1.0F, nullptr);
      if (grid) {
        auto& tile = static_cast<FileEntryTile&>(*item);
        tile.setAllowThumbnailsAndMetadata(false);
        tile.bind(renderer, entry, 0, 140.0F, 100.0F, true, true, false);
        TEST_CHECK(findName(findName, tile) && findName(findName, tile)->color() == white);
        tile.setVisualState(false, true, false);
        TEST_CHECK(findName(findName, tile)->color() == red.onHover);
      } else {
        auto& row = static_cast<FileEntryRow&>(*item);
        row.setAllowThumbnailsAndMetadata(false);
        row.bind(renderer, entry, 0, 180.0F, true, true, false);
        TEST_CHECK(findName(findName, row) && findName(findName, row)->color() == white);
        row.setVisualState(false, true, false);
        TEST_CHECK(findName(findName, row)->color() == red.onHover);
      }
    }

    Button toggle;
    toggle.setText("Selection");
    toggle.setVariant(ButtonVariant::Ghost);
    toggle.setSelectedForeground(filemanager::kFilledPrimarySelectionText);
    toggle.setSelected(true);
    TEST_CHECK(toggle.label()->color() == white);
    auto transparent = Button::defaultPalette(ButtonVariant::Ghost);
    transparent.selected = Button::ButtonStateColors{
        .bg = clearColorSpec(),
        .border = clearColorSpec(),
        .label = colorSpecFromRole(ColorRole::Primary)
    };
    toggle.setCustomPalette(transparent);
    TEST_CHECK(toggle.label()->color() == red.primary);

    filemanager::AddressBar bar;
    bar.setCrumbs({{entry.name, filemanager::BrowserLocation(entry.absPath), {}}});
    bar.setStyle(filemanager::AddressBarStyle::ChevronSegments);
    bar.arrange(renderer, {0.0F, 0.0F, 250.0F, 36.0F});
    const Label* name = findName(findName, bar);
    TEST_CHECK(name && name->color() == white);
    bar.setStyle(filemanager::AddressBarStyle::Precision);
    bar.arrange(renderer, {0.0F, 0.0F, 250.0F, 36.0F});
    TEST_CHECK(name->color() == red.primary);
  }

  static void testPickerAddressBarPreferences(const std::filesystem::path& root) {
    using namespace filemanager;
    const auto configDir = root / "picker-settings";
    std::filesystem::create_directory(configDir);
    ConfigService inherited(ConfigService::SettingsAccess::InheritanceOnly);
    FileManagerSettings filesSettings(inherited, configDir);
    FileManagerSettings pickerSettings(inherited, configDir);
    AddressBar bar;
    unsigned closedMenus = 0;
    AddressBarMenuController menu({.closePopup = [&] { ++closedMenus; }});
    bool editing = false;
    const auto sync = [&] {
      picker::syncAddressBarPreferences(bar, menu, pickerSettings, editing);
    };
    pickerSettings.setReloadCallback([&](const auto&) { sync(); });
    sync();
    TEST_CHECK(bar.style() == AddressBarStyle::Precision && !bar.showingPath());
    TEST_CHECK(closedMenus == 0);

    // Dispatch the picker monitor as the service loop would after the separate Files settings
    // write.
    const auto awaitPreference = [&](auto updated) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
      while (!updated() && std::chrono::steady_clock::now() < deadline) {
        std::vector<pollfd> fds;
        const auto start = pickerSettings.addPollFds(fds);
        TEST_CHECK(fds.size() == 1);
        const int ready = ::poll(fds.data(), fds.size(), 50);
        TEST_CHECK(ready >= 0);
        if (ready > 0)
          pickerSettings.dispatch(fds, start);
      }
      TEST_CHECK(updated());
    };

    TEST_CHECK(filesSettings.setAddressBarStyle(AddressBarStyle::ChevronSegments));
    awaitPreference([&] { return bar.style() == AddressBarStyle::ChevronSegments; });
    TEST_CHECK(!bar.showingPath() && closedMenus == 1);

    editing = true;
    sync();
    bar.editor().setValue("/unfinished path");
    TEST_CHECK(bar.showingPath() && closedMenus == 2);
    TEST_CHECK(filesSettings.setAddressBarStyle(AddressBarStyle::Pathline));
    awaitPreference([&] { return bar.style() == AddressBarStyle::Pathline; });
    TEST_CHECK(bar.showingPath() && bar.editor().value() == "/unfinished path");

    TEST_CHECK(filesSettings.setAddressBarMode(AddressBarMode::FullPath));
    awaitPreference([&] { return pickerSettings.addressBarMode() == AddressBarMode::FullPath; });
    editing = false;
    sync();
    TEST_CHECK(bar.showingPath() && closedMenus == 3);
    TEST_CHECK(filesSettings.setAddressBarMode(AddressBarMode::Breadcrumbs));
    awaitPreference([&] { return !bar.showingPath(); });
    TEST_CHECK(bar.style() == AddressBarStyle::Pathline && closedMenus == 4);

    TEST_CHECK(filesSettings.setAddressBarStyle(AddressBarStyle::Precision));
    awaitPreference([&] { return bar.style() == AddressBarStyle::Precision; });
    TEST_CHECK(!bar.showingPath() && closedMenus == 5);
  }

  static void testPrecisionAddressBar(const std::filesystem::path& root) {
    const auto parent = root / "address-bar";
    const auto current = parent / (std::string(95, 'a') + 'g');
    std::filesystem::create_directories(current);
    std::filesystem::create_directories(parent / "sibling");
    std::filesystem::create_directories(parent / ".hidden");
    writeFile(parent / "regular-file", "not a directory");

    filemanager::DirectorySession session(current, {});
    const auto before = session.location();
    const auto crumbs = filemanager::addressBarCrumbs(session);
    TEST_CHECK(crumbs.front().iconOnly && crumbs.front().glyph == "folder-root");
    TEST_CHECK(crumbs.back().target == before && !crumbs.back().listChildren);
    const auto parentIndex = crumbs.size() - 2;
    TEST_CHECK(crumbs[parentIndex].listChildren);

    StubRenderer renderer(true);
    unsigned edits = 0;
    std::optional<filemanager::BrowserLocation> navigated;
    std::optional<std::size_t> menuIndex;
    std::optional<std::uint32_t> menuSerial;
    unsigned menus = 0;
    filemanager::AddressBar bar({
        .navigate = [&](const auto& target) { navigated = target; },
        .edit =
            [&] {
              ++edits;
              bar.showPath(true);
            },
        .openMenu =
            [&](auto index, auto serial) {
              ++menus;
              menuIndex = index;
              menuSerial = serial;
            },
    });
    bar.setCrumbs(crumbs);
    bar.arrange(renderer, {0.0F, 0.0F, 1500.0F, 36.0F});
    TEST_CHECK(!bar.menuTrigger(crumbs.size() - 1));
    TEST_CHECK(bar.menuTrigger(parentIndex));
    TEST_CHECK(!bar.menuTrigger(std::nullopt));

    // Check the gaps between drawn edges and the shared baseline for names with and without
    // descenders.
    const float textBaseline =
        18.0F + renderer.measureFont(Style::fontSizeBody, {}).capHeight * 0.5F;
    float previousRight = 0.0F;
    for (const auto& child : bar.children()) {
      const auto* button = dynamic_cast<const Button*>(child.get());
      if (!button || !button->visible())
        continue;
      float x = 0.0F, y = 0.0F;
      TextMetrics ink;
      if (const auto* glyph = button->glyph()) {
        const auto* drawing = static_cast<const GlyphNode*>(glyph->children().front().get());
        Node::absolutePosition(drawing, x, y);
        ink = renderer.measureGlyph(drawing->codepoint(), drawing->fontSize());
        ink.inkLeft = ink.left;
        ink.inkRight = ink.right;
        TEST_CHECK(std::abs(y + (ink.top + ink.bottom) * 0.5F - 18.0F) < 0.01F);
      } else {
        const auto* label = button->label();
        const ColorRole role =
            label->text() == crumbs.back().label ? ColorRole::Primary : ColorRole::OnSurface;
        TEST_CHECK(label->color() == colorForRole(role));
        Node::absolutePosition(label, x, y);
        x += label->textOriginX();
        y += label->baselineOffset();
        TEST_CHECK(std::abs(y - textBaseline) < 0.01F);
        ink = renderer.measureText(
            label->text(),
            label->fontSize(),
            label->font(),
            label->textWrapWidth(),
            1,
            label->textAlign(),
            label->ellipsize(),
            false
        );
      }
      if (previousRight > 0.0F)
        TEST_CHECK(std::abs(x + ink.inkLeft - previousRight - 8.0F) < 0.01F);
      previousRight = x + ink.inkRight;
    }

    InputDispatcher dispatcher;
    dispatcher.setSceneRoot(&bar);
    auto click = [&](float x, float y) {
      dispatcher.pointerEnter(x, y, 1);
      dispatcher.pointerButton(x, y, BTN_LEFT, true, 2, 100, false);
      dispatcher.pointerButton(x, y, BTN_LEFT, false, 3, 110, false);
    };
    const auto* chevron = bar.menuTrigger(parentIndex);
    click(chevron->x() + chevron->width() * 0.5F, 16.0F);
    TEST_CHECK(
        menus == 1 && menuIndex == parentIndex && menuSerial == 2U && edits == 0 && !navigated
    );
    dispatcher.setFocus(chevron->inputArea());
    dispatcher.keyEvent(XKB_KEY_space, ' ', 0, true, false);
    TEST_CHECK(menus == 2 && menuIndex == parentIndex && !menuSerial);
    const auto* hit = chevron->inputArea();
    click(chevron->x() + hit->x() + hit->width() + 0.5F, 18.0F);
    TEST_CHECK(edits == 1 && bar.editor().visible());
    bar.showPath(false);

    bar.arrange(renderer, {0.0F, 0.0F, 105.0F, 36.0F});
    TEST_CHECK(bar.hiddenAncestors() == crumbs.size() - 1);
    const auto* overflow = bar.menuTrigger(std::nullopt);
    TEST_CHECK(overflow && !bar.menuTrigger(parentIndex));
    click(overflow->x() + 6.0F, 16.0F);
    TEST_CHECK(menus == 3 && !menuIndex);
    click(80.0F, 18.0F);
    TEST_CHECK(navigated == before && edits == 1);
    click(1.0F, 1.0F);
    TEST_CHECK(edits == 2 && bar.editor().visible());
    bar.arrange(renderer, {0.0F, 0.0F, 105.0F, 36.0F});
    TEST_CHECK(!bar.menuTrigger(std::nullopt));
    // Style changes share the same controls and callbacks. A gap between two
    // chevron silhouettes still belongs to the rectangular edit target.
    bar.setStyle(filemanager::AddressBarStyle::ChevronSegments);
    bar.showPath(false);
    bar.arrange(renderer, {0.0F, 0.0F, 1500.0F, 36.0F});
    TEST_CHECK(!bar.hasBackgroundFill() && !bar.editor().visible());
    TEST_CHECK(!bar.menuTrigger(crumbs.size() - 1));
    TEST_CHECK(!bar.menuTrigger(std::nullopt));
    const auto* tip = bar.menuTrigger(0);
    TEST_CHECK(tip);
    const float tipRight = tip->x() + tip->inputArea()->x() + tip->inputArea()->width();
    const float tipLeft = tip->x() + tip->inputArea()->x();
    click(tipLeft - 10.0F, 18.0F);
    TEST_CHECK(navigated == crumbs.front().target);
    click((tipLeft + tipRight) * 0.5F, 18.0F);
    TEST_CHECK(menus == 4 && menuIndex == 0 && edits == 2);
    dispatcher.setFocus(tip->inputArea());
    dispatcher.keyEvent(XKB_KEY_space, ' ', 0, true, false);
    TEST_CHECK(menus == 5 && menuIndex == 0 && !menuSerial);
    click(tipRight + 2.0F, 18.0F);
    TEST_CHECK(edits == 3 && bar.editor().visible() && bar.hasBackgroundFill());

    bar.showPath(false);
    bar.arrange(renderer, {0.0F, 0.0F, 1500.0F, 36.0F});
    // Near the top the gap is shifted left from the tip by the taper.
    click(tipRight - 7.0F, 4.0F);
    TEST_CHECK(edits == 4 && bar.editor().visible());

    bar.showPath(false);
    bar.arrange(renderer, {0.0F, 0.0F, 105.0F, 36.0F});
    TEST_CHECK(bar.hiddenAncestors() == crumbs.size() - 1);
    overflow = bar.menuTrigger(std::nullopt);
    TEST_CHECK(overflow);
    const auto* overflowHit = overflow->inputArea();
    click(overflow->x() + overflowHit->x() + 10.0F, 18.0F);
    TEST_CHECK(menus == 6 && !menuIndex);

    bar.setStyle(filemanager::AddressBarStyle::Pathline);
    bar.arrange(renderer, {0.0F, 0.0F, 1500.0F, 36.0F});
    TEST_CHECK(!bar.hasBackgroundFill() && !bar.editor().visible() && bar.height() == 36.0F);
    const auto decoration = std::ranges::find_if(bar.children(), [](const auto& child) {
      return child->visible()
          && !child->hitTestVisible()
          && !child->children().empty()
          && dynamic_cast<const Box*>(child->children().front().get());
    });
    TEST_CHECK(decoration != bar.children().end());
    const auto& pathline = **decoration;
    const auto& shapes = pathline.children();
    TEST_CHECK(shapes.size() == crumbs.size() + 1);
    const auto& rail = static_cast<const Box&>(*shapes.front());
    const auto& ancestorMarker = static_cast<const Box&>(*shapes[1]);
    const auto& currentMarker = static_cast<const Box&>(*shapes.back());
    TEST_CHECK(
        rail.height() == 1.0F && rail.style().fill == colorForRole(ColorRole::OutlineVariant)
    );
    TEST_CHECK(ancestorMarker.style().fill == colorForRole(ColorRole::OnSurfaceVariant));
    TEST_CHECK(currentMarker.style().fill == colorForRole(ColorRole::Primary));
    TEST_CHECK(
        currentMarker.width() == currentMarker.height()
        && currentMarker.width() == 2.0F * currentMarker.style().radius.tl
    );
    const float markerX = currentMarker.x() + currentMarker.width() * 0.5F;
    const float markerY = currentMarker.y() + currentMarker.height() * 0.5F;
    const Label* currentLabel = nullptr;
    for (const auto& child : bar.children()) {
      const auto* button = dynamic_cast<const Button*>(child.get());
      if (button && button->label() && button->label()->text() == crumbs.back().label)
        currentLabel = button->label();
    }
    TEST_CHECK(currentLabel && currentLabel->color() == colorForRole(ColorRole::Primary));
    const auto labelInk = renderer.measureText(
        currentLabel->text(),
        currentLabel->fontSize(),
        currentLabel->font(),
        currentLabel->textWrapWidth(),
        1,
        currentLabel->textAlign(),
        currentLabel->ellipsize(),
        false
    );
    float labelX = 0.0F;
    float labelY = 0.0F;
    Node::absolutePosition(currentLabel, labelX, labelY);
    const float inkCenter =
        labelX + currentLabel->textOriginX() + (labelInk.inkLeft + labelInk.inkRight) * 0.5F;
    TEST_CHECK(std::abs(markerX - inkCenter) < 0.01F);
    TEST_CHECK(std::abs(labelY + currentLabel->baselineOffset() - (textBaseline - 6.0F)) < 0.01F);
    TEST_CHECK(std::abs(markerY - (rail.y() + rail.height() * 0.5F)) < 0.01F);
    TEST_CHECK(labelY + currentLabel->baselineOffset() + labelInk.inkBottom < currentMarker.y());
    chevron = bar.menuTrigger(parentIndex);
    TEST_CHECK(chevron && !bar.menuTrigger(crumbs.size() - 1));
    click(chevron->x() + chevron->width() * 0.5F, 14.0F);
    TEST_CHECK(menus == 7 && menuIndex == parentIndex);
    navigated.reset();
    click(markerX, 14.0F);
    TEST_CHECK(navigated == before && edits == 4);
    navigated.reset();
    click(markerX, markerY);
    TEST_CHECK(navigated == before && edits == 4);
    click(ancestorMarker.x() + ancestorMarker.width() * 0.5F, markerY);
    TEST_CHECK(navigated == crumbs.front().target && edits == 4);
    click(markerX + currentMarker.width() * 0.5F + 1.0F, markerY);
    TEST_CHECK(navigated == before && edits == 4);
    click(markerX + 9.0F, markerY);
    TEST_CHECK(
        edits == 5 && bar.editor().visible() && bar.hasBackgroundFill() && !pathline.visible()
    );

    bar.showPath(false);
    bar.arrange(renderer, {0.0F, 0.0F, 105.0F, 36.0F});
    TEST_CHECK(bar.hiddenAncestors() == crumbs.size() - 1);
    TEST_CHECK(
        std::ranges::count_if(shapes, [](const auto& shape) { return shape->visible(); }) == 2
    );
    overflow = bar.menuTrigger(std::nullopt);
    TEST_CHECK(overflow);
    click(overflow->x() + 6.0F, 14.0F);
    TEST_CHECK(menus == 8 && !menuIndex);

    bar.setStyle(filemanager::AddressBarStyle::Precision);
    bar.arrange(renderer, {0.0F, 0.0F, 1500.0F, 36.0F});
    TEST_CHECK(bar.hasBackgroundFill() && !bar.editor().visible());
    TEST_CHECK(!pathline.visible() && currentLabel->color() == colorForRole(ColorRole::Primary));
    TEST_CHECK(!bar.menuTrigger(std::nullopt));
    dispatcher.setSceneRoot(nullptr);

    bool complete = false;
    auto cancel = session.listChildDirectories(parent, [&](auto children, bool ok) {
      TEST_CHECK(ok && children.size() == 2);
      TEST_CHECK(std::ranges::any_of(children, [&](const auto& child) {
        return child.target.path == current;
      }));
      TEST_CHECK(std::ranges::any_of(children, [&](const auto& child) {
        return child.target.path == parent / "sibling";
      }));
      complete = true;
    });
    pumpUntil([&] { return complete; });
    TEST_CHECK(session.location() == before && session.backHistory().empty());
    TEST_CHECK(!session.canListChildDirectories(std::filesystem::path("network:/")));
    TEST_CHECK(!session.canListChildDirectories(std::filesystem::path("recent:/")));
    TEST_CHECK(!session.canListChildDirectories(std::filesystem::path("trash:/")));
    bool cancelledCallback = false;
    cancel =
        session.listChildDirectories(parent, [&](const auto&, bool) { cancelledCallback = true; });
    TEST_CHECK(cancel);
    cancel();
    pumpMs(50);
    TEST_CHECK(!cancelledCallback && session.location() == before);

    const std::filesystem::path server = "smb://fixture.local/";
    const std::filesystem::path share = "smb://fixture.local/folder";
    filemanager::DirectorySession remote(
        current,
        {.browseSmbServer = [&](const auto& uri, auto*, const auto& reply) {
          TEST_CHECK(uri == server.native());
          reply({FileEntry{.name = "Shared Folder", .absPath = share, .isDir = true}}, {});
        }}
    );
    bool listedShare = false;
    auto cancelShare = remote.listChildDirectories(server, [&](auto children, bool ok) {
      TEST_CHECK(ok && children.size() == 1 && children.front().target.path == share);
      listedShare = true;
    });
    TEST_CHECK(listedShare && !cancelShare && remote.location() == before);
  }

  static void testAddressBarTrailReveal(const std::filesystem::path& root) {
    using filemanager::AddressBarCrumb;
    using filemanager::AddressBarStyle;
    const std::vector<AddressBarCrumb> parent{{"parent", root, {}}, {"work", root / "work", {}}};
    auto deeper = parent;
    deeper[1].listChildren = true;
    deeper.push_back({"one", root / "work/one", {}, false, true});
    deeper.push_back({"two", root / "work/one/two", {}});
    const std::vector<AddressBarCrumb> otherBranch{
        {"parent", root, {}, false, true},
        {"other", root / "other", {}}
    };

    auto& motion = MotionService::instance();
    const auto restore =
        nythera::test::makeScopeExit([&motion, enabled = motion.enabled(), speed = motion.speed()] {
          motion.setEnabled(enabled);
          motion.setSpeed(speed);
        });
    motion.setEnabled(true);
    motion.setSpeed(0.5F);
    StubRenderer renderer(true);

    for (const auto style :
         {AddressBarStyle::ChevronSegments,
          AddressBarStyle::Pathline,
          AddressBarStyle::Precision}) {
      AnimationManager animations;
      filemanager::AddressBar bar({.openMenu = [](auto, auto) {}});
      bar.setStyle(style);
      bar.setAnimationManager(&animations);
      const auto arrange = [&] { bar.arrange(renderer, {0.0F, 0.0F, 700.0F, 36.0F}); };
      const auto findControl = [&](std::string_view name) -> const Button* {
        for (const auto& child : bar.children()) {
          if (const auto* button = dynamic_cast<const Button*>(child.get());
              button && button->label() && button->label()->text() == name)
            return button;
        }
        return nullptr;
      };
      const auto reveal = [&] -> const ActionReveal* {
        for (const auto& child : bar.children()) {
          if (const auto* action = dynamic_cast<const ActionReveal*>(child.get()))
            return action;
        }
        return nullptr;
      };

      bar.setCrumbs(parent);
      arrange();
      const auto* retained = findControl("work");
      TEST_CHECK(retained);
      const float retainedX = retained->x();
      bar.setCrumbs(deeper);
      arrange();
      if (style == AddressBarStyle::Precision) {
        TEST_CHECK(!reveal() && findControl("two"));
        continue;
      }
      TEST_CHECK(reveal() && !reveal()->visible() && !bar.menuTrigger(2));

      const auto tickUntil = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
          pumpMs(8);
          animations.tick(0.0F);
        }
        TEST_CHECK(done());
      };
      const auto checkIntermediate = [&](bool opening) {
        const auto* active = reveal();
        TEST_CHECK(active && active->progress() == (opening ? 0.0F : 1.0F));
        tickUntil([&] {
          return opening ? active->progress() >= 0.2F : active->progress() <= 0.8F;
        });
        arrange();
        TEST_CHECK(reveal() == active && active->progress() > 0.0F && active->progress() < 1.0F);
        const auto& viewport = *active->children().front();
        const auto& content = *viewport.children().front();
        TEST_CHECK(
            viewport.clipChildren()
            && !active->hitTestVisible()
            && active->excludeSubtreeFromTabOrder()
        );
        TEST_CHECK(std::abs(viewport.width() - content.width() * active->progress()) < 0.01F);
        TEST_CHECK(findControl("work") == retained && std::abs(retained->x() - retainedX) < 0.01F);
        std::vector<std::string_view> labels;
        for (const auto& child : content.children()) {
          if (const auto* button = dynamic_cast<const Button*>(child.get());
              button && button->label())
            labels.push_back(button->label()->text());
        }
        TEST_CHECK(labels.size() == 2 && labels[0] == "one" && labels[1] == "two");
        if (style == AddressBarStyle::Pathline) {
          const auto& decorations = content.children().front()->children();
          TEST_CHECK(decorations.size() == 3); // The rail and the two moving markers.
          TEST_CHECK(decorations.front()->x() == 0.0F && decorations.front()->height() == 1.0F);
        }
      };
      const auto settle = [&] {
        tickUntil([&] { return !animations.hasActive(); });
        arrange();
        TEST_CHECK(!reveal());
      };
      checkIntermediate(true);
      settle();
      TEST_CHECK(findControl("two") && bar.menuTrigger(2));
      bar.setCrumbs(parent);
      arrange();
      TEST_CHECK(bar.crumbs() == parent && !bar.menuTrigger(1) && !bar.menuTrigger(2));
      checkIntermediate(false);
      settle();
      TEST_CHECK(findControl("work") == retained && !findControl("one") && !findControl("two"));

      // Switching presentation during a reveal settles the trail and restores the normal controls.
      bar.setCrumbs(deeper);
      arrange();
      TEST_CHECK(reveal());
      bar.setStyle(AddressBarStyle::Precision);
      arrange();
      TEST_CHECK(!reveal() && findControl("two") && bar.menuTrigger(2));

      bar.setStyle(style);
      arrange();
      bar.setCrumbs(otherBranch);
      arrange();
      TEST_CHECK(!reveal() && findControl("other") && !findControl("two"));
    }
  }

  static void testAddressBarMenuController(const std::filesystem::path& root) {
    using filemanager::AddressBarMenuController;
    using filemanager::BrowserLocation;
    using filemanager::DirectorySession;
    const BrowserLocation parent{root / "parent"};
    const BrowserLocation current{parent.path / "current"};
    const BrowserLocation sibling{parent.path / "sibling"};
    StubRenderer renderer;
    filemanager::AddressBar bar;
    bar.setCrumbs(
        {{.label = "parent", .target = parent, .listChildren = true},
         {.label = "current", .target = current}}
    );
    bar.arrange(renderer, {0.0F, 0.0F, 500.0F, 36.0F});
    TEST_CHECK(bar.menuTrigger(0) != nullptr);

    AddressBarMenuController::Context context{1, current, 42, true};
    DirectorySession::ChildDirectoryResult reply;
    std::function<void(int)> activate;
    std::optional<BrowserLocation> destination;
    int listings = 0;
    int cancellations = 0;
    int popups = 0;
    bool synchronous = false;
    bool keyboardPopup = false;
    {
      AddressBarMenuController controller({
          .currentContext = [&] { return context; },
          .listChildren =
              [&](const BrowserLocation& target, DirectorySession::ChildDirectoryResult complete) {
                TEST_CHECK(target == parent);
                ++listings;
                reply = std::move(complete);
                if (synchronous)
                  reply({{"Sibling", sibling}, {"Current", current}}, true);
                return std::function<void()>{[&] { ++cancellations; }};
              },
          .showPopup =
              [&](auto rows,
                  const Node& trigger,
                  std::uint32_t serial,
                  bool keyboard,
                  auto onActivate) {
                TEST_CHECK(&trigger == bar.menuTrigger(0));
                TEST_CHECK(serial == context.inputSerial);
                TEST_CHECK(
                    rows.size() == 2 && rows[0].label == "Current" && rows[1].label == "Sibling"
                );
                ++popups;
                keyboardPopup = keyboard;
                activate = std::move(onActivate);
              },
          .closePopup = [] {},
          .navigate =
              [&](const DirectorySession::ChildDirectory& child, bool smbShare) {
                TEST_CHECK(!smbShare);
                destination = child.target;
              },
      });

      controller.open(bar, 0, context.inputSerial);
      TEST_CHECK(listings == 1 && popups == 0 && !destination);
      const auto firstReply = reply;
      controller.open(bar, 0, context.inputSerial);
      TEST_CHECK(listings == 2 && cancellations == 1);
      firstReply({{"Sibling", sibling}}, true);
      TEST_CHECK(popups == 0);
      reply({{"Sibling", sibling}, {"Current", current}}, true);
      TEST_CHECK(popups == 1 && !keyboardPopup && !destination);
      activate(1);
      TEST_CHECK(destination == sibling);

      destination.reset();
      const auto firstActivation = activate;
      controller.close();
      firstActivation(1);
      TEST_CHECK(!destination);

      controller.open(bar, 0, context.inputSerial);
      controller.cancelListing();
      reply({{"Sibling", sibling}}, true);
      TEST_CHECK(cancellations == 2 && popups == 1);

      controller.open(bar, 0, context.inputSerial);
      ++context.inputSerial;
      reply({{"Sibling", sibling}}, true);
      TEST_CHECK(popups == 1);

      controller.open(bar, 0, context.inputSerial);
      ++context.tab;
      reply({{"Sibling", sibling}}, true);
      TEST_CHECK(popups == 1);

      synchronous = true;
      controller.open(bar, 0, std::nullopt);
      TEST_CHECK(popups == 2 && keyboardPopup);
      controller.cancelListing();
      TEST_CHECK(cancellations == 2);
      // A displayed menu cannot navigate a different pane at the same location.
      ++context.tab;
      activate(1);
      TEST_CHECK(!destination);
      --context.tab;
      context.location = sibling;
      activate(1);
      TEST_CHECK(!destination);

      // Returning to the same context does not revive an action from a superseded menu.
      context.location = current;
      const auto staleActivation = activate;
      synchronous = false;
      controller.open(bar, 0, context.inputSerial);
      staleActivation(1);
      TEST_CHECK(!destination);
    }
    TEST_CHECK(cancellations == 3);
    reply({{"Sibling", sibling}}, true);
    TEST_CHECK(popups == 2 && !destination);
  }

  static void testTransferReportActions(const std::filesystem::path& root) {
    const auto origin = root / "report-origin";
    const auto target = root / "report-target";
    TEST_CHECK(std::filesystem::create_directory(origin));
    TEST_CHECK(std::filesystem::create_directory(target));
    FileManager manager(origin.string());
    pumpUntil([&] { return !manager.activeSession().loading(); });
    const auto source = manager.m_tabs.activeTabId();
    FileOperationManager::Operation report;
    report.destination = target.string();

    // A dismissed operation must never be replayed from a stale report.
    manager.m_reports.handleTransferReportAction(report, "retry-failed");
    TEST_CHECK(!manager.m_operations.active());
    TEST_CHECK(manager.m_status.m_statusMessage.starts_with("Retry is unavailable."));
    manager.m_reports.handleTransferReportAction(report, "open-destination");
    TEST_CHECK(manager.m_tabs.count() == 2 && manager.m_tabs.activeTabId() != source);
    pumpUntil([&] { return !manager.activeSession().loading(); });
    TEST_CHECK(manager.activeSession().path() == target);
    TEST_CHECK(manager.m_tabs.findTab(source)->session.path() == origin);
  }

  static void testNetworkDestinationOwnership(const std::filesystem::path& root) {
    const auto origin = root / "mount-origin";
    const auto target = root / "mount-target";
    const auto other = root / "mount-other";
    for (const auto& dir : {origin, target, other})
      TEST_CHECK(std::filesystem::create_directory(dir));
    FileManager manager(origin.string());
    pumpUntil([&] { return !manager.activeSession().loading(); });
    auto& navigation = manager.m_navigation;
    using Reply = filemanager::NavigationController::DestinationReply;
    std::vector<Reply> replies;
    navigation.m_callbacks.openDestination = [&](const auto&, Reply reply) {
      replies.push_back(std::move(reply));
    };
    const net::discovery::FilesystemDestination share{.uri = "smb://example.invalid/share"};

    navigation.openNetworkDestination(share);
    const auto sourceId = manager.m_tabs.activeTabId();
    const auto otherId = manager.m_tabs.openTab(other, {}, true);
    TEST_CHECK(otherId != sourceId && replies.size() == 1);
    replies[0](target, {});
    TEST_CHECK(manager.activeSession().path() == other);
    TEST_CHECK(manager.m_tabs.activateTab(sourceId));
    TEST_CHECK(manager.activeSession().path() == origin);

    navigation.openNetworkDestination(share);
    navigation.navigate(other);
    TEST_CHECK(replies.size() == 2);
    replies[1](target, {});
    TEST_CHECK(manager.activeSession().path() == other);

    navigation.openNetworkDestination(share);
    navigation.openNetworkDestination(share);
    TEST_CHECK(replies.size() == 4);
    replies[2](origin, {});
    TEST_CHECK(manager.activeSession().path() == other);
    replies[3](target, {});
    TEST_CHECK(manager.activeSession().path() == target);
    pumpUntil([&] { return !manager.activeSession().loading(); });

    // Delayed mounts and SMB replies must stay with the selected device and pane.
    auto& browser = manager.m_network;
    std::vector<filemanager::GvfsShareOpener::SharesCallback> enumerations;
    browser.m_callbacks.enumerateShares = [&](const std::string&, auto complete) {
      enumerations.push_back(std::move(complete));
    };
    net::discovery::DiscoveredDevice device;
    device.id = "first";
    device.hostnames = {"fixture.invalid"};
    browser.handleNetworkDeviceSelected(device.id);
    browser.openDeviceDestination(share);
    browser.browseNetworkDeviceSmbShares(device);
    device.id = "second";
    browser.handleNetworkDeviceSelected(device.id);
    browser.browseNetworkDeviceSmbShares(device);
    TEST_CHECK(replies.size() == 5 && enumerations.size() == 2);
    replies.back()(origin, {});
    TEST_CHECK(manager.activeSession().path() == target);
    enumerations[0]({}, "stale");
    TEST_CHECK(browser.m_enumeratingNetworkSmb && browser.m_networkPreviewStatus.empty());
    browser.browseNetworkDeviceSmbShares(device);
    TEST_CHECK(enumerations.size() == 3);
    enumerations[1]({}, "superseded");
    TEST_CHECK(browser.m_enumeratingNetworkSmb && browser.m_networkPreviewStatus.empty());
    enumerations[2]({}, "current");
    TEST_CHECK(!browser.m_enumeratingNetworkSmb && browser.m_networkPreviewStatus == "current");
    browser.browseNetworkDeviceSmbShares(device);
    TEST_CHECK(enumerations.size() == 4);
    navigation.navigate(other);
    enumerations.back()({}, "after navigation");
    TEST_CHECK(!browser.m_enumeratingNetworkSmb && browser.m_networkPreviewStatus.empty());
    pumpUntil([&] { return !manager.activeSession().loading(); });
    browser.browseNetworkDeviceSmbShares(device);
    TEST_CHECK(enumerations.size() == 5);
    manager.openFolderInNewTab(origin, true);
    TEST_CHECK(manager.m_tabs.activateTab(sourceId));
    enumerations.back()({}, "after tab switch");
    TEST_CHECK(!browser.m_enumeratingNetworkSmb && browser.m_networkPreviewStatus.empty());
  }

  static void testNetworkStatus(const std::filesystem::path& root) {
    const auto dir = root / "network-status";
    TEST_CHECK(std::filesystem::create_directory(dir));
    FileManager manager(dir.string());
    pumpUntil([&] { return !manager.activeSession().loading(); });
    const auto status = manager.m_status.buildStatusRow(12.0F);

    // Exercise Network enumeration status without starting real discovery.
    auto& session = manager.activeSession();
    session.m_browsingNetwork = true;
    session.m_callbacks.onEnumerateCompletedStatus(true);
    TEST_CHECK(manager.m_status.m_statusLabel->text() == "0 devices");
    TEST_CHECK(manager.m_status.m_statusDetailLabel->text().empty());
    TEST_CHECK(!manager.m_status.m_networkCoverageLabel->visible());
    TEST_CHECK(
        manager.m_status.m_networkCoverageLabel->tooltipPlacement() == TooltipPlacement::Above
    );
    const auto tooltip = manager.m_status.m_networkCoverageLabel->tooltipContent();
    const auto* tooltipText = std::get_if<std::string>(&tooltip);
    TEST_CHECK(
        tooltipText
        && *tooltipText == "See Settings → Integrations → Optional Dependencies for details."
    );

    manager.setStatus("Opening share…");
    TEST_CHECK(manager.m_status.m_statusLabel->text() == "0 devices");
    TEST_CHECK(manager.m_status.m_statusDetailLabel->text().ends_with("Opening share…"));

    session.m_browsingNetwork = false;
    session.m_callbacks.onEnumerateCompletedStatus(true);
    TEST_CHECK(manager.m_status.m_statusLabel->text() == "This folder is empty");
  }

  static void testPatternSelection(const std::filesystem::path& root) {
    using Pattern = filemanager::PatternSelection;
    using filemanager::menu_id::kSelectByPattern;
    const auto dir = root / "pattern";
    const auto alpha = dir / "Alpha.TXT";
    const auto beta = dir / "beta.txt";
    const auto hidden = dir / ".hidden.txt";
    const auto folder = dir / "sub";
    writeFile(alpha, "four");
    writeFile(beta, "five!");
    writeFile(hidden, "hidden");
    writeFile(folder / "child", "abc");

    FileManager manager(dir.string());
    GridHarness grid(manager);
    Flex status;
    status.setDirection(FlexDirection::Vertical);
    status.setAlign(FlexAlign::Stretch);
    status.setSize(720.0F, 0.0F);
    manager.m_patternBar.attach(status);
    status.addChild(manager.m_status.buildStatusRow(12.0F));
    const auto detach = nythera::test::makeScopeExit([&] {
      manager.m_dispatcher.setSceneRoot(nullptr);
      manager.m_patternBar.detach();
    });
    manager.m_dispatcher.setSceneRoot(&status);
    manager.m_navigation.navigate(dir);
    pumpUntil([&] { return !manager.activeSession().loading(); });
    const auto check = [&](std::initializer_list<std::filesystem::path> paths) {
      Pattern::Paths expected(paths.begin(), paths.end());
      TEST_CHECK(manager.activeTab().selectedPaths() == expected);
    };
    const auto key = [&](std::uint32_t sym, std::uint32_t mods = 0) {
      manager.m_input.handleWindowKeyEvent({.sym = sym, .modifiers = mods, .pressed = true});
    };
    const auto& tab = manager.activeTab();
    const auto original = tab.id;
    auto& pattern = manager.activeTab().patternSelection;
    const auto set = [&](std::string text,
                         Pattern::Mode mode = Pattern::Mode::Replace,
                         Pattern::Syntax syntax = Pattern::Syntax::Wildcard,
                         bool caseSensitive = false) {
      manager.editPatternSelection({std::move(text), syntax, mode, caseSensitive});
    };

    manager.activeTab().setSelectionWithAnchor({alpha.string(), folder.string()}, alpha);
    manager.updateSelectionSummary();
    pumpMs(140);
    TimerManager::instance().tick();
    pumpUntil([&] { return manager.m_status.m_statusSelectionSize.result().has_value(); });
    const auto size = filemanager::calculateSelectionSize({alpha, folder});
    TEST_CHECK(
        size.bytes == 7 && manager.m_status.m_statusSelectionSize.result()->bytes == size.bytes
    );
    TEST_CHECK(manager.m_status.m_statusDetailLabel->text().ends_with(
        filemanager::formatCompactByteSize(size.bytes, manager.m_settings.sizeFormat())
    ));

    const auto tools = manager.m_menus.toolsMenuEntries();
    const auto action = std::ranges::find(tools, kSelectByPattern, &ContextMenuControlEntry::id);
    TEST_CHECK(action != tools.end() && action->enabled);
    key(XKB_KEY_s, KeyMod::Ctrl);
    TEST_CHECK(
        pattern.isOpen() && manager.m_dispatcher.focusedArea() == manager.m_patternBar.inputArea()
    );
    TEST_CHECK(pattern.options().text.empty() && !pattern.options().caseSensitive);
    TEST_CHECK(
        pattern.options().syntax == Pattern::Syntax::Wildcard
        && pattern.options().mode == Pattern::Mode::Replace
    );
    check({});
    auto* input = dynamic_cast<Input*>(manager.m_patternBar.inputArea()->textInputClient());
    TEST_CHECK(input);
    input->textInputApplyEdit({.commitText = "*.txt", .hasCommitText = true});
    check({alpha, beta});
    pumpMs(170);
    manager.m_menuAnimations.tick(0);
    status.layout(grid.renderer);
    auto& dispatcher = manager.m_dispatcher;
    InputArea* caseArea = nullptr;
    for (int step = 0; step < 6; ++step) {
      TEST_CHECK(dispatcher.cycleTabFocus(false));
      if (dispatcher.focusedArea()->tabFocusKey() == "pattern-case-sensitive") {
        caseArea = dispatcher.focusedArea();
        break;
      }
    }
    TEST_CHECK(caseArea != nullptr);
    auto* toggle = dynamic_cast<StandardToggle*>(caseArea->parent());
    TEST_CHECK(toggle && toggle->variant() == StandardToggleVariant::Horizontal);
    const auto* caption = dynamic_cast<Label*>(toggle->children()[0].get());
    TEST_CHECK(caption && caption->text() == "Case sensitive");
    const auto& housing = *toggle->children()[1];
    TEST_CHECK(housing.width() == 40.0F && housing.height() == 22.0F);
    TEST_CHECK(caseArea->width() == toggle->width() && caseArea->height() == toggle->height());
    TEST_CHECK(dispatcher.firstTabFocusUnder(toggle) == caseArea);
    TEST_CHECK(dispatcher.lastTabFocusUnder(toggle) == caseArea);

    auto click = [&](const Node& node) {
      float x = 0;
      float y = 0;
      Node::mapToScene(&node, node.width() * .5F, node.height() * .5F, x, y);
      TEST_CHECK(dispatcher.inputAreaAt(x, y) == caseArea);
      TEST_CHECK(dispatcher.pointerButton(x, y, BTN_LEFT, true, 1, 1, false));
      TEST_CHECK(dispatcher.pointerButton(x, y, BTN_LEFT, false, 2, 2, false));
      TEST_CHECK(dispatcher.focusedArea() == caseArea);
      TEST_CHECK(toggle->checked() == pattern.options().caseSensitive);
    };
    click(*caption);
    TEST_CHECK(pattern.options().caseSensitive);
    check({beta});
    click(housing);
    TEST_CHECK(!pattern.options().caseSensitive);
    check({alpha, beta});
    key(XKB_KEY_space);
    TEST_CHECK(pattern.options().caseSensitive && toggle->checked());
    check({beta});
    set("[ab]*.txt", Pattern::Mode::Replace, Pattern::Syntax::Wildcard, true);
    check({beta});
    set("beta.txt", Pattern::Mode::Add);
    check({alpha, beta, folder});
    set("Alpha.*", Pattern::Mode::Add);
    check({alpha, folder});
    set("Alpha.*", Pattern::Mode::Deselect);
    check({folder});
    set("beta", Pattern::Mode::Replace, Pattern::Syntax::Regex);
    check({beta});
    set("^beta$", Pattern::Mode::Replace, Pattern::Syntax::Regex);
    check({});
    set(R"(\.txt$)", Pattern::Mode::Replace, Pattern::Syntax::Regex);
    check({alpha, beta});
    set(R"(\.txt$)", Pattern::Mode::Replace, Pattern::Syntax::Regex, true);
    check({beta});
    set(R"((?i)\.txt$)", Pattern::Mode::Replace, Pattern::Syntax::Regex, true);
    check({alpha, beta});
    set(R"((?-i)\.txt$)", Pattern::Mode::Replace, Pattern::Syntax::Regex);
    check({beta});
    set("Alpha[.]TXT|beta[.]txt", Pattern::Mode::Replace, Pattern::Syntax::Regex);
    check({alpha, beta});
    set("(", Pattern::Mode::Replace, Pattern::Syntax::Regex);
    TEST_CHECK(pattern.invalid() && input->invalid());
    check({alpha, beta});
    set("", Pattern::Mode::Replace, Pattern::Syntax::Regex);
    TEST_CHECK(!pattern.invalid() && !input->invalid());
    check({});

    for (const auto syntax : {Pattern::Syntax::Wildcard, Pattern::Syntax::Regex}) {
      const char* betaPattern = syntax == Pattern::Syntax::Wildcard ? "beta.txt" : "beta";
      const char* alphaPattern = syntax == Pattern::Syntax::Wildcard ? "Alpha.*" : "Alpha";
      set(betaPattern, Pattern::Mode::Replace, syntax);
      check({beta});
      set("", Pattern::Mode::Replace, syntax);
      check({});
      set(betaPattern, Pattern::Mode::Add, syntax);
      check({alpha, beta, folder});
      set("", Pattern::Mode::Add, syntax);
      check({alpha, folder});
      set(alphaPattern, Pattern::Mode::Deselect, syntax);
      check({folder});
      set("", Pattern::Mode::Deselect, syntax);
      check({alpha, folder});
    }

    manager.m_viewPreferences.setGridMode(true);
    grid.layout();
    set("*.txt");
    check({alpha, beta});
    key(XKB_KEY_Escape);
    TEST_CHECK(!pattern.isOpen());
    check({alpha, beta});
    manager.activateContextMenuEntry(*action);
    TEST_CHECK(pattern.isOpen());
    check({alpha, beta});

    manager.m_navigation.navigate(folder);
    pumpUntil([&] { return !manager.activeSession().loading(); });
    TEST_CHECK(!pattern.isOpen());
    manager.activateContextMenuEntry(*action);
    TEST_CHECK(pattern.options().text.empty());
    set("child");
    check({folder / "child"});

    manager.m_navigation.navigate(dir);
    pumpUntil([&] { return !manager.activeSession().loading(); });
    TEST_CHECK(!pattern.isOpen());
    TEST_CHECK(tab.selectionCount() < 2);
    key(XKB_KEY_s, KeyMod::Ctrl);
    TEST_CHECK(pattern.options().text == "*.txt");
    check({alpha, beta});
    manager.activateContextMenuEntry({.id = filemanager::menu_id::kShowHidden});
    pumpUntil([&] { return !manager.activeSession().loading(); });
    check({alpha, beta, hidden});

    const auto second = manager.openFolderInNewTab(dir, true);
    TEST_CHECK(second != original);
    pumpUntil([&] { return !manager.activeSession().loading(); });
    TEST_CHECK(!manager.activeTab().patternSelection.isOpen());
    TEST_CHECK(manager.m_settings.setShortcut({"select-by-pattern", 0}, KeyChord{XKB_KEY_F6, 0}));
    key(XKB_KEY_s, KeyMod::Ctrl);
    TEST_CHECK(!manager.activeTab().patternSelection.isOpen());
    key(XKB_KEY_F6);
    TEST_CHECK(manager.activeTab().patternSelection.options().text.empty());
    set("beta.txt");
    check({beta});
    TEST_CHECK(manager.activateTab(original) && pattern.isOpen());
    check({alpha, beta, hidden});
    TEST_CHECK(manager.closeTab(second));
    const auto reopened = manager.reopenClosedTab();
    TEST_CHECK(reopened != filemanager::kInvalidTabId);
    pumpUntil([&] { return !manager.activeSession().loading(); });
    TEST_CHECK(!manager.activeTab().patternSelection.isOpen());
    key(XKB_KEY_F6);
    TEST_CHECK(manager.activeTab().patternSelection.options().text.empty());
    TEST_CHECK(manager.m_settings.resetShortcuts({}, "select-by-pattern"));

    FileManager fresh(dir.string());
    TEST_CHECK(!fresh.activeTab().patternSelection.isOpen());
    fresh.activeTab().patternSelection.open(dir, {}, false);
    TEST_CHECK(fresh.activeTab().patternSelection.options().text.empty());
  }

  static void testPatternSelectionLifecycle(const std::filesystem::path& root) {
    using namespace filemanager;
    const auto dir = root / "pattern-folder-activation";
    const auto sub = dir / "sub";
    const auto alpha = dir / "alpha.txt";
    const auto beta = dir / "beta.TXT";
    const auto log = dir / "other.log";
    writeFile(sub / "child", "");
    for (const auto& path : {alpha, beta, log})
      writeFile(path, "");

    FileManager manager(dir.string());
    GridHarness harness(manager);
    Flex status;
    manager.m_patternBar.attach(status);
    manager.m_dispatcher.setSceneRoot(&status);
    const auto detach = nythera::test::makeScopeExit([&] {
      manager.m_dispatcher.setSceneRoot(nullptr);
      manager.m_patternBar.detach();
    });
    harness.grid.setOnSelectionChanged([&](auto index) {
      manager.m_selection.handleGridSelectionChanged(index);
    });
    auto& tab = manager.activeTab();
    const auto check = [&](std::initializer_list<std::filesystem::path> paths,
                           std::source_location caller = std::source_location::current()) {
      const PatternSelection::Paths expected(paths.begin(), paths.end());
      if (tab.selectedPaths() != expected)
        nythera::test::failCheck("selected paths equal expected paths", caller);
    };
    const auto waitForListing = [&] {
      pumpUntil([&] { return !tab.session.loading(); });
      harness.layout();
    };
    auto* const input = dynamic_cast<Input*>(manager.m_patternBar.inputArea()->textInputClient());
    TEST_CHECK(input);
    const auto type = [&](const char* text) {
      input->selectAll();
      input->textInputApplyEdit({.commitText = text, .hasCommitText = true});
    };
    const auto indexOf = [&](const std::filesystem::path& path) {
      const auto& entries = tab.session.entries();
      const auto item = std::ranges::find(entries, path, &FileEntry::absPath);
      TEST_CHECK(item != entries.end());
      return static_cast<std::size_t>(item - entries.begin());
    };
    const auto click =
        [&](const std::filesystem::path& path, std::uint32_t time, std::uint32_t mods = 0) {
          const auto index = indexOf(path);
          manager.m_input.m_keyboardModifiers = mods;
          // A plain press on a selected item preserves the selection until release.
          if (!tab.isPathSelected(path.string()) || mods != 0)
            manager.m_selection.handleGridSelectionChanged(index);
          manager.m_selection.handleUnmovedDragClick(index, time);
          manager.m_input.m_keyboardModifiers = 0;
          manager.restoreSelection();
        };

    using Mode = PatternSelection::Mode;
    using Syntax = PatternSelection::Syntax;
    const auto open = [&] {
      TEST_CHECK(!tab.patternSelection.isOpen());
      manager.togglePatternSelection();
      TEST_CHECK(tab.patternSelection.isOpen());
    };
    const auto set = [&](std::string text, Mode mode, Syntax syntax = Syntax::Wildcard) {
      manager.editPatternSelection({std::move(text), syntax, mode});
    };

    manager.m_navigation.navigate(dir);
    waitForListing();
    TEST_CHECK(manager.m_settings.setClickActivation(ClickActivation::Double));
    open();
    set("*.txt", Mode::Add);
    check({alpha, beta});
    click(sub, 1000);
    TEST_CHECK(!tab.patternSelection.isOpen() && tab.session.path() == dir);
    check({sub});
    click(sub, 1100);
    TEST_CHECK(tab.session.path() == sub);
    waitForListing();
    manager.m_navigation.navigateBack();
    waitForListing();
    TEST_CHECK(tab.session.path() == dir && !tab.patternSelection.isOpen());
    check({});
    open();
    TEST_CHECK(input->value() == "*.txt" && tab.patternSelection.options().mode == Mode::Add);
    check({alpha, beta});
    input->selectAll();
    manager.m_input.handleWindowKeyEvent({.sym = XKB_KEY_BackSpace, .pressed = true});
    TEST_CHECK(input->value().empty());
    check({});
    type("*.log");
    check({log});
    manager.closePatternSelection();

    std::uint32_t clickTime = 2000;
    for (const auto syntax : {Syntax::Wildcard, Syntax::Regex}) {
      manager.m_viewPreferences.setGridMode(syntax == Syntax::Wildcard);
      harness.layout();
      const char* betaPattern = syntax == Syntax::Wildcard ? "beta.txt" : "beta";
      const char* textPattern = syntax == Syntax::Wildcard ? "*.txt" : R"(\.txt$)";

      open();
      set("", Mode::Replace, syntax);
      check({});
      click(alpha, clickTime);
      TEST_CHECK(!tab.patternSelection.isOpen());
      check({alpha});
      open();
      TEST_CHECK(input->value().empty() && tab.patternSelection.options().syntax == syntax);
      check({});
      set(betaPattern, Mode::Add, syntax);
      check({alpha, beta});

      click(alpha, clickTime + 100, KeyMod::Ctrl);
      TEST_CHECK(!tab.patternSelection.isOpen());
      check({beta});
      open();
      TEST_CHECK(input->value() == betaPattern && tab.patternSelection.options().mode == Mode::Add);
      check({beta});
      set("", Mode::Add, syntax);
      check({beta});
      set(betaPattern, Mode::Deselect, syntax);
      check({});
      set("", Mode::Deselect, syntax);
      check({beta});

      click(alpha, clickTime + 200, KeyMod::Shift);
      TEST_CHECK(!tab.patternSelection.isOpen());
      check({alpha, beta});
      open();
      set(textPattern, Mode::Replace, syntax);
      check({alpha, beta});
      click(beta, clickTime + 300);
      TEST_CHECK(!tab.patternSelection.isOpen());
      check({beta});

      open();
      TEST_CHECK(manager.canChangeSelection());
      TEST_CHECK(manager.m_selection.navigateByKeyboard(XKB_KEY_End, KeyMod::Ctrl));
      TEST_CHECK(tab.patternSelection.isOpen());
      check({alpha, beta});
      TEST_CHECK(manager.m_selection.handleSpaceSelection(KeyMod::Ctrl));
      TEST_CHECK(!tab.patternSelection.isOpen());
      check({alpha, beta, log});

      open();
      if (syntax == Syntax::Regex) {
        set("(", Mode::Replace, syntax);
        TEST_CHECK(input->invalid());
        check({alpha, beta});
      }
      manager.activateContextMenuEntry({.id = menu_id::kDeselectAll});
      TEST_CHECK(!tab.patternSelection.isOpen());
      check({});
      open();
      set(textPattern, Mode::Replace, syntax);
      manager.m_selection.handleRubberBandSelection({indexOf(log)}, true, false);
      TEST_CHECK(!tab.patternSelection.isOpen());
      check({log});
      clickTime += 1000;
    }
  }

  static void testIndependentTabStateAndColumns(const std::filesystem::path& root) {
    const auto dirA = root / "indep_A";
    const auto dirASub = dirA / "sub";
    const auto dirB = root / "indep_B";
    std::filesystem::create_directories(dirASub);
    std::filesystem::create_directories(dirB);
    for (int i = 0; i < 40; ++i)
      writeFile(dirASub / ("item_" + std::to_string(i) + ".txt"), "hello");
    writeFile(dirB / "beta.txt", "beta");

    FileManager manager(dirA.string());
    TEST_CHECK(manager.m_settings.setAutoSaveFolderView(false));
    GridHarness harness(manager);
    auto& tabManager = manager.m_tabs;
    const filemanager::TabId tabAId = tabManager.activeTabId();

    manager.m_navigation.navigate(dirASub, true);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    harness.layout();

    // Customize Tab A: view mode, sorting, foldersFirst, hiddenLast, zoom, showHidden, selection,
    // scroll offset.
    manager.m_viewPreferences.setGridMode(true);
    manager.m_viewPreferences.setSortField(FileDialogSortField::Size);
    manager.m_viewPreferences.toggleSortOrder(); // Descending
    manager.activeSession().setFoldersFirst(false);
    manager.activeSession().setHiddenLast(false);
    manager.activeSession().setShowHidden(true);
    manager.m_viewPreferences.adjustViewScale(1.25F);
    manager.m_viewPreferences.persistFileViewState();

    TEST_CHECK(manager.activeSession().entries().size() >= 20);
    const auto chosenA = manager.activeSession().entries()[10].absPath;
    manager.activeTab().m_selectedPath = chosenA;
    manager.activeTab().m_selectedPaths = {chosenA.string()};
    manager.restoreSelection(false);
    harness.grid.scrollView().setScrollOffset(120.0F);
    harness.layout();
    TEST_CHECK(manager.activeTab().scrollState.offset > 0.0F);
    const float savedScrollA = manager.activeTab().scrollState.offset;

    // An unsaved column change belongs to this tab.
    manager.m_workspace.activeListHeader()
        .columnLayout()
        .visible[filemanager::viewColumnIndex(filemanager::ViewColumn::Type)] = true;
    manager.m_workspace.activeListHeader().m_preferredColumns[filemanager::ViewColumn::Size] =
        148.0F;
    manager.m_workspace.activeListHeader().persistColumnLayout();

    // Open Tab B directly via TabManager with default TabViewState so its view settings differ from
    // Tab A.
    const filemanager::TabId tabBId = tabManager.openTab(dirB, filemanager::TabViewState{}, true);
    TEST_CHECK(tabBId != filemanager::kInvalidTabId);
    TEST_CHECK(tabBId != tabAId);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    harness.layout();

    TEST_CHECK(manager.activeTab().id == tabBId);
    TEST_CHECK(manager.activeSession().path() == dirB);
    TEST_CHECK(manager.activeSession().backHistory().empty());
    TEST_CHECK(manager.activeSession().forwardHistory().empty());
    TEST_CHECK(!manager.activeTab().m_selectedPath.has_value());
    TEST_CHECK(manager.activeTab().scrollState.offset == 0.0F);
    TEST_CHECK(!manager.m_workspace.activeListHeader().gridMode());
    TEST_CHECK(manager.m_workspace.activeListHeader().sortField() == FileDialogSortField::Name);
    TEST_CHECK(
        manager.m_workspace.activeListHeader().sortOrder() == FileDialogSortOrder::Ascending
    );
    TEST_CHECK(manager.activeSession().foldersFirst());
    TEST_CHECK(manager.activeSession().hiddenLast());
    TEST_CHECK(!manager.activeSession().showHidden());
    TEST_CHECK(manager.m_workspace.activeListHeader().viewScale() == 1.0F);
    TEST_CHECK(!manager.m_workspace.activeListHeader()
                    .columnLayout()
                    .visible[filemanager::viewColumnIndex(filemanager::ViewColumn::Type)]);
    TEST_CHECK(
        manager.m_workspace.activeListHeader().preferredColumns()[filemanager::ViewColumn::Size]
        == 96.0F
    );

    // Switch back to Tab A and verify all per-tab state is restored intact.
    TEST_CHECK(manager.activateTab(tabAId));
    harness.layout();
    TEST_CHECK(manager.activeSession().path() == dirASub);
    TEST_CHECK(manager.activeSession().backHistory().size() == 1);
    TEST_CHECK(manager.activeSession().backHistory().front() == dirA);
    TEST_CHECK(manager.m_workspace.activeListHeader().gridMode());
    TEST_CHECK(manager.m_workspace.activeListHeader().sortField() == FileDialogSortField::Size);
    TEST_CHECK(
        manager.m_workspace.activeListHeader().sortOrder() == FileDialogSortOrder::Descending
    );
    TEST_CHECK(!manager.activeSession().foldersFirst());
    TEST_CHECK(!manager.activeSession().hiddenLast());
    TEST_CHECK(manager.activeSession().showHidden());
    TEST_CHECK(manager.m_workspace.activeListHeader().viewScale() == 1.25F);
    TEST_CHECK(manager.m_workspace.activeListHeader()
                   .columnLayout()
                   .visible[filemanager::viewColumnIndex(filemanager::ViewColumn::Type)]);
    TEST_CHECK(
        manager.m_workspace.activeListHeader().preferredColumns()[filemanager::ViewColumn::Size]
        == 148.0F
    );
    TEST_CHECK(manager.activeTab().m_selectedPath == chosenA);
    TEST_CHECK(manager.activeTab().scrollState.offset == savedScrollA);

    manager.m_tabs.shutdownAll();
  }

  static void
  testLifecycleDuplicateReorderAndBoundedClosedHistory(const std::filesystem::path& root) {
    const auto startDir = root / "life_start";
    const auto midDir = root / "life_mid";
    const auto fwdDir = root / "life_fwd";
    std::filesystem::create_directories(startDir);
    std::filesystem::create_directories(midDir);
    std::filesystem::create_directories(fwdDir);

    FileManager manager(startDir.string());
    TEST_CHECK(manager.m_settings.setAutoSaveFolderView(false));
    pumpUntil([&] { return !manager.activeSession().m_loading; });

    // A new Home tab uses Home preferences, with its own view state and empty history.
    manager.m_viewPreferences.setGridMode(true);
    manager.m_viewPreferences.setSortField(FileDialogSortField::Modified);
    manager.m_viewPreferences.persistFileViewState();
    const filemanager::TabId tab1 = manager.activeTab().id;
    const filemanager::TabId newTabId = manager.openNewTab();
    TEST_CHECK(newTabId != tab1 && newTabId != filemanager::kInvalidTabId);
    TEST_CHECK(manager.m_tabs.activeTabId() == newTabId);
    TEST_CHECK(
        manager.activeSession().path()
        == filemanager::normalizeTabPath(FileManager::defaultTabPath())
    );
    TEST_CHECK(!manager.activeTab().viewState.gridMode);
    TEST_CHECK(manager.activeTab().viewState.sortField == FileDialogSortField::Name);
    TEST_CHECK(manager.activeSession().backHistory().empty());
    TEST_CHECK(manager.activeSession().forwardHistory().empty());
    pumpUntil([&] { return !manager.activeSession().m_loading; });

    // Duplicate Tab: inherits directory, view settings, and back/forward history, inserted right
    // after source.
    TEST_CHECK(manager.activateTab(tab1));
    manager.m_navigation.navigate(midDir, true);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    manager.m_navigation.navigate(fwdDir, true);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    // Simulate Back once so both back and forward history are populated.
    const auto backTarget = manager.activeSession().backHistory().back();
    manager.activeSession().backHistory().pop_back();
    manager.activeSession().forwardHistory().emplace_back(manager.activeSession().path());
    manager.m_navigation.navigateLocation(backTarget, false);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    TEST_CHECK(manager.activeSession().path() == midDir);
    TEST_CHECK(manager.activeSession().backHistory().size() == 1);
    TEST_CHECK(manager.activeSession().forwardHistory().size() == 1);

    TEST_CHECK(!manager.activeTab().viewState.gridMode);
    TEST_CHECK(manager.activeTab().viewState.sortField == FileDialogSortField::Name);
    manager.m_viewPreferences.setGridMode(true);
    manager.m_viewPreferences.setSortField(FileDialogSortField::Modified);

    const filemanager::TabId dupId = manager.duplicateTab(tab1);
    TEST_CHECK(dupId != filemanager::kInvalidTabId && dupId != tab1);
    TEST_CHECK(manager.m_tabs.activeTabId() == dupId);
    TEST_CHECK(manager.m_tabs.indexOf(dupId) == 1);
    TEST_CHECK(manager.activeSession().path() == midDir);
    TEST_CHECK(manager.activeSession().backHistory().size() == 1);
    TEST_CHECK(manager.activeSession().forwardHistory().size() == 1);
    TEST_CHECK(manager.activeTab().viewState.gridMode);
    TEST_CHECK(manager.activeTab().viewState.sortField == FileDialogSortField::Modified);
    pumpUntil([&] { return !manager.activeSession().m_loading; });

    // Reorder tabs and close tabs to the right / close others.
    TEST_CHECK(manager.m_tabs.reorderTab(newTabId, 0));
    TEST_CHECK(manager.m_tabs.indexOf(newTabId) == 0);
    // Order is [newTabId, tab1, dupId], with dupId active at index 2 -> +1 wraps to newTabId.
    TEST_CHECK(manager.activateRelativeTab(1));
    TEST_CHECK(manager.m_tabs.activeTabId() == newTabId);
    TEST_CHECK(manager.activateRelativeTab(1));
    TEST_CHECK(manager.m_tabs.activeTabId() == tab1);
    TEST_CHECK(manager.activateRelativeTab(-1));
    TEST_CHECK(manager.m_tabs.activeTabId() == newTabId);

    TEST_CHECK(manager.closeTabsToRight(newTabId));
    TEST_CHECK(manager.m_tabs.count() == 1);

    // Open & close 18 distinct tabs; verify bounded closed-tab history == 16 and LIFO reopen
    // restores settings+history.
    std::vector<std::filesystem::path> closedDirs;
    for (int i = 0; i < 18; ++i) {
      const auto dir = root / ("closed_dir_" + std::to_string(i));
      const auto sub = dir / "inner";
      std::filesystem::create_directories(sub);
      filemanager::TabViewState vs;
      vs.gridMode = (i % 2 == 1);
      vs.showHidden = (i % 3 == 0);
      vs.viewScale = 1.0F + static_cast<float>(i % 4) * 0.1F;
      const auto id = manager.m_tabs.openTab(dir, vs, true);
      TEST_CHECK(id != filemanager::kInvalidTabId);
      pumpUntil([&] { return !manager.activeSession().m_loading; });
      manager.m_navigation.navigate(sub, true);
      pumpUntil([&] { return !manager.activeSession().m_loading; });
      manager.activeTab().viewState = vs;
      manager.m_viewPreferences.applyActiveView();
      closedDirs.push_back(sub);
    }
    while (manager.m_tabs.count() > 1) {
      const auto lastId = manager.m_tabs.tabs().back()->id;
      TEST_CHECK(manager.closeTab(lastId));
    }
    TEST_CHECK(manager.m_tabs.closedTabs().size() == filemanager::TabManager::kMaxClosedTabs);

    // Closing from back() closed i=17..0 in order; LIFO top has i=0..15 while 17 and 16 were
    // evicted.
    TEST_CHECK(manager.m_tabs.closedTabs().size() == 16);
    for (int i = 0; i < 16; ++i) {
      const auto reopenedId = manager.reopenClosedTab();
      TEST_CHECK(reopenedId != filemanager::kInvalidTabId);
      TEST_CHECK(manager.m_tabs.activeTabId() == reopenedId);
      const auto* reopened = manager.m_tabs.findTab(reopenedId);
      TEST_CHECK(reopened != nullptr);
      TEST_CHECK(reopened->session.path() == closedDirs[static_cast<std::size_t>(i)]);
      TEST_CHECK(reopened->session.backHistory().size() == 1);
      TEST_CHECK(reopened->viewState.gridMode == (i % 2 == 1));
      TEST_CHECK(reopened->viewState.showHidden == (i % 3 == 0));
      pumpUntil([&] { return !manager.activeSession().m_loading; });
    }
    TEST_CHECK(!manager.m_tabs.canReopenClosedTab());
    TEST_CHECK(manager.reopenClosedTab() == filemanager::kInvalidTabId);

    // Close Other Tabs keeps only pivot.
    const auto keepId = manager.m_tabs.tabs()[5]->id;
    TEST_CHECK(manager.closeOtherTabs(keepId));
    TEST_CHECK(manager.m_tabs.count() == 1);
    TEST_CHECK(manager.m_tabs.activeTabId() == keepId);

    manager.m_tabs.shutdownAll();
  }

  static void testWindowTitleAndSanitization(const std::filesystem::path& root) {
    const std::filesystem::path home = FileManager::defaultTabPath();
    const auto downloads = root / "Downloads";
    const auto dirty = root / "bad\x07\nfolder\rname";
    std::filesystem::create_directories(downloads);
    std::filesystem::create_directories(dirty);

    FileManager manager(home.string());
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    TEST_CHECK(manager.m_window.m_windowTitle == "Home \xE2\x80\x94 Nythera Files");

    manager.m_navigation.navigate(downloads, true);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    TEST_CHECK(manager.m_window.m_windowTitle == "Downloads \xE2\x80\x94 Nythera Files");

    manager.m_navigation.navigateTrash();
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    TEST_CHECK(manager.m_window.m_windowTitle == "Wastebin \xE2\x80\x94 Nythera Files");

    manager.m_navigation.navigate(std::filesystem::path("/"), true);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    TEST_CHECK(manager.m_window.m_windowTitle == "/ \xE2\x80\x94 Nythera Files");

    manager.m_navigation.navigate(dirty, true);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    TEST_CHECK(!manager.m_window.m_windowTitle.contains('\x07'));
    TEST_CHECK(!manager.m_window.m_windowTitle.contains('\n'));
    TEST_CHECK(!manager.m_window.m_windowTitle.contains('\r'));
    TEST_CHECK(manager.m_window.m_windowTitle.ends_with(" \xE2\x80\x94 Nythera Files"));

    manager.m_tabs.shutdownAll();
  }

  static void testStaleAsyncCallbackIsolationSameGeneration(const std::filesystem::path& root) {
    const auto dirA = root / "stale_A";
    const auto dirB = root / "stale_B";
    std::filesystem::create_directories(dirA);
    std::filesystem::create_directories(dirB);
    writeFile(dirA / "a.txt", "alpha");
    writeFile(dirB / "b.txt", "beta");

    FileManager manager(dirA.string());
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    const filemanager::TabId tabAId = manager.activeTab().id;
    auto& tabA = manager.activeTab();

    std::function<void(bool)> pendingWritableA;
    std::function<void(std::optional<std::uint64_t>)> pendingFreeA;
    std::function<void(std::optional<filemanager::SelectionInfo>)> pendingSelInfoA;

    tabA.session.m_directoryWritableQueryHook = [&](const std::filesystem::path&,
                                                    std::function<void(bool)> deliver) {
      pendingWritableA = std::move(deliver);
      return true;
    };
    tabA.m_freeSpaceQueryHook = [&](const std::filesystem::path&,
                                    std::function<void(std::optional<std::uint64_t>)> deliver) {
      pendingFreeA = std::move(deliver);
      return true;
    };
    tabA.m_selectionInfoQueryHook =
        [&](const std::filesystem::path&,
            std::function<void(std::optional<filemanager::SelectionInfo>)> deliver) {
          pendingSelInfoA = std::move(deliver);
          return true;
        };

    tabA.m_selectedPaths = {(dirA / "a.txt").string()};
    tabA.session.queryDirectoryWritableAsync(dirA);
    tabA.queryStatusFreeSpaceAsync(dirA);
    tabA.querySelectionInfoAsync(dirA / "a.txt");
    TEST_CHECK(pendingWritableA && pendingFreeA && pendingSelInfoA);

    const std::uint64_t genA = tabA.session.navigationGeneration();
    const filemanager::TabId tabBId = manager.openFolderInNewTab(dirB, true);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    auto& tabB = *manager.m_tabs.findTab(tabBId);
    tabB.session.m_navigationGeneration =
        genA; // Explicitly test matching generation across distinct TabIds.
    const bool initialWritableB = tabB.session.currentDirectoryWritable();
    const auto initialFreeB = tabB.freeSpaceBytes();
    const auto initialTitle = manager.m_window.m_windowTitle;

    // Fire Tab A's deferred callbacks with toggled values while Tab B is active.
    pendingWritableA(!initialWritableB);
    pendingFreeA(std::uint64_t{987654321});
    pendingSelInfoA(
        filemanager::SelectionInfo{
            .path = dirA / "a.txt",
            .type = "Plain text",
            .hasSize = true,
            .size = 5
        }
    );

    TEST_CHECK(manager.m_tabs.activeTabId() == tabBId);
    TEST_CHECK(tabB.session.currentDirectoryWritable() == initialWritableB);
    TEST_CHECK(tabB.freeSpaceBytes() == initialFreeB);
    TEST_CHECK(!tabB.selectionInfo().has_value());
    TEST_CHECK(manager.m_window.m_windowTitle == initialTitle);

    TEST_CHECK(tabA.session.currentDirectoryWritable() == !initialWritableB);
    TEST_CHECK(tabA.freeSpaceBytes() == std::optional<std::uint64_t>{987654321});
    TEST_CHECK(tabA.selectionInfo() && tabA.selectionInfo()->path == dirA / "a.txt");

    // Stale free-space callback with different navigationGeneration is ignored on Tab A itself.
    std::function<void(std::optional<std::uint64_t>)> staleFreeA;
    tabA.m_freeSpaceQueryHook = [&](const std::filesystem::path&,
                                    std::function<void(std::optional<std::uint64_t>)> deliver) {
      staleFreeA = std::move(deliver);
      return true;
    };
    tabA.queryStatusFreeSpaceAsync(dirA);
    TEST_CHECK(static_cast<bool>(staleFreeA));
    tabA.cancelStatusFreeSpaceQuery();
    staleFreeA(std::uint64_t{111});
    TEST_CHECK(tabA.freeSpaceBytes() != std::optional<std::uint64_t>{111});

    manager.m_tabs.shutdownAll();
  }

  static void
  testCloseDuringEnumAndActiveOperationCutConsumption(const std::filesystem::path& root) {
    const auto srcDir = root / "close_op_src";
    const auto dstDir = root / "close_op_dst";
    const auto bigEnumDir = root / "close_enum";
    std::filesystem::create_directories(srcDir);
    std::filesystem::create_directories(dstDir);
    std::filesystem::create_directories(bigEnumDir);
    for (int i = 0; i < 60; ++i)
      writeFile(bigEnumDir / ("e_" + std::to_string(i) + ".txt"), "x");
    const auto moveFile = srcDir / "cut_item.txt";
    writeFile(moveFile, "precious payload");

    FileManager manager(dstDir.string());
    pumpUntil([&] { return !manager.activeSession().m_loading; });

    // Open a tab whose enumeration starts, then close it immediately before pumping.
    const filemanager::TabId enumTabId = manager.openFolderInNewTab(bigEnumDir, true);
    const filemanager::TabId stayTabId = manager.m_tabs.tabs().front()->id;
    TEST_CHECK(manager.activateTab(enumTabId));
    manager.enumerate(bigEnumDir);
    TEST_CHECK(manager.closeTab(enumTabId));
    TEST_CHECK(manager.m_tabs.activeTabId() == stayTabId);
    pumpMs(40);

    // Start an async Move from an originating tab, record cut selection, close originating tab
    // while move is active.
    const filemanager::TabId opOriginId = manager.openFolderInNewTab(dstDir, true);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    const std::uint64_t cutSelectionGen = manager.m_transfer.selectionGeneration();
    const auto navGen = manager.m_tabs.findTab(opOriginId)->session.navigationGeneration();
    const auto opId = manager.m_operations.move({moveFile.string()}, dstDir.string());
    TEST_CHECK(opId != 0);
    manager.m_clipboard.m_cutOperations[opId] = cutSelectionGen;
    manager.m_clipboard.registerPasteRequest(
        opId,
        filemanager::PasteRequest{opOriginId, dstDir, navGen}
    );

    TEST_CHECK(manager.closeTab(opOriginId));
    TEST_CHECK(manager.m_tabs.findTab(opOriginId) == nullptr);
    pumpUntil([&] { return !manager.m_operations.active(); });

    TEST_CHECK(!std::filesystem::exists(moveFile));
    TEST_CHECK(std::filesystem::exists(dstDir / "cut_item.txt"));
    TEST_CHECK(
        manager.m_clipboard.m_consumedCutSelection == std::optional<std::uint64_t>{cutSelectionGen}
    );
    TEST_CHECK(manager.m_clipboard.m_cutOperations.empty());
    TEST_CHECK(manager.m_clipboard.m_pasteRequests.empty());

    manager.m_tabs.shutdownAll();
  }

  static void testSwitchCancelsTransientGestures(const std::filesystem::path& root) {
    const auto dirA = root / "gesture_A";
    const auto dirB = root / "gesture_B";
    std::filesystem::create_directories(dirA);
    std::filesystem::create_directories(dirB);
    writeFile(dirA / "rename_me.txt", "abc");

    FileManager manager(dirA.string());
    GridHarness harness(manager);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    const filemanager::TabId tabAId = manager.activeTab().id;
    const filemanager::TabId tabBId = manager.openFolderInNewTab(dirB, false);
    pumpUntil([&] { return !manager.m_tabs.findTab(tabBId)->session.m_loading; });

    Input locInput;
    manager.m_navigation.m_locationInput = &locInput;
    manager.m_navigation.setLocationEditMode(true);
    TEST_CHECK(manager.m_navigation.m_editingLocation);

    manager.m_inlineEdit.m_renamePath = dirA / "rename_me.txt";
    manager.m_inlineEdit.m_pendingInlineRenamePath = dirA / "rename_me.txt";
    manager.m_inlineEdit.m_inlineRenameTarget =
        filemanager::InlineEditController::RenameTarget{0, tabAId, dirA / "rename_me.txt"};
    manager.m_inlineEdit.m_refreshAfterRename = true;

    TEST_CHECK(harness.grid.beginRubberBand(20.0F, 350.0F));
    TEST_CHECK(harness.grid.rubberBandActive());

    // Start animated scroll on ScrollView and confirm binding new tab state stops animations and
    // cancels gestures.
    manager.activeTab().scrollState.offset = 10.0F;
    harness.grid.scrollView().scrollBy(40.0F);

    TEST_CHECK(manager.activateTab(tabBId));
    TEST_CHECK(!manager.m_navigation.m_editingLocation);
    TEST_CHECK(!manager.m_inlineEdit.m_renamePath.has_value());
    TEST_CHECK(!manager.m_inlineEdit.m_pendingInlineRenamePath.has_value());
    TEST_CHECK(!manager.m_inlineEdit.m_inlineRenameTarget.has_value());
    TEST_CHECK(!manager.m_inlineEdit.m_refreshAfterRename);
    TEST_CHECK(manager.m_tabs.findTab(tabAId)->needsRefresh);
    TEST_CHECK(!harness.grid.rubberBandActive());

    TEST_CHECK(manager.activateTab(tabAId));
    manager.m_transfers.m_callbacks.fileDropTabAt = [tabBId](float x, float) {
      return x < 20.0F ? tabBId : filemanager::kInvalidTabId;
    };
    manager.m_transfers.m_draggingFiles = true;
    manager.m_transfers.m_dragOriginTab = tabAId;
    manager.m_transfers.m_dragSources = {(dirA / "rename_me.txt").native()};
    manager.m_transfers.updateLocalDragTarget(10.0F, 10.0F);
    TEST_CHECK(
        manager.m_transfers.m_hoverDropTabTimer.active() && manager.activeTab().id == tabAId
    );
    manager.m_transfers.updateLocalDragTarget(30.0F, 10.0F);
    TEST_CHECK(!manager.m_transfers.m_hoverDropTabTimer.active());
    manager.m_transfers.updateLocalDragTarget(10.0F, 10.0F);
    pumpMs(500);
    TimerManager::instance().tick();
    TEST_CHECK(manager.activeTab().id == tabBId && manager.m_transfers.isDraggingFiles());
    TEST_CHECK(
        manager.m_transfers.m_dragSources
        == std::vector<std::string>{(dirA / "rename_me.txt").native()}
    );
    manager.cancelFileGesture();

    manager.m_navigation.m_locationInput = nullptr;
    manager.m_tabs.shutdownAll();
  }

  static void testCrossTabCopyPasteAndReveal(const std::filesystem::path& root) {
    const auto dirA = root / "xfer_A";
    const auto dirB = root / "xfer_B";
    std::filesystem::create_directories(dirA);
    std::filesystem::create_directories(dirB);
    const auto src1 = dirA / "copy1.txt";
    const auto src2 = dirA / "copy2.txt";
    writeFile(src1, "111");
    writeFile(src2, "222");
    for (int i = 0; i < 40; ++i)
      writeFile(dirB / ("aa_" + std::to_string(i) + ".txt"), "z");

    // Verify file transfer clipboard payload codec preserves cut/copy URI lists across tabs.
    const auto encodedCopy = filemanager::encodeFileTransfer({src1.string()}, false);
    TEST_CHECK(encodedCopy.contains("text/uri-list"));
    const auto decodedCopy =
        filemanager::decodeFileTransfer(encodedCopy.at("text/uri-list"), false, false);
    TEST_CHECK(!decodedCopy.cut && decodedCopy.paths == std::vector<std::string>{src1.string()});

    FileManager manager(dirA.string());
    GridHarness harness(manager, 800.0F, 180.0F);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    const filemanager::TabId tabAId = manager.activeTab().id;
    const filemanager::TabId tabBId = manager.openFolderInNewTab(dirB, true);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    const auto navB = manager.activeTab().session.navigationGeneration();

    // Case (a): Start copy into Tab B, switch back to Tab A before completion.
    const auto opId1 = manager.m_operations.copy({src1.string()}, dirB.string());
    TEST_CHECK(opId1 != 0);
    manager.m_clipboard.registerPasteRequest(opId1, filemanager::PasteRequest{tabBId, dirB, navB});
    TEST_CHECK(manager.activateTab(tabAId));

    pumpUntil([&] { return !manager.m_operations.active(); });
    // Tab A stays untouched while Tab B has pending paste selection + reveal ready for activation.
    TEST_CHECK(!manager.activeTab().m_selectedPath.has_value());
    const auto& tabB = *manager.m_tabs.findTab(tabBId);
    TEST_CHECK(tabB.pendingPasteSelection.has_value() || tabB.m_selectedPath == dirB / "copy1.txt");

    TEST_CHECK(manager.activateTab(tabBId));
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    harness.layout();
    TEST_CHECK(manager.activeTab().m_selectedPath == dirB / "copy1.txt");
    TEST_CHECK(manager.activeTab().m_selectedPaths.contains((dirB / "copy1.txt").string()));
    TEST_CHECK(manager.activeTab().scrollState.offset > 0.0F);

    // Case (b): With dropScrollGeneration set, user scroll in Tab B keeps selection but suppresses
    // reveal.
    manager.activeTab().scrollState.offset = 0.0F;
    harness.grid.scrollView().setScrollOffset(0.0F);
    harness.layout();
    const auto dropScrollGen = manager.activeTab().scrollState.userScrollGeneration;
    const auto opId2 = manager.m_operations.copy({src2.string()}, dirB.string());
    TEST_CHECK(opId2 != 0);
    manager.m_clipboard.registerPasteRequest(
        opId2,
        filemanager::PasteRequest{
            tabBId,
            dirB,
            manager.activeTab().session.navigationGeneration(),
            dropScrollGen
        }
    );
    ++manager.activeTab().scrollState.userScrollGeneration;

    pumpUntil([&] { return !manager.m_operations.active() && !manager.activeSession().m_loading; });
    harness.layout();
    TEST_CHECK(manager.activeTab().m_selectedPath == dirB / "copy2.txt");
    TEST_CHECK(manager.activeTab().scrollState.offset == 0.0F);

    manager.m_tabs.shutdownAll();
  }

#ifdef NYTHERA_FILES_ARCHIVES
  static void testArchiveNavigationAndExport(const std::filesystem::path& root) {
    namespace archive = filemanager::archive_backend;
    const auto here = root / "browse-archive";
    const auto source = here / "project";
    const auto archiveFile = here / "project.tar";
    std::filesystem::create_directories(source);
    writeFile(source / "sample.txt", "archive member");
    writeFile(source / "nested folder" / "child.txt", "archive child");
    TEST_CHECK(
        archive::compress(
            std::array{source},
            archiveFile,
            archive::Format::Tar,
            archive::Level::Balanced
        )
            .ok
    );
    std::filesystem::remove_all(source);

    Flex previewHost;
    filemanager::AddressBar breadcrumbs;
    FileManager manager(here.native());
    manager.m_navigation.navigate(here, false);
    pumpUntil([&] { return !manager.activeSession().loading(); });
    TEST_CHECK(manager.m_settings.setPreviewMode(filemanager::PreviewMode::Full));
    manager.m_preview.attachPreviewPane(previewHost, 4.0F, colorSpecFromRole(ColorRole::Surface));
    manager.m_preview.layoutPreviewPane(1000.0F, 4.0F);
    TEST_CHECK(manager.m_preview.paneVisible());
    manager.m_navigation.m_addressBar = &breadcrumbs;
    manager.activatePath(archiveFile);
    pumpUntil([&] { return !manager.activeSession().loading(); });
    const auto& session = manager.activeSession();
    TEST_CHECK(session.archiveDirectory() == std::optional<std::string>{""});
    const auto tools = manager.m_menus.toolsMenuEntries();
    const auto pattern = std::ranges::find(
        tools,
        filemanager::menu_id::kSelectByPattern,
        &ContextMenuControlEntry::id
    );
    TEST_CHECK(pattern != tools.end() && !pattern->enabled);
    manager.activateContextMenuEntry(*pattern);
    TEST_CHECK(!manager.activeTab().patternSelection.isOpen());
    TEST_CHECK(session.entries().size() == 1 && session.entries().front().isDir);
    TEST_CHECK(session.entries().front().absPath == "project");
    bool listedArchiveDirectories = false;
    auto cancel =
        session.listChildDirectories({archiveFile, std::string{}}, [&](auto children, bool ok) {
          TEST_CHECK(ok && children.size() == 1);
          TEST_CHECK(
              children.front().target == (filemanager::BrowserLocation{archiveFile, "project"})
          );
          listedArchiveDirectories = true;
        });
    TEST_CHECK(listedArchiveDirectories && !cancel && session.archiveDirectory()->empty());
    TEST_CHECK(std::ranges::any_of(breadcrumbs.children(), [](const auto& child) {
      const auto* button = dynamic_cast<const Button*>(child.get());
      return button
          && button->label()
          && button->label()->text() == "project.tar"
          && button->glyph();
    }));
    manager.m_preview.layoutPreviewPane(1000.0F, 4.0F);
    TEST_CHECK(!manager.m_preview.paneVisible() && !manager.m_preview.dividerVisible());
    TEST_CHECK(!manager.m_preview.openQuickLook());
    manager.m_preview.togglePreviewPane();
    TEST_CHECK(manager.m_settings.previewMode() == filemanager::PreviewMode::Full);
    auto caps = manager.activeTab().capabilities();
    TEST_CHECK(caps.canCopyItems && caps.canOpenProperties && caps.canDragSource);
    TEST_CHECK(!caps.canMutate && !caps.canAcceptDrop && !caps.canGenerateThumbnails);
    TEST_CHECK(!manager.m_adminMode.enterAdministratorMode(manager.activeTab().id));
    manager.activatePath("project");
    TEST_CHECK(session.archiveDirectory() == std::optional<std::string>{"project"});
    TEST_CHECK(session.entries().size() == 2);
    TEST_CHECK(
        session.backHistory().back() == (filemanager::BrowserLocation{archiveFile, std::string{}})
    );

    std::filesystem::path temporary;
    manager.m_archive.materialiseArchiveSelection(
        {"project/sample.txt"},
        [&](const auto& operation) { temporary = operation.completedEntries.front().path; }
    );
    pumpUntil([&] { return !manager.m_operations.active(); });
    TEST_CHECK(temporary.filename() == "sample.txt" && std::filesystem::exists(temporary));
    const auto uris = filemanager::encodeFileTransfer({temporary.native()}, false);
    TEST_CHECK(
        filemanager::decodeFileTransfer(uris.at("text/uri-list"), false).paths
        == std::vector<std::string>{temporary.native()}
    );
    auto readDragUris = manager.m_transfers.prepareArchiveDrag(
        {session.archiveCatalogue(), {"project/sample.txt", "project/nested folder"}},
        session.archivePassword()
    );
    TEST_CHECK(manager.m_operations.active());
    manager.m_transfers.m_draggingFiles = true;
    std::string dragUris;
    std::string secondReply;
    readDragUris([&](std::string data) {
      dragUris = std::move(data);
      return true;
    });
    readDragUris([&](std::string data) {
      secondReply = std::move(data);
      return true;
    });
    TEST_CHECK(dragUris.empty() && secondReply.empty() && manager.m_operations.active());
    pumpUntil([&] { return !manager.m_operations.active(); });
    const auto dragPaths = filemanager::decodeFileTransfer(dragUris, false).paths;
    TEST_CHECK(dragPaths.size() == 2);
    const auto dragDirectory = std::filesystem::path(dragPaths.front()).parent_path();
    TEST_CHECK(dragDirectory.filename().native().starts_with("nythera-archive-drag-"));
    const auto cleanupDrag =
        nythera::test::makeScopeExit([&] { std::filesystem::remove_all(dragDirectory); });
    TEST_CHECK(dragUris == secondReply);
    std::string readyReply;
    readDragUris([&](std::string data) {
      readyReply = std::move(data);
      return true;
    });
    TEST_CHECK(readyReply == dragUris && !manager.m_operations.active());
    TEST_CHECK(manager.m_transfers.isDraggingFiles());
    manager.m_transfers.cancelFileGesture();
    readDragUris = {};
    TEST_CHECK(
        (dragPaths
         == std::vector<std::string>{
             (dragDirectory / "nested folder").native(),
             (dragDirectory / "sample.txt").native()
         })
    );
    auto readExport = [](const auto& path) {
      std::ifstream stream(path);
      return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    };
    TEST_CHECK(readExport(dragDirectory / "sample.txt") == "archive member");
    TEST_CHECK(readExport(dragDirectory / "nested folder" / "child.txt") == "archive child");

    const auto otherWindowFolder = here / "other-window";
    std::filesystem::create_directory(otherWindowFolder);
    {
      FileManager target(otherWindowFolder.native());
      target.m_navigation.navigate(otherWindowFolder, false);
      pumpUntil([&] { return !target.activeSession().loading(); });
      target.m_transfers.m_protocolDropDestination = otherWindowFolder;
      target.m_transfers.m_dragTargetValid = true;
      auto receive = target.m_transfers.receiveProtocolDrop(WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
      TEST_CHECK(receive);
      std::optional<bool> finished;
      receive(NativeDataTransfer::Payload{{"text/uri-list", dragUris}}, [&](bool success) {
        finished = success;
      });
      pumpUntil([&] { return finished.has_value(); });
      TEST_CHECK(*finished);
    }
    TEST_CHECK(readExport(otherWindowFolder / "sample.txt") == "archive member");
    TEST_CHECK(readExport(otherWindowFolder / "nested folder" / "child.txt") == "archive child");

    auto cancelledDrag = manager.m_transfers.prepareArchiveDrag(
        {session.archiveCatalogue(), {"project/sample.txt"}},
        session.archivePassword()
    );
    std::filesystem::path cancelledDirectory;
    cancelledDrag([&](const std::string& data) {
      const auto paths = filemanager::decodeFileTransfer(data, false).paths;
      if (!paths.empty())
        cancelledDirectory = std::filesystem::path(paths.front()).parent_path();
      return false;
    });
    cancelledDrag = {};
    pumpUntil([&] { return !manager.m_operations.active(); });
    TEST_CHECK(!cancelledDirectory.empty());
    // The worker may still hold the last export reference after posting completion.
    const auto cleanupDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::filesystem::exists(cancelledDirectory)
           && std::chrono::steady_clock::now() < cleanupDeadline)
      pumpMs(5);
    TEST_CHECK(!std::filesystem::exists(cancelledDirectory));

    const auto drop = here / "drop";
    std::filesystem::create_directory(drop);
    const auto archiveTab = manager.activeTab().id;
    const auto dropTab = manager.openFolderInNewTab(drop, false);
    pumpUntil([&] { return !manager.m_tabs.findTab(dropTab)->session.loading(); });
    manager.m_transfers.m_callbacks.fileDropTabAt = [dropTab](float, float) { return dropTab; };
    manager.activeTab().m_selectedPaths = {"project/sample.txt"};
    manager.m_input.m_keyboardModifiers = KeyMod::Shift;
    manager.m_transfers.beginFileDragPress(0, 0.0F, 0.0F, 1);
    TEST_CHECK(manager.m_transfers.handleFileDragPointer(
        PointerEvent{.type = PointerEvent::Type::Motion},
        10.0F,
        10.0F
    ));
    TEST_CHECK(manager.m_status.m_statusMessage.starts_with("Copy "));
    TEST_CHECK(manager.activeTab().id == archiveTab);
    pumpMs(500);
    TimerManager::instance().tick();
    TEST_CHECK(manager.activeTab().id == dropTab && manager.m_transfers.isDraggingFiles());
    TEST_CHECK(manager.m_transfers.handleFileDragPointer(
        PointerEvent{.type = PointerEvent::Type::Button, .button = BTN_LEFT, .pressed = false},
        10.0F,
        10.0F
    ));
    pumpUntil([&] { return !manager.m_operations.active(); });
    TEST_CHECK(
        std::filesystem::exists(drop / "sample.txt") && !std::filesystem::exists(drop / "project")
    );
    TEST_CHECK(session.archiveCatalogue()->entries.contains("project/sample.txt"));
    TEST_CHECK(manager.activateTab(archiveTab));
    manager.m_navigation.navigateUp();
    TEST_CHECK(session.archiveDirectory() == std::optional<std::string>{""});
    manager.m_navigation.navigateUp();
    pumpUntil([&] { return !session.loading(); });
    TEST_CHECK(!session.browsingArchive() && session.path() == here);
    manager.m_preview.layoutPreviewPane(1000.0F, 4.0F);
    TEST_CHECK(
        manager.m_preview.paneVisible()
        && manager.m_settings.previewMode() == filemanager::PreviewMode::Full
    );
    TEST_CHECK(std::filesystem::exists(temporary));
    manager.m_archive.m_temporary.clear();
    TEST_CHECK(!std::filesystem::exists(temporary));
  }
#endif

  static void
  testSameDirectoryTabsMonitorDirtyAndCreateIsolation(const std::filesystem::path& root) {
    const auto sharedDir = root / "same_dir";
    std::filesystem::create_directories(sharedDir);
    for (int i = 0; i < 30; ++i)
      writeFile(sharedDir / ("f_" + std::to_string(i) + ".txt"), "hi");

    FileManager manager(sharedDir.string());
    GridHarness harness(manager, 800.0F, 180.0F);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    const filemanager::TabId tabAId = manager.activeTab().id;
    const filemanager::TabId tabBId = manager.openFolderInNewTab(sharedDir, true);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    harness.layout();

    const auto selB = sharedDir / "f_5.txt";
    manager.activeTab().m_selectedPath = selB;
    manager.activeTab().m_selectedPaths = {selB.string()};
    harness.grid.scrollView().setScrollOffset(90.0F);
    harness.layout();
    const float scrollB = manager.activeTab().scrollState.offset;
    TEST_CHECK(scrollB > 0.0F);

    // Switch to Tab A and test createFolder auto-select + background Tab B dirty notification.
    TEST_CHECK(manager.activateTab(tabAId));
    const auto newFolderPath = sharedDir / "CreatedInA";
    const auto createOp = manager.m_operations.createFolder(newFolderPath.string());
    TEST_CHECK(createOp != 0);
    manager.m_inlineEdit.m_createRequests[createOp] =
        filemanager::InlineEditController::CreateRequest{
            tabAId,
            manager.activeTab().session.navigationGeneration(),
            newFolderPath
    };
    pumpUntil([&] { return !manager.m_operations.active() && !manager.activeSession().m_loading; });

    TEST_CHECK(std::filesystem::is_directory(newFolderPath));
    TEST_CHECK(manager.activeTab().m_selectedPath == newFolderPath);
    TEST_CHECK(manager.m_inlineEdit.m_pendingInlineRenamePath == newFolderPath);
    auto& tabB = *manager.m_tabs.findTab(tabBId);
    TEST_CHECK(tabB.needsRefresh);
    TEST_CHECK(tabB.m_selectedPath == selB);

    // Reactivate Tab B: clears needsRefresh, refreshes preserving selection and scroll offset, no
    // rename in B.
    manager.m_inlineEdit.m_pendingInlineRenamePath.reset();
    TEST_CHECK(manager.activateTab(tabBId));
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    harness.layout();
    TEST_CHECK(!tabB.needsRefresh);
    TEST_CHECK(tabB.m_selectedPath == selB);
    TEST_CHECK(tabB.scrollState.offset == scrollB);
    TEST_CHECK(!manager.m_inlineEdit.m_pendingInlineRenamePath.has_value());

    // Simulate background monitor event on inactive Tab A.
    const auto selA = sharedDir / "f_2.txt";
    manager.m_tabs.findTab(tabAId)->m_selectedPath = selA;
    manager.m_tabs.findTab(tabAId)->m_selectedPaths = {selA.string()};
    writeFile(sharedDir / "external_touch.txt", "ext");
    if (manager.m_tabs.findTab(tabAId)->session.m_callbacks.onBackgroundMonitorDirty)
      manager.m_tabs.findTab(tabAId)->session.m_callbacks.onBackgroundMonitorDirty();
    TEST_CHECK(manager.m_tabs.findTab(tabAId)->needsRefresh);

    manager.m_tabs.shutdownAll();
  }

  static void testWastebinDirtyCoherence(const nythera::test::ScopedTestEnv& env) {
    const auto& root = env.work();
    const auto workDir = root / "trash_work";
    std::filesystem::create_directories(workDir);
    const auto trashTarget = workDir / "discard.txt";
    writeFile(trashTarget, "bye");

    FileManager manager("trash:/");
    // Ensure all operations in this test use an isolated WastebinBackend immediately.
    FileOperationManagerTestAccess::useIsolatedWastebinBackend(manager.m_operations);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    const filemanager::TabId trashTabId = manager.activeTab().id;
    const filemanager::TabId workTabId = manager.openFolderInNewTab(workDir, true);
    pumpUntil([&] { return !manager.activeSession().m_loading; });

    auto& trashTab = *manager.m_tabs.findTab(trashTabId);
    TEST_CHECK(!trashTab.needsRefresh);

    const auto opId = manager.m_operations.trash({trashTarget.string()});
    TEST_CHECK(opId != 0);
    pumpUntil([&] { return !manager.m_operations.active() && !manager.activeSession().m_loading; });
    TEST_CHECK(trashTab.needsRefresh);
    TEST_CHECK(!std::filesystem::exists(trashTarget));
    TEST_CHECK(std::filesystem::exists(env.data() / "Trash" / "files" / "discard.txt"));

    // Reactivate Wastebin tab so pending refresh clears, then switch back to workTabId.
    TEST_CHECK(manager.activateTab(trashTabId));
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    TEST_CHECK(!trashTab.needsRefresh);
    TEST_CHECK(manager.activateTab(workTabId));
    pumpUntil([&] { return !manager.activeSession().m_loading; });

    if (manager.m_operations.canUndo()) {
      const auto undoOp = manager.m_operations.undo();
      TEST_CHECK(undoOp != 0);
      pumpUntil([&] {
        return !manager.m_operations.active() && !manager.activeSession().m_loading;
      });
      TEST_CHECK(trashTab.needsRefresh);
      TEST_CHECK(std::filesystem::exists(trashTarget));
    }

    // Restore operation completion marks inactive Wastebin tab dirty.
    trashTab.needsRefresh = false;
    const auto restoreOp = manager.m_operations.restore({"trash:///nonexistent-test-item"});
    TEST_CHECK(restoreOp != 0);
    pumpUntil([&] { return !manager.m_operations.active() && !manager.activeSession().m_loading; });
    TEST_CHECK(trashTab.needsRefresh);

    // EmptyWastebin operation completion marks inactive Wastebin tab dirty.
    trashTab.needsRefresh = false;
    const auto emptyOp = manager.m_operations.emptyWastebin(true);
    TEST_CHECK(emptyOp != 0);
    pumpUntil([&] { return !manager.m_operations.active() && !manager.activeSession().m_loading; });
    TEST_CHECK(trashTab.needsRefresh);

    manager.m_tabs.shutdownAll();
  }

  static void testInactiveMountRemovalRedirectsMatchingTabs(const std::filesystem::path& root) {
    const auto localDir = root / "mnt_local";
    const auto mountRoot = root / "usb_mount";
    const auto mountSub = mountRoot / "photos";
    std::filesystem::create_directories(localDir);
    std::filesystem::create_directories(mountSub);

    FileManager manager(localDir.string());
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    const filemanager::TabId localTabId = manager.activeTab().id;
    const filemanager::TabId subTabId = manager.openFolderInNewTab(mountSub, false);
    const filemanager::TabId rootTabId = manager.openFolderInNewTab(mountRoot, false);
    pumpUntil([&] {
      return !manager.m_tabs.findTab(subTabId)->session.m_loading
          && !manager.m_tabs.findTab(rootTabId)->session.m_loading;
    });

    const auto fallback = filemanager::normalizeTabPath(FileManager::defaultTabPath());
    if (manager.m_places.m_callbacks.onMountRemoved)
      manager.m_places.m_callbacks.onMountRemoved(mountRoot);

    TEST_CHECK(manager.m_tabs.findTab(localTabId)->session.path() == localDir);
    TEST_CHECK(
        filemanager::normalizeTabPath(manager.m_tabs.findTab(subTabId)->session.path()) == fallback
    );
    TEST_CHECK(
        filemanager::normalizeTabPath(manager.m_tabs.findTab(rootTabId)->session.path()) == fallback
    );
    TEST_CHECK(manager.m_tabs.findTab(subTabId)->session.backHistory().empty());
    TEST_CHECK(manager.m_tabs.findTab(subTabId)->session.forwardHistory().empty());

    manager.m_tabs.shutdownAll();
  }

  static void
  testBackgroundFolderCountPausePreservesCompletedCache(const std::filesystem::path& root) {
    const auto parent = root / "fcount_parent";
    const auto doneSub = parent / "done_sub";
    const auto pendingSub = parent / "pending_sub";
    const auto other = root / "fcount_other";
    std::filesystem::create_directories(doneSub);
    std::filesystem::create_directories(pendingSub);
    std::filesystem::create_directories(other);
    writeFile(doneSub / "one.txt", "1");
    writeFile(pendingSub / "two.txt", "2");

    FileManager manager(parent.string());
    manager.m_navigation.navigate(parent, false);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    const filemanager::TabId tabAId = manager.activeTab().id;
    auto& sessionA = manager.activeTab().session;

    manager.m_workspace.activeListHeader()
        .columnLayout()
        .visible[filemanager::viewColumnIndex(filemanager::ViewColumn::Size)] = true;
    const auto findDirEntry = [&](const std::filesystem::path& p) -> FileEntry {
      const auto it = std::ranges::find(sessionA.entries(), p, &FileEntry::absPath);
      TEST_CHECK(it != sessionA.entries().end());
      return *it;
    };
    const auto doneEntry = findDirEntry(doneSub);
    const auto pendingEntry = findDirEntry(pendingSub);
    TEST_CHECK(!sessionA.folderItemCount(doneEntry).has_value());
    pumpUntil([&] {
      const auto it = sessionA.m_folderCounts.find(doneSub.string());
      return it != sessionA.m_folderCounts.end() && it->second.items.has_value();
    });
    TEST_CHECK(*sessionA.m_folderCounts.at(doneSub.string()).items == 1);

    // Queue pendingSub then deactivate immediately while folder count is incomplete/running.
    TEST_CHECK(!sessionA.folderItemCount(pendingEntry).has_value());
    TEST_CHECK(sessionA.m_folderCounts.contains(pendingSub.string()));

    const filemanager::TabId tabBId = manager.openFolderInNewTab(other, true);
    TEST_CHECK(tabBId != tabAId);
    TEST_CHECK(!sessionA.m_active);
    TEST_CHECK(!sessionA.m_folderCountRunning);
    TEST_CHECK(sessionA.m_folderCounts.contains(doneSub.string()));
    TEST_CHECK(
        sessionA.m_folderCounts.at(doneSub.string()).items == std::optional<std::uint64_t>{1}
    );
    TEST_CHECK(!sessionA.m_folderCounts.contains(pendingSub.string()));

    // Switching back preserves completed cache cleanly.
    TEST_CHECK(manager.activateTab(tabAId));
    TEST_CHECK(sessionA.m_active);
    TEST_CHECK(
        sessionA.m_folderCounts.at(doneSub.string()).items == std::optional<std::uint64_t>{1}
    );

    manager.m_tabs.shutdownAll();
  }

  static void testLastTabCloseQuitSafeguard(const std::filesystem::path& root) {
    const auto dirA = root / "quit_A";
    const auto dirB = root / "quit_B";
    std::filesystem::create_directories(dirA);
    std::filesystem::create_directories(dirB);
    const auto payloadFile = dirA / "payload.bin";
    writeFile(payloadFile, std::string(1 << 20, 'K'));

    FileManager manager(dirA.string());
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    const filemanager::TabId tabAId = manager.activeTab().id;
    const filemanager::TabId tabBId = manager.openFolderInNewTab(dirB, true);
    pumpUntil([&] { return !manager.activeSession().m_loading; });

    // Closing non-final tab closes normally without quitting.
    TEST_CHECK(manager.closeTab(tabBId));
    TEST_CHECK(manager.m_tabs.count() == 1);
    TEST_CHECK(manager.m_tabs.activeTabId() == tabAId);
    TEST_CHECK(!manager.m_quitting && manager.m_running);

    // Pause active operation so m_operations.active() is true when final tab is closed.
    const auto opId = manager.m_operations.copy({payloadFile.string()}, dirB.string());
    TEST_CHECK(opId != 0);
    manager.m_operations.pause(opId);
    TEST_CHECK(manager.m_operations.active());

    TEST_CHECK(!manager.closeTab(tabAId));
    TEST_CHECK(manager.m_tabs.count() == 1);
    TEST_CHECK(manager.m_operations.active());
    TEST_CHECK(!manager.m_quitting);
    TEST_CHECK(manager.m_running);

    manager.m_operations.resume(opId);
    pumpUntil([&] { return !manager.m_operations.active(); });

    // With no active operations, closing the final tab initiates quit.
    TEST_CHECK(!manager.closeTab(tabAId));
    TEST_CHECK(manager.m_quitting);
    TEST_CHECK(!manager.m_running);

    manager.m_tabs.shutdownAll();
  }

  static void testMultiTabWindowShutdownDrainsActiveTransfer(const std::filesystem::path& root) {
    const auto srcDir = root / "shutdown_src";
    const auto dstDir = root / "shutdown_dst";
    std::filesystem::create_directories(srcDir);
    std::filesystem::create_directories(dstDir);
    std::vector<std::string> sources;
    for (int i = 0; i < 8; ++i) {
      const auto p = srcDir / ("chunk_" + std::to_string(i) + ".bin");
      writeFile(p, std::string(131072, static_cast<char>('A' + i)));
      sources.push_back(p.string());
    }

    FileManager manager(srcDir.string());
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    manager.openFolderInNewTab(dstDir, false);
    manager.openFolderInNewTab(root, false);
    pumpMs(20);

    const auto opId = manager.m_operations.copy(std::move(sources), dstDir.string());
    TEST_CHECK(opId != 0);
    TEST_CHECK(manager.m_operations.active());

    manager.m_windowOpen = false;
    manager.m_quitting = true;
    manager.m_tabs.shutdownAll();
    // Active operation drains to completion and flips m_running = false cleanly.
    pumpUntil([&] { return !manager.m_operations.active() && !manager.m_running; });
    for (int i = 0; i < 8; ++i)
      TEST_CHECK(std::filesystem::exists(dstDir / ("chunk_" + std::to_string(i) + ".bin")));
  }

  static void testTabBarVisibilityAndAlwaysShow(const std::filesystem::path& root) {
    const auto dirA = root / "ui_vis_A";
    const auto dirB = root / "ui_vis_B";
    std::filesystem::create_directories(dirA);
    std::filesystem::create_directories(dirB);

    FileManager manager(dirA.string());
    pumpUntil([&] { return !manager.activeSession().m_loading; });

    {
      TabScene scene(manager, 1120.0F, 600.0F);
      TEST_CHECK(!manager.m_alwaysShowTabBar);
      TEST_CHECK(!scene.tabBarNode->visible());
      TEST_CHECK(!scene.tabBarNode->participatesInLayout());
      const float reclaimedBottomY = scene.bottomPane->y();
      TEST_CHECK(std::abs(reclaimedBottomY - 32.0F) < 0.5F);

      const filemanager::TabId tabBId = manager.openFolderInNewTab(dirB, true);
      pumpUntil([&] { return !manager.activeSession().m_loading; });
      scene.relayout(manager, 1120.0F, 600.0F);
      TEST_CHECK(scene.tabBarNode->visible());
      TEST_CHECK(scene.tabBarNode->participatesInLayout());
      TEST_CHECK(manager.m_tabBar.m_slots.size() == 2);
      TEST_CHECK(scene.bottomPane->y() > reclaimedBottomY + 30.0F);

      TEST_CHECK(manager.closeTab(tabBId));
      scene.relayout(manager, 1120.0F, 600.0F);
      TEST_CHECK(!scene.tabBarNode->visible());
      TEST_CHECK(!scene.tabBarNode->participatesInLayout());
      TEST_CHECK(std::abs(scene.bottomPane->y() - reclaimedBottomY) < 0.5F);

      // Toggle Always Show Tab Bar via View menu action.
      manager.activateContextMenuEntry({.id = filemanager::menu_id::kAlwaysShowTabBar});
      TEST_CHECK(manager.m_alwaysShowTabBar);
      TEST_CHECK(manager.m_settings.alwaysShowTabBar());
      scene.relayout(manager, 1120.0F, 600.0F);
      TEST_CHECK(scene.tabBarNode->visible());
      TEST_CHECK(scene.tabBarNode->participatesInLayout());
      TEST_CHECK(manager.m_tabBar.m_slots.size() == 1);
      TEST_CHECK(
          manager.m_tabBar.m_slots[0].closeButton != nullptr
          && manager.m_tabBar.m_slots[0].closeButton->visible()
      );
      TEST_CHECK(
          manager.m_tabBar.m_newTabButton != nullptr && manager.m_tabBar.m_newTabButton->visible()
      );

      // Click '+' button to open new tab.
      dispatchClick(manager.m_dispatcher, manager.m_tabBar.m_newTabButton);
      TEST_CHECK(manager.m_tabs.count() == 2);
      scene.relayout(manager, 1120.0F, 600.0F);
      pumpUntil([&] { return !manager.activeSession().m_loading; });

      // Close 2nd tab and confirm final tab stays closable (triggers quit on last tab).
      TEST_CHECK(manager.closeTab(manager.m_tabs.activeTabId()));
      scene.relayout(manager, 1120.0F, 600.0F);
      TEST_CHECK(manager.m_tabs.count() == 1);
      TEST_CHECK(!manager.m_quitting);
      dispatchClick(manager.m_dispatcher, manager.m_tabBar.m_slots[0].closeButton);
      TEST_CHECK(manager.m_quitting);

      manager.setAlwaysShowTabBar(false);
      manager.m_dispatcher.setSceneRoot(nullptr);
      manager.m_tabBar.detachUi();
    }
    manager.m_tabs.shutdownAll();
  }

  static void testTabBarNarrowOverflowAndScrollIntoView(const std::filesystem::path& root) {
    const auto base = root / "ui_overflow";
    std::filesystem::create_directories(base);
    std::vector<std::filesystem::path> dirs;
    for (int i = 0; i < 12; ++i) {
      const auto d = base / ("overflow_long_directory_name_" + std::to_string(i));
      std::filesystem::create_directories(d);
      dirs.push_back(d);
    }

    FileManager manager(dirs[0].string());
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    std::vector<filemanager::TabId> tabIds{manager.activeTab().id};
    for (int i = 1; i < 12; ++i)
      tabIds.push_back(manager.openFolderInNewTab(dirs[static_cast<std::size_t>(i)], false));
    pumpMs(30);

    {
      // Simulate FileManager minWidth 560 px with 8 px root padding => 544 px mainPane (sidebar
      // hidden < 760).
      TabScene scene(manager, 560.0F, 400.0F, 8.0F);
      TEST_CHECK(manager.m_tabBar.m_slots.size() == 12);
      const float expectedMaxPane = 544.0F;
      TEST_CHECK(scene.navRow->width() <= expectedMaxPane + 0.5F);
      TEST_CHECK(scene.bottomPane->width() <= expectedMaxPane + 0.5F);
      TEST_CHECK(scene.tabBarNode->width() <= expectedMaxPane + 0.5F);

      for (const auto& slot : manager.m_tabBar.m_slots)
        TEST_CHECK(std::abs(slot.container->width() - 112.0F) < 0.5F);

      float newBtnX = 0.0F;
      float newBtnY = 0.0F;
      Node::absolutePosition(manager.m_tabBar.m_newTabButton, newBtnX, newBtnY);
      float stripX = 0.0F;
      float stripY = 0.0F;
      Node::absolutePosition(manager.m_tabBar.m_stripRow, stripX, stripY);
      TEST_CHECK(
          newBtnX + manager.m_tabBar.m_newTabButton->width()
          <= stripX + manager.m_tabBar.m_stripRow->width() + 0.5F
      );
      TEST_CHECK(manager.m_tabBar.m_scroll->scrollable());

      // Switching to the last tab scrolls it into view; switching back to first scrolls back.
      TEST_CHECK(manager.activateTab(tabIds.back()));
      scene.relayout(manager, 560.0F, 400.0F);
      const float viewportW = manager.m_tabBar.m_scroll->contentViewportWidth();
      const float scrollOffLast = manager.m_tabBar.m_scroll->scrollOffset();
      const auto* lastSlot = manager.m_tabBar.m_slots.back().container;
      TEST_CHECK(scrollOffLast > 0.0F);
      TEST_CHECK(lastSlot->x() - scrollOffLast >= -0.5F);
      TEST_CHECK(lastSlot->x() + lastSlot->width() - scrollOffLast <= viewportW + 0.5F);

      TEST_CHECK(manager.activateTab(tabIds.front()));
      scene.relayout(manager, 560.0F, 400.0F);
      TEST_CHECK(manager.m_tabBar.m_scroll->scrollOffset() <= 0.5F);

      manager.m_dispatcher.setSceneRoot(nullptr);
      manager.m_tabBar.detachUi();
    }
    manager.m_tabs.shutdownAll();
  }

  static void testTabBarThemeColors(const std::filesystem::path& root) {
    const auto dirA = root / "ui_theme_A";
    const auto dirB = root / "ui_theme_B";
    std::filesystem::create_directories(dirA);
    std::filesystem::create_directories(dirB);

    const Palette savedPalette = palette;
    FileManager manager(dirA.string());
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    manager.openFolderInNewTab(dirB, true);
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    manager.m_workspace.splitActivePane(filemanager::SplitDirection::Right);
    pumpUntil([&] { return !manager.activeSession().m_loading; });

    {
      TabScene scene(manager, 900.0F, 500.0F);
      Palette cyanTheme = savedPalette;
      cyanTheme.primary = Color{0.16F, 0.78F, 0.88F, 1.0F};
      cyanTheme.primaryContainer = Color{0.08F, 0.38F, 0.44F, 1.0F};
      cyanTheme.onPrimaryContainer = cyanTheme.primary;
      setPalette(cyanTheme);
      manager.m_tabBar.updateTheme();

      TEST_CHECK(manager.m_tabBar.m_underline != nullptr);
      TEST_CHECK(manager.m_tabBar.m_underline->visible());
      TEST_CHECK(manager.m_tabBar.m_underline->style().fill == cyanTheme.primary);

      TEST_CHECK(manager.m_tabBar.m_slots.size() == 2);
      const auto& inactiveSlot = manager.m_tabBar.m_slots[0];
      const auto& activeSlot = manager.m_tabBar.m_slots[1];
      TEST_CHECK(!inactiveSlot.active && activeSlot.active);
      TEST_CHECK(activeSlot.label->color() == cyanTheme.primary);
      TEST_CHECK(inactiveSlot.label->color() == rgbHex(0xFFFFFF));
      TEST_CHECK(!activeSlot.container->hasBackgroundFill());
      TEST_CHECK(!inactiveSlot.container->hasBackgroundFill());

      TEST_CHECK(activeSlot.paneCountBadge->visible());
      const auto* badgeBg = backgroundRect(activeSlot.paneCountBadge);
      TEST_CHECK(badgeBg != nullptr);
      TEST_CHECK(
          badgeBg->style().fill
          == rgba(
              cyanTheme.primaryContainer.r,
              cyanTheme.primaryContainer.g,
              cyanTheme.primaryContainer.b,
              0.78F
          )
      );
      TEST_CHECK(activeSlot.paneCountLabel->color() == rgbHex(0xFFFFFF));

      manager.m_dispatcher.setSceneRoot(nullptr);
      manager.m_tabBar.detachUi();
    }
    setPalette(savedPalette);
    manager.m_tabs.shutdownAll();
  }

  static void testTabKeyboardShortcutsAndEditingCancellation(const std::filesystem::path& root) {
    const auto dirA = root / "keys_A";
    const auto dirB = root / "keys_B";
    std::filesystem::create_directories(dirA);
    std::filesystem::create_directories(dirB);

    FileManager manager(dirA.string());
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    const filemanager::TabId tabAId = manager.activeTab().id;
    const auto homeNormalized = filemanager::normalizeTabPath(FileManager::defaultTabPath());

    // A rebound tab command must use the focused tab, even with a stale menu target.
    TEST_CHECK(manager.m_settings.setShortcut({"close-tabs-right", 0}, KeyChord{XKB_KEY_F6, 0}));
    const auto right = manager.openFolderInNewTab(dirB, true);
    pumpUntil([&] { return !manager.activeSession().loading(); });
    manager.m_tabBar.m_contextMenuTabId = tabAId;
    const auto canCloseRight = [&] {
      const auto rows = manager.m_tabBar.tabContextMenuEntries(manager.m_tabs.activeTabId());
      const auto row = std::ranges::find(
          rows,
          filemanager::menu_id::kTabContextCloseRight,
          &ContextMenuControlEntry::id
      );
      TEST_CHECK(row != rows.end());
      return row->enabled;
    };
    TEST_CHECK(!canCloseRight());
    manager.m_input.handleWindowKeyEvent({.sym = XKB_KEY_F6, .pressed = true});
    TEST_CHECK(manager.m_tabs.activeTabId() == right && manager.m_tabs.count() == 2);
    TEST_CHECK(manager.activateTab(tabAId));
    manager.m_tabBar.m_contextMenuTabId = right;
    TEST_CHECK(canCloseRight());
    manager.m_input.handleWindowKeyEvent({.sym = XKB_KEY_F6, .pressed = true});
    TEST_CHECK(manager.m_tabs.count() == 1 && !canCloseRight());
    TEST_CHECK(manager.m_settings.resetShortcuts({}, "close-tabs-right"));

    // Ctrl+T opens new tab in foreground.
    manager.m_input.handleWindowKeyEvent(
        KeyboardEvent{.sym = XKB_KEY_t, .modifiers = KeyMod::Ctrl, .pressed = true}
    );
    TEST_CHECK(manager.m_tabs.count() == 2);
    const filemanager::TabId tabBId = manager.m_tabs.activeTabId();
    TEST_CHECK(tabBId != tabAId);
    TEST_CHECK(manager.activeSession().path() == homeNormalized);
    pumpUntil([&] { return !manager.activeSession().m_loading; });

    // Open a 3rd tab on dirB so order is [tabA, tabB, tabC] with tabC active.
    const filemanager::TabId tabCId = manager.openFolderInNewTab(dirB, true);
    pumpUntil([&] { return !manager.activeSession().m_loading; });

    // Ctrl+Tab cycles forward [tabC -> tabA -> tabB].
    manager.m_input.handleWindowKeyEvent(
        KeyboardEvent{.sym = XKB_KEY_Tab, .modifiers = KeyMod::Ctrl, .pressed = true}
    );
    TEST_CHECK(manager.m_tabs.activeTabId() == tabAId);
    manager.m_input.handleWindowKeyEvent(
        KeyboardEvent{.sym = XKB_KEY_Tab, .modifiers = KeyMod::Ctrl, .pressed = true}
    );
    TEST_CHECK(manager.m_tabs.activeTabId() == tabBId);

    // Ctrl+Shift+Tab backward via Shift+Tab, Ctrl+Shift+ISO_Left_Tab, and Ctrl+ISO_Left_Tab.
    manager.m_input.handleWindowKeyEvent(
        KeyboardEvent{
            .sym = XKB_KEY_Tab,
            .modifiers = KeyMod::Ctrl | KeyMod::Shift,
            .pressed = true
        }
    );
    TEST_CHECK(manager.m_tabs.activeTabId() == tabAId);
    manager.m_input.handleWindowKeyEvent(
        KeyboardEvent{
            .sym = XKB_KEY_ISO_Left_Tab,
            .modifiers = KeyMod::Ctrl | KeyMod::Shift,
            .pressed = true
        }
    );
    TEST_CHECK(manager.m_tabs.activeTabId() == tabCId);
    manager.m_input.handleWindowKeyEvent(
        KeyboardEvent{.sym = XKB_KEY_ISO_Left_Tab, .modifiers = KeyMod::Ctrl, .pressed = true}
    );
    TEST_CHECK(manager.m_tabs.activeTabId() == tabBId);

    // Location edit active & focused still responds to Ctrl+Tab and cancels location editing
    // cleanly.
    auto locContainer = std::make_unique<Flex>();
    auto locInput = std::make_unique<Input>();
    manager.m_navigation.m_locationInput = locInput.get();
    locContainer->addChild(std::move(locInput));
    manager.m_dispatcher.setSceneRoot(locContainer.get());
    manager.m_navigation.setLocationEditMode(true);
    manager.m_dispatcher.setFocus(manager.m_navigation.m_locationInput->inputArea());
    TEST_CHECK(manager.m_navigation.m_editingLocation);

    manager.m_input.handleWindowKeyEvent(
        KeyboardEvent{.sym = XKB_KEY_Tab, .modifiers = KeyMod::Ctrl, .pressed = true}
    );
    TEST_CHECK(manager.m_tabs.activeTabId() == tabCId);
    TEST_CHECK(!manager.m_navigation.m_editingLocation);
    manager.m_dispatcher.setSceneRoot(nullptr);
    manager.m_navigation.m_locationInput = nullptr;

    // Ctrl+W closes tabC, Ctrl+Shift+T reopens tabC at dirB.
    manager.m_input.handleWindowKeyEvent(
        KeyboardEvent{.sym = XKB_KEY_w, .modifiers = KeyMod::Ctrl, .pressed = true}
    );
    TEST_CHECK(manager.m_tabs.count() == 2);
    TEST_CHECK(manager.m_tabs.findTab(tabCId) == nullptr);

    manager.m_input.handleWindowKeyEvent(
        KeyboardEvent{.sym = XKB_KEY_T, .modifiers = KeyMod::Ctrl | KeyMod::Shift, .pressed = true}
    );
    TEST_CHECK(manager.m_tabs.count() == 3);
    TEST_CHECK(manager.activeSession().path() == dirB);
    pumpUntil([&] { return !manager.activeSession().m_loading; });

    manager.m_tabs.shutdownAll();
  }

  static void
  testTabMenusFolderPlacesMiddleClickAndBackgroundSetting(const std::filesystem::path& root) {
    const auto dirA = root / "menus_A";
    const auto subFolder = dirA / "sub_folder";
    const auto regularFile = dirA / "plain.txt";
    const auto extraPlaceDir = root / "place_dir";
    std::filesystem::create_directories(subFolder);
    std::filesystem::create_directories(extraPlaceDir);
    writeFile(regularFile, "abc");

    FileManager manager(dirA.string());
    manager.m_navigation.navigate(dirA, false);
    pumpUntil([&] { return !manager.activeSession().m_loading; });

    const auto findMenuEntry = [](const std::vector<ContextMenuControlEntry>& entries, int id) {
      return std::ranges::find(entries, id, &ContextMenuControlEntry::id);
    };

    // File menu entries reflect selection and closed-tab availability.
    manager.activeTab().m_selectedPath = regularFile;
    manager.activeTab().m_selectedPaths = {regularFile.string()};
    const auto fileMenuRegular = manager.fileMenuEntries();
    TEST_CHECK(
        findMenuEntry(fileMenuRegular, filemanager::menu_id::kNewTab) != fileMenuRegular.end()
    );
    TEST_CHECK(
        findMenuEntry(fileMenuRegular, filemanager::menu_id::kCloseTab) != fileMenuRegular.end()
    );
    const auto fileOpenTabReg =
        findMenuEntry(fileMenuRegular, filemanager::menu_id::kFileOpenInNewTab);
    const auto reopenDisabled =
        findMenuEntry(fileMenuRegular, filemanager::menu_id::kReopenClosedTab);
    TEST_CHECK(fileOpenTabReg != fileMenuRegular.end() && !fileOpenTabReg->enabled);
    TEST_CHECK(reopenDisabled != fileMenuRegular.end() && !reopenDisabled->enabled);

    manager.activeTab().m_selectedPath = subFolder;
    manager.activeTab().m_selectedPaths = {subFolder.string()};
    const auto fileMenuFolder = manager.fileMenuEntries();
    const auto fileOpenTabFolder =
        findMenuEntry(fileMenuFolder, filemanager::menu_id::kFileOpenInNewTab);
    TEST_CHECK(fileOpenTabFolder != fileMenuFolder.end() && fileOpenTabFolder->enabled);

    // View menu exposes Always Show Tab Bar and Open New Tabs in Background toggles.
    const auto viewBefore = manager.viewMenuEntries();
    const auto alwaysShowView = findMenuEntry(viewBefore, filemanager::menu_id::kAlwaysShowTabBar);
    const auto bgViewBefore =
        findMenuEntry(viewBefore, filemanager::menu_id::kOpenTabsInBackground);
    TEST_CHECK(
        alwaysShowView != viewBefore.end()
        && alwaysShowView->checkmark
        && alwaysShowView->toggleState == 0
    );
    TEST_CHECK(
        bgViewBefore != viewBefore.end()
        && bgViewBefore->checkmark
        && bgViewBefore->toggleState == 0
    );

    // Show Columns appears in details/list view and is hidden entirely in grid view,
    // and the column header bar hides in grid view and restores in details/column view.
    {
      const bool initialGridMode = manager.m_workspace.activeListHeader().gridMode();
      auto headerBar = manager.m_workspace.activeListHeader().buildHeader();
      const auto restoreAndDetach = nythera::test::makeScopeExit([&] {
        manager.m_viewPreferences.setGridMode(initialGridMode);
        manager.m_workspace.activeListHeader().detachUi();
      });
      manager.m_workspace.activeListHeader().updateColumnHeaders();
      TEST_CHECK(headerBar->visible() == !initialGridMode);
      TEST_CHECK(headerBar->participatesInLayout() == !initialGridMode);
      TEST_CHECK(headerBar->excludeSubtreeFromTabOrder() == initialGridMode);
      TEST_CHECK(
          (findMenuEntry(viewBefore, filemanager::menu_id::kShowColumns) != viewBefore.end())
          == !initialGridMode
      );

      auto countLeafColumns = [](const std::vector<ContextMenuControlEntry>& entries) {
        std::size_t count = 0;
        for (const auto& entry : entries) {
          if (entry.separator)
            continue;
          if (entry.hasSubmenu)
            count += entry.submenuEntries.size();
          else
            ++count;
        }
        return count;
      };
      auto hasAllColumnGroups = [](const std::vector<ContextMenuControlEntry>& entries) {
        for (std::size_t i = 0; i < filemanager::kMetadataColumnGroups.size(); ++i) {
          const int groupId = filemanager::menu_id::kFirstMetadataColumnGroup + static_cast<int>(i);
          const auto it = std::ranges::find(entries, groupId, &ContextMenuControlEntry::id);
          if (it == entries.end() || !it->hasSubmenu || it->submenuEntries.empty())
            return false;
        }
        return true;
      };

      manager.m_viewPreferences.setGridMode(false);
      TEST_CHECK(!manager.m_workspace.activeListHeader().gridMode());
      TEST_CHECK(headerBar->visible());
      TEST_CHECK(headerBar->participatesInLayout());
      TEST_CHECK(!headerBar->excludeSubtreeFromTabOrder());
      const auto viewDetails = manager.viewMenuEntries();
      const auto showColsDetails = findMenuEntry(viewDetails, filemanager::menu_id::kShowColumns);
      TEST_CHECK(
          showColsDetails != viewDetails.end()
          && showColsDetails->hasSubmenu
          && countLeafColumns(showColsDetails->submenuEntries) == filemanager::kViewColumns.size()
          && hasAllColumnGroups(showColsDetails->submenuEntries)
      );
      manager.m_viewPreferences.setGridMode(true);
      TEST_CHECK(!headerBar->visible());
      TEST_CHECK(!headerBar->participatesInLayout());
      TEST_CHECK(headerBar->excludeSubtreeFromTabOrder());
      const auto viewGrid = manager.viewMenuEntries();
      TEST_CHECK(findMenuEntry(viewGrid, filemanager::menu_id::kShowColumns) == viewGrid.end());
      manager.m_viewPreferences.setGridMode(false);
      TEST_CHECK(headerBar->visible());
      TEST_CHECK(headerBar->participatesInLayout());
      TEST_CHECK(!headerBar->excludeSubtreeFromTabOrder());
      const auto viewRestoredDetails = manager.viewMenuEntries();
      const auto showColsRestored =
          findMenuEntry(viewRestoredDetails, filemanager::menu_id::kShowColumns);
      TEST_CHECK(
          showColsRestored != viewRestoredDetails.end()
          && showColsRestored->hasSubmenu
          && countLeafColumns(showColsRestored->submenuEntries) == filemanager::kViewColumns.size()
          && hasAllColumnGroups(showColsRestored->submenuEntries)
      );

      // Tab switching updates header bar visibility to match each tab's view mode.
      const auto gridTab = manager.m_tabs.openTab(
          subFolder,
          filemanager::TabViewState{
              .gridMode = true,
              .viewScale = manager.m_workspace.activeListHeader().viewScale()
          },
          false
      );
      TEST_CHECK(gridTab != filemanager::kInvalidTabId);
      const filemanager::TabId baseTabId = manager.activeTab().id;
      TEST_CHECK(manager.activateTab(gridTab));
      pumpUntil([&] { return !manager.activeSession().m_loading; });
      TEST_CHECK(!headerBar->visible());
      TEST_CHECK(!headerBar->participatesInLayout());
      TEST_CHECK(headerBar->excludeSubtreeFromTabOrder());
      const auto gridTabViewMenu = manager.viewMenuEntries();
      TEST_CHECK(
          findMenuEntry(gridTabViewMenu, filemanager::menu_id::kShowColumns)
          == gridTabViewMenu.end()
      );
      TEST_CHECK(manager.activateTab(baseTabId));
      TEST_CHECK(headerBar->visible());
      TEST_CHECK(headerBar->participatesInLayout());
      TEST_CHECK(!headerBar->excludeSubtreeFromTabOrder());
      TEST_CHECK(manager.m_tabs.closeTab(gridTab));
    }

    // Folder menu group order puts kOpenFolderInNewTab directly after Open (10) and before Open in
    // New Window (60).
    std::vector<ContextMenuControlEntry> folderEntries{
        {.id = 10, .label = "Open"},
        {.id = 60, .label = "Open in New Window"},
        {.id = filemanager::menu_id::kOpenFolderInNewTab, .label = "Open in New Tab"},
        {.id = 20, .label = "Add to Places"},
    };
    filemanager::groupFileMenuEntries(folderEntries, filemanager::FileMenuContext::Folder);
    TEST_CHECK(folderEntries.size() >= 3);
    TEST_CHECK(folderEntries[0].id == 10);
    TEST_CHECK(folderEntries[1].id == filemanager::menu_id::kOpenFolderInNewTab);
    TEST_CHECK(folderEntries[2].id == 60);

    // Places menu includes Open in New Tab right after Open for mounted Places & Wastebin, excludes
    // unmounted.
    std::vector<ContextMenuControlEntry> capturedPlaceMenu;
    manager.m_places.m_callbacks.onShowMenu =
        [&](std::vector<ContextMenuControlEntry> entries, float, float) {
          capturedPlaceMenu = std::move(entries);
        };
    filemanager::Place mountedPlace{
        .label = "Extra",
        .identity = "saved:extra",
        .path = extraPlaceDir,
        .mounted = true
    };
    manager.m_places.openPlaceMenu(mountedPlace, 10.0F, 10.0F);
    TEST_CHECK(capturedPlaceMenu.size() >= 2);
    TEST_CHECK(capturedPlaceMenu[0].id == 30);
    TEST_CHECK(capturedPlaceMenu[1].id == filemanager::menu_id::kPlaceOpenInNewTab);

    filemanager::Place trashPlace{
        .label = "Wastebin",
        .identity = "personal:trash",
        .path = "trash:/",
        .mounted = true,
        .personal = true
    };
    manager.m_places.openPlaceMenu(trashPlace, 10.0F, 10.0F);
    TEST_CHECK(
        findMenuEntry(capturedPlaceMenu, filemanager::menu_id::kPlaceOpenInNewTab)
        != capturedPlaceMenu.end()
    );

    filemanager::Place
        unmountedPlace{.label = "Unmounted", .identity = "drive:u", .path = {}, .mounted = false};
    manager.m_places.openPlaceMenu(unmountedPlace, 10.0F, 10.0F);
    TEST_CHECK(
        findMenuEntry(capturedPlaceMenu, filemanager::menu_id::kPlaceOpenInNewTab)
        == capturedPlaceMenu.end()
    );

    // Open in New Tab opens in foreground by default, and in background when kOpenTabsInBackground
    // is enabled.
    const filemanager::TabId firstId = manager.activeTab().id;
    manager.m_menus.setContextMenuTarget(subFolder);
    manager.activateContextMenuEntry({.id = filemanager::menu_id::kOpenFolderInNewTab});
    TEST_CHECK(manager.m_tabs.count() == 2);
    TEST_CHECK(manager.m_tabs.activeTabId() != firstId);
    TEST_CHECK(manager.activeSession().path() == subFolder);
    pumpUntil([&] { return !manager.activeSession().m_loading; });

    manager.activateContextMenuEntry({.id = filemanager::menu_id::kOpenTabsInBackground});
    TEST_CHECK(manager.m_openTabsInBackground);
    TEST_CHECK(manager.m_settings.openTabsInBackground());
    const auto viewAfter = manager.viewMenuEntries();
    TEST_CHECK(
        findMenuEntry(viewAfter, filemanager::menu_id::kOpenTabsInBackground)->toggleState == 1
    );

    TEST_CHECK(manager.activateTab(firstId));
    manager.m_places.m_placeMenuTarget = mountedPlace;
    manager.activateContextMenuEntry({.id = filemanager::menu_id::kPlaceOpenInNewTab});
    TEST_CHECK(manager.m_tabs.count() == 3);
    TEST_CHECK(manager.m_tabs.activeTabId() == firstId);
    TEST_CHECK(manager.m_tabs.tabs().back()->session.path() == extraPlaceDir);
    pumpMs(20);

    // Tab context menu enablement & actions.
    const auto menuForLast =
        manager.m_tabBar.tabContextMenuEntries(manager.m_tabs.tabs().back()->id);
    TEST_CHECK(findMenuEntry(menuForLast, filemanager::menu_id::kTabContextCloseOthers)->enabled);
    TEST_CHECK(!findMenuEntry(menuForLast, filemanager::menu_id::kTabContextCloseRight)->enabled);
    const auto menuForFirst = manager.m_tabBar.tabContextMenuEntries(firstId);
    TEST_CHECK(findMenuEntry(menuForFirst, filemanager::menu_id::kTabContextCloseRight)->enabled);

    manager.m_tabBar.m_contextMenuTabId = firstId;
    manager.activateContextMenuEntry({.id = filemanager::menu_id::kTabContextDuplicate});
    TEST_CHECK(manager.m_tabs.count() == 4);
    TEST_CHECK(manager.m_tabs.indexOf(manager.m_tabs.activeTabId()) == 1);
    pumpUntil([&] { return !manager.activeSession().m_loading; });

    manager.m_tabBar.m_contextMenuTabId = firstId;
    manager.activateContextMenuEntry({.id = filemanager::menu_id::kTabContextCloseRight});
    TEST_CHECK(manager.m_tabs.count() == 1);
    TEST_CHECK(
        !findMenuEntry(manager.fileMenuEntries(), filemanager::menu_id::kReopenClosedTab)->enabled
        == false
    );

    // Middle-click folder entry, Places row callback, and Tab hitArea (via dispatcher).
    const auto subIt =
        std::ranges::find(manager.activeSession().entries(), subFolder, &FileEntry::absPath);
    TEST_CHECK(subIt != manager.activeSession().entries().end());
    manager.activatePointerMiddleItem(
        static_cast<std::size_t>(subIt - manager.activeSession().entries().begin())
    );
    TEST_CHECK(manager.m_tabs.count() == 2);
    TEST_CHECK(manager.m_tabs.activeTabId() == firstId);

    const auto regIt =
        std::ranges::find(manager.activeSession().entries(), regularFile, &FileEntry::absPath);
    TEST_CHECK(regIt != manager.activeSession().entries().end());
    manager.activatePointerMiddleItem(
        static_cast<std::size_t>(regIt - manager.activeSession().entries().begin())
    );
    TEST_CHECK(manager.m_tabs.count() == 2); // Regular files do not open tabs on middle-click.

    if (manager.m_places.m_callbacks.onMiddleClickPlace) {
      manager.m_places.m_callbacks.onMiddleClickPlace(trashPlace);
      TEST_CHECK(manager.m_tabs.count() == 3);
      TEST_CHECK(manager.m_tabs.activeTabId() == firstId);
      TEST_CHECK(manager.m_tabs.tabs().back()->session.browsingTrash());
    }
    pumpMs(20);

    {
      TabScene scene(manager, 900.0F, 500.0F);
      TEST_CHECK(manager.m_tabBar.m_slots.size() == 3);
      const filemanager::TabId middleVictimId = manager.m_tabBar.m_slots[2].tabId;
      dispatchClick(manager.m_dispatcher, manager.m_tabBar.m_slots[2].hitArea, BTN_MIDDLE);
      TEST_CHECK(manager.m_tabs.count() == 2);
      TEST_CHECK(manager.m_tabs.findTab(middleVictimId) == nullptr);
      scene.relayout(manager, 900.0F, 500.0F);
      TEST_CHECK(manager.m_tabBar.m_slots.size() == 2);

      manager.setOpenTabsInBackground(false);
      manager.m_dispatcher.setSceneRoot(nullptr);
      manager.m_tabBar.detachUi();
    }
    manager.m_tabs.shutdownAll();
  }

  static void testTabBarDragReorderAndEscapeCancel(const std::filesystem::path& root) {
    const auto dirA = root / "drag_A";
    const auto dirB = root / "drag_B";
    const auto dirC = root / "drag_C";
    std::filesystem::create_directories(dirA);
    std::filesystem::create_directories(dirB);
    std::filesystem::create_directories(dirC);

    FileManager manager(dirA.string());
    pumpUntil([&] { return !manager.activeSession().m_loading; });
    const filemanager::TabId tabA = manager.activeTab().id;
    const filemanager::TabId tabB = manager.openFolderInNewTab(dirB, false);
    const filemanager::TabId tabC = manager.openFolderInNewTab(dirC, false);
    pumpMs(20);

    {
      TabScene scene(manager, 900.0F, 500.0F);
      TEST_CHECK(manager.m_tabBar.m_slots.size() == 3);
      const auto* slotA = manager.m_tabBar.m_slots[0].container;
      const auto* slotB = manager.m_tabBar.m_slots[1].container;
      const auto* slotC = manager.m_tabBar.m_slots[2].container;

      float ax = 0.0F, ay = 0.0F;
      Node::absolutePosition(slotA, ax, ay);
      const float startX = ax + 24.0F;
      const float startY = ay + slotA->height() * 0.5F;

      manager.m_dispatcher.pointerMotion(startX, startY, 1);
      manager.m_dispatcher.pointerButton(startX, startY, BTN_LEFT, true, 2, 10, false);
      TEST_CHECK(manager.m_tabBar.m_dragArmed);
      TEST_CHECK(!manager.m_tabBar.m_dragging);

      // Sub-threshold motion does not initiate reorder drag.
      TEST_CHECK(!manager.m_tabBar.handlePointer(
          PointerEvent{.type = PointerEvent::Type::Motion, .sx = startX + 3.0F, .sy = startY},
          startX + 3.0F,
          startY
      ));
      TEST_CHECK(!manager.m_tabBar.m_dragging);

      // Crossing 5 px threshold starts drag and shows insertion marker.
      float cx = 0.0F, cy = 0.0F;
      Node::absolutePosition(slotC, cx, cy);
      const float pastC = cx + slotC->width() * 0.75F;
      TEST_CHECK(manager.m_tabBar.handlePointer(
          PointerEvent{.type = PointerEvent::Type::Motion, .sx = pastC, .sy = startY},
          pastC,
          startY
      ));
      TEST_CHECK(manager.m_tabBar.m_dragging);
      TEST_CHECK(
          manager.m_tabBar.m_dropIndicator != nullptr && manager.m_tabBar.m_dropIndicator->visible()
      );

      // Pressing Escape cancels drag without reordering.
      manager.m_input.handleWindowKeyEvent(KeyboardEvent{.sym = XKB_KEY_Escape, .pressed = true});
      TEST_CHECK(!manager.m_tabBar.gestureActive());
      TEST_CHECK(!manager.m_tabBar.m_dropIndicator->visible());
      TEST_CHECK(manager.m_tabs.tabs()[0]->id == tabA);
      TEST_CHECK(manager.m_tabs.tabs()[1]->id == tabB);
      TEST_CHECK(manager.m_tabs.tabs()[2]->id == tabC);

      // Re-drag tabA past tabB's midpoint and release to commit [tabB, tabA, tabC].
      manager.m_dispatcher.pointerButton(startX, startY, BTN_LEFT, false, 3, 15, false);
      manager.m_dispatcher.pointerMotion(startX, startY, 4);
      manager.m_dispatcher.pointerButton(startX, startY, BTN_LEFT, true, 5, 20, false);
      TEST_CHECK(manager.m_tabBar.m_dragArmed);
      float bx = 0.0F, by = 0.0F;
      Node::absolutePosition(slotB, bx, by);
      const float pastB = bx + slotB->width() * 0.75F;
      TEST_CHECK(manager.m_tabBar.handlePointer(
          PointerEvent{.type = PointerEvent::Type::Motion, .sx = pastB, .sy = startY},
          pastB,
          startY
      ));
      TEST_CHECK(manager.m_tabBar.m_dragging);
      TEST_CHECK(manager.m_tabBar.handlePointer(
          PointerEvent{
              .type = PointerEvent::Type::Button,
              .sx = pastB,
              .sy = startY,
              .button = BTN_LEFT,
              .pressed = false
          },
          pastB,
          startY
      ));
      TEST_CHECK(!manager.m_tabBar.gestureActive());
      TEST_CHECK(manager.m_tabs.tabs()[0]->id == tabB);
      TEST_CHECK(manager.m_tabs.tabs()[1]->id == tabA);
      TEST_CHECK(manager.m_tabs.tabs()[2]->id == tabC);

      manager.m_dispatcher.setSceneRoot(nullptr);
      manager.m_tabBar.detachUi();
    }
    manager.m_tabs.shutdownAll();
  }

  static void testTabSwitchingAfterFileAndPlacesClicks(const std::filesystem::path& work) {
    const std::filesystem::path dirA = work / "tab-click-a";
    const std::filesystem::path dirB = work / "tab-click-b";
    std::filesystem::create_directories(dirA);
    std::filesystem::create_directories(dirB);
    {
      std::ofstream out(dirA / "alpha.txt");
      out << "a";
    }
    {
      std::ofstream out(dirB / "beta.txt");
      out << "b";
    }

    FileManager manager(FileManager::StartupOptions{.explicitPath = dirA});
    manager.activeTab().session.navigateLocation(dirA, false);
    pumpUntil([&] { return !manager.activeSession().m_loading; });

    const auto tabA = manager.activeTab().id;
    const auto tabB = manager.openFolderInNewTab(dirB, false);
    TEST_CHECK(tabB != filemanager::kInvalidTabId);
    TEST_CHECK(manager.activeTab().id == tabA);
    pumpUntil([&] { return !manager.m_tabs.findTab(tabB)->session.loading(); });

    StubRenderer renderer;
    auto root = std::make_unique<Flex>();
    root->setDirection(FlexDirection::Horizontal);
    root->setAlign(FlexAlign::Stretch);

    auto placesScroll = std::make_unique<ScrollView>();
    placesScroll->setMinWidth(180.0F);
    placesScroll->setMaxWidth(180.0F);
    auto* placesScrollPtr = placesScroll.get();
    auto* placesContent = placesScroll->content();
    placesContent->setAlign(FlexAlign::Stretch);
    root->addChild(std::move(placesScroll));
    manager.m_places.attachUi(placesScrollPtr, placesContent);
    manager.m_places.rebuild();

    auto mainPane = std::make_unique<Flex>();
    mainPane->setDirection(FlexDirection::Vertical);
    mainPane->setAlign(FlexAlign::Stretch);
    mainPane->setFlexGrow(1.0F);
    mainPane->addChild(manager.m_tabBar.buildUi());
    manager.m_workspace.buildSplitWorkspace(*mainPane);
    root->addChild(std::move(mainPane));

    const auto cleanup = nythera::test::makeScopeExit([&] {
      manager.m_dispatcher.setSceneRoot(nullptr);
      manager.m_workspace.detachSplitWorkspace();
      manager.m_places.detachUi();
      manager.m_tabBar.detachUi();
      manager.m_tabs.shutdownAll();
    });

    manager.m_workspace.setPaneAdapterRenderers(&renderer);
    manager.m_dispatcher.setSceneRoot(root.get());
    auto relayout = [&] {
      (void)manager.m_tabBar.rebuildIfDirty();
      root->setSize(1000.0F, 600.0F);
      root->layout(renderer);
      manager.m_tabBar.syncLayout(renderer);
      manager.m_workspace.syncSplitLayout(renderer);
    };
    relayout();

    auto sendWindowPointer = [&](const PointerEvent& event) {
      const auto x = static_cast<float>(event.sx);
      const auto y = static_cast<float>(event.sy);
      if (manager.m_transfers.isDraggingFiles()
          && manager.m_transfers.handleFileDragPointer(event, x, y))
        return;
      if (manager.m_tabBar.handlePointer(event, x, y))
        return;
      if (manager.m_workspace.handleSplitPointer(event, x, y))
        return;
      if (manager.m_places.handleActiveReorderPointer(event, x, y, 1))
        return;
      if (manager.m_transfers.handleFileDragPointer(event, x, y))
        return;
      if (manager.m_places.tryBeginReorderPress(event, x, y))
        return;
      if (event.type == PointerEvent::Type::Button
          && event.button == BTN_LEFT
          && event.pressed
          && manager.m_selection.handleDragPressSelection(x, y, event.serial))
        return;
      switch (event.type) {
      case PointerEvent::Type::Motion:
        manager.m_dispatcher.pointerMotion(x, y, event.serial);
        break;
      case PointerEvent::Type::Button:
        manager.m_dispatcher
            .pointerButton(x, y, event.button, event.pressed, event.serial, event.time, false);
        break;
      default:
        break;
      }
    };

    auto clickAt = [&](float x, float y, std::uint32_t& serial, std::uint32_t& time) {
      sendWindowPointer(
          PointerEvent{.type = PointerEvent::Type::Motion, .serial = serial++, .sx = x, .sy = y}
      );
      sendWindowPointer(
          PointerEvent{
              .type = PointerEvent::Type::Button,
              .serial = serial++,
              .sx = x,
              .sy = y,
              .time = time++,
              .button = BTN_LEFT,
              .pressed = true
          }
      );
      sendWindowPointer(
          PointerEvent{
              .type = PointerEvent::Type::Button,
              .serial = serial++,
              .sx = x,
              .sy = y,
              .time = time++,
              .button = BTN_LEFT,
              .pressed = false
          }
      );
    };

    std::uint32_t serial = 1;
    std::uint32_t time = 100;

    // Step 2: Click a file in active tabA.
    float gx = 0.0F, gy = 0.0F;
    Node::absolutePosition(manager.m_workspace.activeGrid(), gx, gy);
    clickAt(gx + 40.0F, gy + 16.0F, serial, time);
    relayout();

    // Step 3: Click inactive tabB -> must activate on the very first click.
    TEST_CHECK(manager.m_tabBar.m_slots.size() == 2);
    auto* slotB = manager.m_tabBar.m_slots[1].hitArea;
    float bx = 0.0F, by = 0.0F;
    Node::absolutePosition(slotB, bx, by);
    const float tx = bx + slotB->width() * 0.5F;
    const float ty = by + slotB->height() * 0.5F;
    clickAt(tx, ty, serial, time);
    TEST_CHECK(manager.activeTab().id == tabB);
    relayout();

    // Step 5: Click an item in the Places sidebar.
    if (!manager.m_places.m_placeRows.empty()) {
      float px = 0.0F, py = 0.0F;
      Node::absolutePosition(manager.m_places.m_placeRows.front().first, px, py);
      clickAt(px + 20.0F, py + 10.0F, serial, time);
      relayout();
    }

    // Step 6: Click inactive tabA -> must activate on the very first click.
    auto* slotA = manager.m_tabBar.m_slots[0].hitArea;
    float ax = 0.0F, ay = 0.0F;
    Node::absolutePosition(slotA, ax, ay);
    const float tax = ax + slotA->width() * 0.5F;
    const float tay = ay + slotA->height() * 0.5F;
    clickAt(tax, tay, serial, time);
    TEST_CHECK(manager.activeTab().id == tabA);

    // Rapid consecutive tab clicks without intermediate relayout.
    auto* slotBRapid = manager.m_tabBar.m_slots[1].hitArea;
    float bRx = 0.0F, bRy = 0.0F;
    Node::absolutePosition(slotBRapid, bRx, bRy);
    const float tbx = bRx + slotBRapid->width() * 0.5F;
    const float tby = bRy + slotBRapid->height() * 0.5F;
    clickAt(tbx, tby, serial, time);
    TEST_CHECK(manager.activeTab().id == tabB);
    clickAt(tax, tay, serial, time);
    TEST_CHECK(manager.activeTab().id == tabA);
    clickAt(tbx, tby, serial, time);
    TEST_CHECK(manager.activeTab().id == tabB);

    // And with relayout between switches.
    relayout();
    auto* slotA2 = manager.m_tabBar.m_slots[0].hitArea;
    Node::absolutePosition(slotA2, ax, ay);
    clickAt(ax + slotA2->width() * 0.5F, ay + slotA2->height() * 0.5F, serial, time);
    TEST_CHECK(manager.activeTab().id == tabA);
  }
};

int main(int argc, char** argv) {
  return nythera::test::runTest([&] {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-filemanager-tabs"});
    const auto& work = env.work();

    if (argc == 2 && std::string_view(argv[1]) == "--network-status") {
      FileManagerTestAccess::testNetworkStatus(work);
      FileManagerTestAccess::testTransferReportActions(work);
      FileManagerTestAccess::testNetworkDestinationOwnership(work);
      return;
    }

    if (argc == 2 && std::string_view(argv[1]) == "--address-bar") {
      FileManagerTestAccess::testFilledSelectionContrast(work);
      FileManagerTestAccess::testPrecisionAddressBar(work);
      FileManagerTestAccess::testAddressBarTrailReveal(work);
      FileManagerTestAccess::testAddressBarMenuController(work);
      FileManagerTestAccess::testTabKeyboardShortcutsAndEditingCancellation(work);
#ifdef NYTHERA_FILES_ARCHIVES
      FileManagerTestAccess::testArchiveNavigationAndExport(work);
#endif
      return;
    }

    if (argc == 2 && std::string_view(argv[1]) == "--picker-address-bar") {
      FileManagerTestAccess::testPickerAddressBarPreferences(work);
      return;
    }

    FileManagerTestAccess::testPatternSelection(work);
    FileManagerTestAccess::testPatternSelectionLifecycle(work);
    FileManagerTestAccess::testIndependentTabStateAndColumns(work);
    FileManagerTestAccess::testLifecycleDuplicateReorderAndBoundedClosedHistory(work);
    FileManagerTestAccess::testWindowTitleAndSanitization(work);
    FileManagerTestAccess::testStaleAsyncCallbackIsolationSameGeneration(work);
    FileManagerTestAccess::testCloseDuringEnumAndActiveOperationCutConsumption(work);
    FileManagerTestAccess::testSwitchCancelsTransientGestures(work);
    FileManagerTestAccess::testCrossTabCopyPasteAndReveal(work);
#ifdef NYTHERA_FILES_ARCHIVES
    FileManagerTestAccess::testArchiveNavigationAndExport(work);
#endif
    FileManagerTestAccess::testSameDirectoryTabsMonitorDirtyAndCreateIsolation(work);
    FileManagerTestAccess::testWastebinDirtyCoherence(env);
    FileManagerTestAccess::testInactiveMountRemovalRedirectsMatchingTabs(work);
    FileManagerTestAccess::testBackgroundFolderCountPausePreservesCompletedCache(work);
    FileManagerTestAccess::testLastTabCloseQuitSafeguard(work);
    FileManagerTestAccess::testMultiTabWindowShutdownDrainsActiveTransfer(work);
    FileManagerTestAccess::testTabBarVisibilityAndAlwaysShow(work);
    FileManagerTestAccess::testTabBarNarrowOverflowAndScrollIntoView(work);
    FileManagerTestAccess::testTabBarThemeColors(work);
    FileManagerTestAccess::testTabKeyboardShortcutsAndEditingCancellation(work);
    FileManagerTestAccess::testTabMenusFolderPlacesMiddleClickAndBackgroundSetting(work);
    FileManagerTestAccess::testTabBarDragReorderAndEscapeCancel(work);
    FileManagerTestAccess::testTabSwitchingAfterFileAndPlacesClicks(work);
  });
}

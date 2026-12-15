#include "config/config_service.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/navigation/address_bar.h"
#include "filemanager/navigation/address_bar_menu_controller.h"
#include "filemanager/picker/address_bar_preferences.h"
#include "filemanager/views/file_view_items.h"
#include "render/animation/motion_service.h"
#include "render/scene/glyph_node.h"
#include "render/scene/input_dispatcher.h"
#include "test_isolation.h"
#include "test_main_context.h"
#include "test_renderer_stub.h"
#include "ui/controls/action_reveal.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/glyph.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <ranges>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace {
  using filemanager::test::StubRenderer;
  using nythera::test::pumpMs;
  using nythera::test::pumpUntil;

  void testFilledSelectionContrast(const std::filesystem::path& root) {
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

  void testPickerAddressBarPreferences(const std::filesystem::path& root) {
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

  void testPrecisionAddressBar(const std::filesystem::path& root) {
    const auto parent = root / "address-bar";
    const auto current = parent / (std::string(95, 'a') + 'g');
    std::filesystem::create_directories(current);
    std::filesystem::create_directories(parent / "sibling");
    std::filesystem::create_directories(parent / ".hidden");
    TEST_CHECK(std::ofstream(parent / "regular-file") << "not a directory");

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
    TEST_CHECK(!bar.hasBackgroundFill() && !bar.editor().visible() && bar.height() > 0.0F);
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
        rail.height() > 0.0F && rail.style().fill == colorForRole(ColorRole::OutlineVariant)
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

  void testAddressBarTrailReveal(const std::filesystem::path& root) {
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
          TEST_CHECK(decorations.front()->x() == 0.0F && decorations.front()->height() > 0.0F);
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

  void testAddressBarMenuController(const std::filesystem::path& root) {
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

} // namespace

int main(int argc, char** argv) {
  return nythera::test::runTest([&] {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-address-bar"});
    const auto& work = env.work();
    if (argc == 2 && std::string_view(argv[1]) == "--picker") {
      testPickerAddressBarPreferences(work);
      return;
    }
    TEST_CHECK(argc == 1);
    testFilledSelectionContrast(work);
    testPrecisionAddressBar(work);
    testAddressBarTrailReveal(work);
    testAddressBarMenuController(work);
  });
}

#include "config/color_spec.h"
#include "core/input/keybind_matcher.h"
#include "core/log_file.h"
#include "filemanager/app/file_manager.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/config/inherited_preferences.h"
#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/settings/settings_category.h"
#include "filemanager/settings/settings_pages.h"
#include "filemanager/settings/settings_window.h"
#include "filemanager/views/file_list_columns.h"
#include "filemanager/views/view_columns.h"
#include "render/animation/animation_manager.h"
#include "render/core/renderer.h"
#include "render/core/texture_manager.h"
#include "render/render_context.h"
#include "render/scene/node.h"
#include "test_isolation.h"
#include "test_wrapping_renderer.h"
#include "ui/controls/button.h"
#include "ui/controls/color_picker.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/select.h"
#include "ui/controls/slider.h"
#include "ui/controls/standard_toggle.h"
#include "ui/controls/stepper.h"
#include "ui/style.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace {
  namespace fs = std::filesystem;
  using namespace filemanager;

  using filemanager::test::WrappingRenderer;

  void writeText(const fs::path& path, std::string_view content) {
    fs::create_directories(path.parent_path());
    std::ofstream stream(path);
    TEST_CHECK(stream << content);
  }

  std::string readText(const fs::path& path) {
    std::ifstream stream(path);
    TEST_CHECK(stream);
    return {std::istreambuf_iterator<char>(stream), {}};
  }

  bool dispatchSettings(FileManagerSettings& settings, int timeoutMs = 200) {
    std::vector<pollfd> fds;
    const auto start = settings.addPollFds(fds);
    TEST_CHECK(fds.size() == 1);
    const auto ready = ::poll(fds.data(), fds.size(), timeoutMs);
    TEST_CHECK(ready >= 0);
    if (ready > 0)
      settings.dispatch(fds, start);
    return ready > 0;
  }

  template <typename T> void collectNodes(const Node* root, std::vector<const T*>& out) {
    if (root == nullptr)
      return;
    if (const auto* match = dynamic_cast<const T*>(root))
      out.push_back(match);
    for (const auto& child : root->children())
      collectNodes(child.get(), out);
  }

  Select* paletteRoleSelect(const Node& page, std::string_view role) {
    std::vector<const Select*> selects;
    collectNodes(&page, selects);
    const auto key = "palette-colour:theme:colors:" + std::string(role);
    const auto select = std::ranges::find_if(selects, [&](const Select* node) {
      return std::ranges::any_of(node->children(), [&](const auto& child) {
        const auto* area = dynamic_cast<const InputArea*>(child.get());
        return area && area->tabFocusKey() == key;
      });
    });
    return select == selects.end() ? nullptr : const_cast<Select*>(*select);
  }

} // namespace

class FileManagerTestAccess {
public:
  static void checkHeaderHitAreas(SettingsWindow& window) {
    const auto areaAtCenter = [&](const Node* node) {
      float x = 0.0F, y = 0.0F;
      Node::mapToScene(node, node->width() * 0.5F, node->height() * 0.5F, x, y);
      return window.m_window.input().inputAreaAt(x, y);
    };
    std::vector<const Label*> titles;
    collectNodes(window.m_headerRow, titles);
    TEST_CHECK(!titles.empty());
    Node* headerNode = window.m_headerRow;
    float x = 0.0F, y = 0.0F;
    Node::mapToScene(
        titles.front(),
        titles.front()->width() * 0.5F,
        titles.front()->height() * 0.5F,
        x,
        y
    );
    TEST_CHECK(ui::isPointInDetachedHeader(std::span(&headerNode, 1), x, y));
    TEST_CHECK(areaAtCenter(titles.front()) == nullptr);

    const auto* filter = window.m_window.input().firstTabFocusUnder(window.m_modifiedFilter);
    TEST_CHECK(filter && areaAtCenter(filter) == filter);
    std::vector<const Button*> buttons;
    collectNodes(window.m_headerRow, buttons);
    TEST_CHECK(!buttons.empty());
    for (const auto* button : buttons)
      TEST_CHECK(areaAtCenter(button) == button->inputArea());
  }

  static void runWindowAndCategoryTests() {
    const nythera::test::ScopedTestEnv env({.prefix = "files-settings-window"});
    // Standalone operation without Nythera Shell config installed or running
    filemanager::InheritedPreferences shellConfig;
    FileManagerSettings windowA(shellConfig);
    FileManagerSettings windowB(shellConfig);
    FilesRuntimeState runtimeState;

    WaylandConnection wayland;
    RenderContext renderContext;
    WrappingRenderer renderer;

    int prefCallbacks = 0;
    int searchCallbacks = 0;
    SettingsWindow win(
        wayland,
        renderContext,
        shellConfig,
        windowA,
        runtimeState,
        {
            .onPreferencesChanged = [&](const toml::table&) { ++prefCallbacks; },
            .onSearchSettingsChanged = [&](const SearchSettings&) { ++searchCallbacks; },
        }
    );

    // Sidebar names remain discoverable, but their count and order are implementation details.
    const std::array<std::string_view, 11> expectedLabels{
        "General",
        "Appearance",
        "Navigation",
        "Files & Folders",
        "File Picker",
        "Search",
        "Integrations",
        "Customisation",
        "Shortcuts",
        "Advanced",
        "Maintenance",
    };
    win.buildSceneForTesting(renderer, 860, 620);
    TEST_CHECK(win.m_sidebar != nullptr);
    TEST_CHECK(win.m_headerRow != nullptr);
    float sidebarX = 0.0F;
    float sidebarY = 0.0F;
    float headerX = 0.0F;
    float headerY = 0.0F;
    Node::absolutePosition(win.m_sidebar, sidebarX, sidebarY);
    Node::absolutePosition(win.m_headerRow, headerX, headerY);
    TEST_CHECK(sidebarY >= 0.0F);
    TEST_CHECK(win.m_sidebar->height() > 0.0F);
    TEST_CHECK(headerX >= sidebarX + win.m_sidebar->width());
    checkHeaderHitAreas(win);

    std::vector<const Button*> sidebarButtons;
    collectNodes(win.m_sidebar, sidebarButtons);
    const auto buttonText = [](const Button* b) -> std::string_view {
      return b->label() != nullptr ? std::string_view(b->label()->text()) : std::string_view{};
    };
    for (const auto expected : expectedLabels) {
      TEST_CHECK(std::ranges::any_of(sidebarButtons, [&](const Button* b) {
        return buttonText(b) == expected;
      }));
    }
    TEST_CHECK(std::ranges::none_of(sidebarButtons, [&](const Button* b) {
      return buttonText(b) == "About";
    }));

    // A frame between press and release must keep the same capture and activate the row.
    const auto appearance = std::ranges::find_if(sidebarButtons, [&](const Button* button) {
      return buttonText(button) == "Appearance";
    });
    TEST_CHECK(appearance != sidebarButtons.end());
    float x = 0.F, y = 0.F;
    Node::absolutePosition(*appearance, x, y);
    x += (*appearance)->width() / 2.F;
    y += (*appearance)->height() / 2.F;
    win.m_window.input().pointerEnter(x, y, 1);
    TEST_CHECK(win.m_window.input().pointerButton(x, y, BTN_LEFT, true, 1, 1, false));
    TEST_CHECK(win.m_window.input().pointerCaptured());
    const float contentWidth = win.m_contentScroll->width();
    win.updateScene(renderer, 860, 620);
    TEST_CHECK(win.m_contentScroll->width() == contentWidth);
    win.updateScene(renderer, 862, 622);
    TEST_CHECK(win.m_contentScroll->width() >= contentWidth);
    TEST_CHECK(win.m_window.input().pointerCaptured());
    TEST_CHECK(win.m_window.input().pointerButton(x, y, BTN_LEFT, false, 2, 2, false));
    TEST_CHECK(win.selectedCategory() == SettingsCategory::Appearance);

    // Build every category page in standalone mode (no Shell config)
    for (const auto& desc : kSettingsCategories) {
      win.selectCategory(desc.category);
      win.buildSceneForTesting(renderer, 860, 620);
      TEST_CHECK(win.m_root != nullptr);
    }

    // 2. Automatic saving, live callback, and multi-window consistency
    TEST_CHECK(win.mutatePreferences([](FileManagerSettings& s) {
      return s.setTransparencyMode(PanelTransparencyMode::Glass)
          && s.setShowApplicationMenuBar(false)
          && s.setAlwaysShowTabBar(true)
          && s.setOpenTabsInBackground(true)
          && s.setPreviewMode(PreviewMode::Information)
          && s.setThumbnailPolicy(ThumbnailPolicy::All)
          && s.setThumbnailMaxFileMiB(32)
          && s.setFzfSearchEnabled(false)
          && s.setSearchDefaultMode(SearchMode::Fuzzy)
          && s.setAvoidRedundantExtractionFolders(false)
          && s.setReadlineShortcuts(true)
          && s.setAdminInactivityTimeoutSeconds(1800)
          && s.setThumbnailCacheMiB(2048)
          && s.setStartupLocation(StartupLocation::Last)
          && s.setAddressBarMode(AddressBarMode::FullPath)
          && s.setAddressBarStyle(AddressBarStyle::ChevronSegments)
          && s.setThemeColorOverride(ColorRole::Primary, rgba(1.F, 0.F, 0.F, 1.F));
    }));
    TEST_CHECK(prefCallbacks == 1);
    const auto excluded = env.work() / "excluded";
    CustomSearch profile;
    profile.name = "Work";
    profile.included.emplace_back(env.work());
    TEST_CHECK(win.mutateSearchPreferences([&](FileManagerSettings& s) {
      SearchLocations exclusions;
      exclusions.emplace_back(excluded);
      return s.saveSearchExclusions(exclusions) && s.editCustomSearch(std::nullopt, profile);
    }));
    TEST_CHECK(searchCallbacks == 1);

    TEST_CHECK(windowB.reload());
    TEST_CHECK(windowB.transparencyMode() == PanelTransparencyMode::Glass);
    TEST_CHECK(!windowB.showApplicationMenuBar());
    TEST_CHECK(windowB.alwaysShowTabBar());
    TEST_CHECK(windowB.openTabsInBackground());
    TEST_CHECK(windowB.previewMode() == PreviewMode::Information);
    TEST_CHECK(windowB.thumbnailPolicy() == ThumbnailPolicy::All);
    TEST_CHECK(windowB.thumbnailMaxFileMiB() == 32);
    TEST_CHECK(!windowB.fzfSearchEnabled());
    TEST_CHECK(windowB.searchDefaultMode() == SearchMode::Fuzzy);
    TEST_CHECK(!windowB.avoidRedundantExtractionFolders());
    TEST_CHECK(windowB.readlineShortcuts());
    TEST_CHECK(windowB.adminInactivityTimeoutSeconds() == 1800);
    TEST_CHECK(windowB.thumbnailCacheMiB() == 2048);
    TEST_CHECK(windowB.searchSettings().exclusions == SearchLocations{excluded});
    TEST_CHECK(windowB.startupLocation() == StartupLocation::Last);
    TEST_CHECK(windowB.addressBarMode() == AddressBarMode::FullPath);
    TEST_CHECK(windowB.addressBarStyle() == AddressBarStyle::ChevronSegments);
    TEST_CHECK(windowB.themeColorOverride(ColorRole::Primary) == rgba(1.F, 0.F, 0.F, 1.F));
    TEST_CHECK(windowB.searchSettings().profiles.size() == 1);

    // 3. External configuration reload reflects in SettingsWindow
    const auto filesDir = env.config() / "nythera/files";
    {
      auto text = readText(filesDir / "config.toml");
      const auto pos = text.find("always_show_tab_bar = true");
      TEST_CHECK(pos != std::string::npos);
      text.replace(pos, sizeof("always_show_tab_bar = true") - 1, "always_show_tab_bar = false");
      writeText(filesDir / "config.toml", text);
    }
    TEST_CHECK(dispatchSettings(windowA));
    TEST_CHECK(!windowA.alwaysShowTabBar());
    win.selectCategory(SettingsCategory::Navigation);
    win.buildSceneForTesting(renderer, 860, 620);
    std::vector<const StandardToggle*> toggles;
    collectNodes(win.m_contentScroll, toggles);
    TEST_CHECK(toggles.size() == 9);
    TEST_CHECK(!toggles[0]->checked());
    TEST_CHECK(toggles[1]->checked());

    // 4. Failed configuration write & rollback: UI must remain consistent with persisted state
    TEST_CHECK(!win.mutatePreferences([](FileManagerSettings& s) {
      return s.setThumbnailMaxFileMiB(999);
    }));
    TEST_CHECK(win.m_statusIsError);
    TEST_CHECK(!win.m_statusMessage.empty());
    TEST_CHECK(windowA.thumbnailMaxFileMiB() == 32);
    win.selectCategory(SettingsCategory::FilesAndFolders);
    win.buildSceneForTesting(renderer, 860, 620);
    std::vector<const Stepper*> steppers;
    collectNodes(win.m_contentScroll, steppers);
    TEST_CHECK(std::ranges::any_of(steppers, [](const auto* stepper) {
      return stepper->value() == 32;
    }));
  }

  static void runResetWithIncludesAndSymlinksTest() {
    const nythera::test::ScopedTestEnv env({.prefix = "files-settings-reset"});
    const auto filesDir = env.config() / "nythera/files";
    TEST_CHECK(fs::create_directories(filesDir));
    const auto external = env.work() / "shared-prefs.toml";
    const auto linkPath = filesDir / "shared-link";
    fs::create_symlink(external, linkPath);

    writeText(filesDir / "config.toml", "[include]\nfiles = ['shared-link']\n");
    writeText(
        external,
        "# keep this comment\n"
        "[files]\n"
        "always_show_tab_bar = true\n"
        "open_tabs_in_background = true\n"
        "show_hidden = true\n"
        "avoid_redundant_extraction_folders = false\n"
        "[files.saved_places.home]\n"
        "path = '"
            + env.home().string()
            + "'\n"
              "label = 'Home'\n"
    );
    writeText(filesDir / "theme.toml", "[theme]\ntransparency_mode = 'glass'\n");

    filemanager::InheritedPreferences shellConfig;
    FileManagerSettings settings(shellConfig);
    FilesRuntimeState runtimeState;
    TEST_CHECK(runtimeState.saveSidebarWidth(240.0F));
    TEST_CHECK(runtimeState.saveSettingsWindowSize(900, 680));

    WaylandConnection wayland;
    RenderContext renderContext;
    WrappingRenderer renderer;
    SettingsWindow win(wayland, renderContext, shellConfig, settings, runtimeState, {});

    TEST_CHECK(settings.setAddressBarMode(AddressBarMode::FullPath));
    TEST_CHECK(settings.setAddressBarStyle(AddressBarStyle::ChevronSegments));
    TEST_CHECK(settings.setStartupLocation(StartupLocation::Last));
    TEST_CHECK(settings.setThemeColorOverride(ColorRole::Primary, rgba(1.F, 0.F, 0.F, 1.F)));

    // Page reset on Navigation (2-step confirm)
    win.selectCategory(SettingsCategory::Navigation);
    win.resetCurrentPage();
    TEST_CHECK(win.m_confirmingPageReset);
    TEST_CHECK(settings.alwaysShowTabBar());
    win.resetCurrentPage();
    TEST_CHECK(!win.m_confirmingPageReset);
    TEST_CHECK(!settings.alwaysShowTabBar());
    TEST_CHECK(!settings.openTabsInBackground());
    TEST_CHECK(settings.addressBarMode() == AddressBarMode::Breadcrumbs);
    TEST_CHECK(settings.addressBarStyle() == AddressBarStyle::Precision);
    TEST_CHECK(settings.startupLocation() == StartupLocation::Last);
    // Other categories, comments, symlink, saved_places, and runtime state remain intact
    TEST_CHECK(settings.loadFileView().showHidden);
    TEST_CHECK(!settings.avoidRedundantExtractionFolders());
    TEST_CHECK(settings.transparencyMode() == PanelTransparencyMode::Glass);
    TEST_CHECK(fs::is_symlink(linkPath));
    TEST_CHECK(readText(external).contains("# keep this comment"));
    TEST_CHECK(settings.loadSavedPlaces().size() == 1);
    TEST_CHECK(runtimeState.loadSidebarWidth(0.0F, 100.0F, 500.0F) == 240.0F);
    TEST_CHECK(runtimeState.loadSettingsWindowSize() == std::pair{900U, 680U});

    // Global reset (2-step confirm)
    win.resetAllPreferences();
    TEST_CHECK(win.m_confirmingGlobalReset);
    win.resetAllPreferences();
    TEST_CHECK(!win.m_confirmingGlobalReset);
    TEST_CHECK(!settings.loadFileView().showHidden);
    TEST_CHECK(settings.avoidRedundantExtractionFolders());
    TEST_CHECK(settings.transparencyMode() == PanelTransparencyMode::Solid);
    TEST_CHECK(settings.startupLocation() == StartupLocation::Home);
    TEST_CHECK(settings.themeColorOverrides().empty());
    TEST_CHECK(fs::is_symlink(linkPath));
    TEST_CHECK(readText(external).contains("# keep this comment"));
    TEST_CHECK(settings.loadSavedPlaces().size() == 1);
    TEST_CHECK(runtimeState.loadSidebarWidth(0.0F, 100.0F, 500.0F) == 240.0F);
    TEST_CHECK(runtimeState.loadSettingsWindowSize() == std::pair{900U, 680U});
  }

  static void runColourEditorTests() {
    const nythera::test::ScopedTestEnv env({.prefix = "files-colour-editor"});
    filemanager::InheritedPreferences shellConfig;
    FileManagerSettings settings(shellConfig);
    FilesRuntimeState runtimeState;
    const auto themeFile = env.work() / "custom-palette.json";
    TEST_CHECK(settings.setThemeFile(themeFile));
    TEST_CHECK(settings.setInheritShellTheme(false));
    TEST_CHECK(settings.setBrandingMode(BrandingMode::Compact));
    TEST_CHECK(settings.setThemeColorOverride(ColorRole::Shadow, hex("#AE828180")));

    WaylandConnection wayland;
    RenderContext renderContext;
    WrappingRenderer renderer;
    std::optional<Color> pickerInitial;
    SettingsWindow window(
        wayland,
        renderContext,
        shellConfig,
        settings,
        runtimeState,
        {.onPickColor = [&](const std::string& title, Color initial, const auto&) {
          TEST_CHECK(title == "Edit Primary");
          pickerInitial = initial;
        }}
    );
    window.selectCategory(SettingsCategory::Appearance);
    const auto rebuild = [&] { window.buildSceneForTesting(renderer, 860, 620); };
    rebuild();

    std::vector<const ScrollView*> scrolls;
    collectNodes(window.m_contentScroll, scrolls);
    TEST_CHECK(scrolls.size() == 1);

    for (const auto& entry : kColorRoleTokens) {
      const auto* select = paletteRoleSelect(*window.m_contentScroll, entry.token);
      TEST_CHECK(select);
      const auto overrideColor = settings.themeColorOverride(entry.role);
      const auto expected = overrideColor ? colorSpecToConfigString(fixedColorSpec(*overrideColor))
                                          : std::string(entry.token);
      TEST_CHECK(select->selectedText() == expected);
    }

    const auto primarySelect = [&] {
      auto* select = paletteRoleSelect(*window.m_contentScroll, "primary");
      TEST_CHECK(select);
      return select;
    };
    const auto activate = [&](const Node& scope, std::string_view label) {
      std::vector<const Button*> scopedButtons;
      collectNodes(&scope, scopedButtons);
      const auto it = std::ranges::find_if(scopedButtons, [label](const Button* button) {
        return button->label() && button->label()->text() == label;
      });
      TEST_CHECK(it != scopedButtons.end() && (*it)->enabled());
      window.m_window.input().setFocus((*it)->inputArea());
      window.m_window.input().keyEvent(XKB_KEY_space, 0, 0, true);
    };
    float initialX = 0.F, ignoredY = 0.F;
    Node::absolutePosition(primarySelect(), initialX, ignoredY);
    const auto selectCustom = [&] {
      auto* select = primarySelect();
      const auto original = std::string(select->selectedText());
      // An existing fixed colour adds a swatched value before Custom.
      select->setSelectedIndex(kColorRoleTokens.size() + (original.starts_with('#') ? 1U : 0U));
      TEST_CHECK(select->selectedText() == original);
    };
    selectCustom();
    TEST_CHECK(pickerInitial == colorForRole(ColorRole::Primary));
    TEST_CHECK(!settings.themeColorOverride(ColorRole::Primary));

    const auto* const secondary =
        std::ranges::find(kColorRoleTokens, ColorRole::Secondary, &ColorRoleToken::role);
    TEST_CHECK(secondary != kColorRoleTokens.end());
    const auto expected = colorForRole(ColorRole::Secondary);
    primarySelect()->setSelectedIndex(
        static_cast<std::size_t>(secondary - kColorRoleTokens.begin())
    );
    TEST_CHECK(!window.m_statusIsError);
    rebuild();
    auto* modified = primarySelect();
    float modifiedX = 0.F;
    Node::absolutePosition(modified, modifiedX, ignoredY);
    TEST_CHECK(modifiedX == initialX);
    const auto stored = settings.themeColorOverride(ColorRole::Primary);
    TEST_CHECK(stored && formatRgbaHex(*stored) == formatRgbaHex(expected));
    TEST_CHECK(modified->selectedText() == colorSpecToConfigString(fixedColorSpec(*stored)));
    selectCustom();
    TEST_CHECK(pickerInitial == *stored);

    const auto* roleRow = modified->parent()->parent();
    activate(*roleRow, "Reset");
    TEST_CHECK(!settings.themeColorOverride(ColorRole::Primary));
    TEST_CHECK(settings.themeColorOverride(ColorRole::Shadow).has_value());
    rebuild();
    TEST_CHECK(primarySelect()->selectedText() == "primary");
    activate(*window.m_contentScroll, "Reset all colours");
    TEST_CHECK(settings.themeColorOverrides().empty());

    FileManagerSettings reopened(shellConfig);
    TEST_CHECK(reopened.themeColorOverrides().empty());
    TEST_CHECK(reopened.themeFile() == themeFile);
    TEST_CHECK(!reopened.inheritShellTheme());
    TEST_CHECK(reopened.brandingMode() == BrandingMode::Compact);

    // Shared colour override disclosure headers accept BTN_LEFT, default to expanded,
    // toggle collapse/expansion, and persist across rebuilds and reopened windows.
    {
      WaylandConnection wayland;
      RenderContext renderContext;
      WrappingRenderer renderer;
      SettingsWindow win(wayland, renderContext, shellConfig, reopened, runtimeState, {});
      win.selectCategory(filemanager::SettingsCategory::Appearance);
      win.buildSceneForTesting(renderer, 860, 620);

      struct DisclosureGroup {
        InputArea* hit = nullptr;
        Flex* body = nullptr;
      };
      const auto findColorGroup = [&](std::string_view title) -> DisclosureGroup {
        std::vector<const Label*> labels;
        collectNodes(win.m_contentScroll, labels);
        for (const auto* label : labels) {
          if (label->text() != title)
            continue;
          const auto* header = label->parent();
          const auto* clickable = header ? header->parent() : nullptr;
          const auto* wrapper = clickable ? clickable->parent() : nullptr;
          const auto* cardBody = wrapper ? wrapper->parent() : nullptr;
          if (!clickable || !wrapper || !cardBody)
            continue;
          InputArea* hit = nullptr;
          for (const auto& child : clickable->children()) {
            if (auto* area = dynamic_cast<InputArea*>(child.get())) {
              hit = area;
              break;
            }
          }
          Flex* body = nullptr;
          const auto& siblings = cardBody->children();
          for (std::size_t i = 0; i + 1 < siblings.size(); ++i) {
            if (siblings[i].get() == wrapper) {
              body = dynamic_cast<Flex*>(siblings[i + 1].get());
              break;
            }
          }
          if (hit != nullptr && body != nullptr)
            return {hit, body};
        }
        return {};
      };

      constexpr std::array<std::string_view, 6> kGroups{
          "Primary",
          "Secondary",
          "Tertiary",
          "Error",
          "Surfaces",
          "Interaction and effects",
      };
      for (const auto title : kGroups) {
        const auto group = findColorGroup(title);
        TEST_CHECK(group.hit != nullptr && group.body != nullptr);
        TEST_CHECK(group.hit->acceptsButton(BTN_LEFT));
      }

      const std::string primaryKey = "appearance:Colour overrides:Primary";
      TEST_CHECK(win.m_disclosure.isExpanded("appearance", "Colour overrides:Primary"));
      auto primary = findColorGroup("Primary");
      TEST_CHECK(primary.body != nullptr && primary.body->visible());

      primary.hit->dispatchPress(2.0F, 2.0F, BTN_LEFT, true);
      primary.hit->dispatchPress(2.0F, 2.0F, BTN_LEFT, false);
      TEST_CHECK(!win.m_disclosure.isExpanded("appearance", "Colour overrides:Primary"));
      TEST_CHECK(std::ranges::contains(runtimeState.loadCollapsedSettingsSections(), primaryKey));

      win.buildSceneForTesting(renderer, 860, 620);
      TEST_CHECK(!win.m_disclosure.isExpanded("appearance", "Colour overrides:Primary"));
      primary = findColorGroup("Primary");
      TEST_CHECK(primary.body != nullptr && !primary.body->visible());

      {
        SettingsWindow reopenedWin(wayland, renderContext, shellConfig, reopened, runtimeState, {});
        const auto collapsed = runtimeState.loadCollapsedSettingsSections();
        reopenedWin.m_disclosure.loadCollapsedKeys(
            std::unordered_set<std::string>(collapsed.begin(), collapsed.end())
        );
        reopenedWin.selectCategory(filemanager::SettingsCategory::Appearance);
        reopenedWin.buildSceneForTesting(renderer, 860, 620);
        TEST_CHECK(!reopenedWin.m_disclosure.isExpanded("appearance", "Colour overrides:Primary"));
      }

      primary.hit->dispatchPress(2.0F, 2.0F, BTN_LEFT, true);
      primary.hit->dispatchPress(2.0F, 2.0F, BTN_LEFT, false);
      TEST_CHECK(win.m_disclosure.isExpanded("appearance", "Colour overrides:Primary"));
      TEST_CHECK(!std::ranges::contains(runtimeState.loadCollapsedSettingsSections(), primaryKey));

      win.buildSceneForTesting(renderer, 860, 620);
      primary = findColorGroup("Primary");
      TEST_CHECK(primary.body != nullptr && primary.body->visible());
    }
  }

  static void runModifiedFilterTests() {
    const nythera::test::ScopedTestEnv env({.prefix = "files-settings-filter"});
    filemanager::InheritedPreferences shellConfig;
    FileManagerSettings settings(shellConfig);
    FilesRuntimeState runtimeState;
    WaylandConnection wayland;
    RenderContext renderContext;
    WrappingRenderer renderer;
    SettingsWindow window(wayland, renderContext, shellConfig, settings, runtimeState, {});
    KeybindMatcher::setMatcher(KeybindAction::Validate, [&](std::uint32_t sym, std::uint32_t mods) {
      return shellConfig.matchesKeybind(KeybindAction::Validate, sym, mods);
    });
    const auto restoreMatcher = nythera::test::makeScopeExit([] {
      KeybindMatcher::setMatcher(KeybindAction::Validate, {});
    });
    const auto rebuild = [&] { window.buildSceneForTesting(renderer, 860, 620); };
    const auto labelVisible = [&](std::string_view text) {
      std::vector<const Label*> labels;
      collectNodes(window.m_contentScroll, labels);
      return std::ranges::any_of(labels, [text](const Label* label) {
        return label->text() == text;
      });
    };
    const auto checkEmptyState = [&] {
      TEST_CHECK(window.m_contentScroll == nullptr || !window.m_contentScroll->visible());
      TEST_CHECK(window.m_sectionHeaders.empty());
      std::vector<const Label*> labels;
      collectNodes(window.m_root.get(), labels);
      const auto title = std::ranges::find_if(labels, [](const Label* label) {
        return label->text() == "No settings modified";
      });
      const auto message = std::ranges::find_if(labels, [](const Label* label) {
        return label->text() == "No settings have been modified in this category.";
      });
      TEST_CHECK(title != labels.end());
      TEST_CHECK(message != labels.end());
      TEST_CHECK((*title)->fontSize() >= Style::fontSizeBody);
      TEST_CHECK((*message)->textAlign() == TextAlign::Center);
    };
    const auto toggleFilter = [&] {
      std::vector<const InputArea*> inputs;
      collectNodes(window.m_modifiedFilter, inputs);
      const auto it = std::ranges::find_if(inputs, [](const InputArea* input) {
        return input->tabFocusKey() == "preferences:modified-only";
      });
      TEST_CHECK(it != inputs.end());
      window.m_window.input().setFocus(const_cast<InputArea*>(*it));
      window.m_window.input().keyEvent(XKB_KEY_Return, 0, 0, true);
      rebuild();
    };

    rebuild();
    TEST_CHECK(!window.m_modifiedOnly);
    const auto* filter = window.m_window.input().firstTabFocusUnder(window.m_modifiedFilter);
    TEST_CHECK(filter && filter->tabFocusKey() == "preferences:modified-only");
    const auto tooltip = filter->tooltipContent();
    const auto* tooltipText = std::get_if<std::string>(&tooltip);
    TEST_CHECK(tooltipText && *tooltipText == "Show modified settings only.");
    std::vector<const Label*> filterLabels;
    collectNodes(window.m_modifiedFilter, filterLabels);
    TEST_CHECK(filterLabels.size() == 1 && filterLabels.front()->text() == "Modified");
    const auto* switchVisual = window.m_modifiedFilter->children()[1].get();
    TEST_CHECK(filterLabels.front()->x() + filterLabels.front()->width() < switchVisual->x());
    float filterX = 0.0F;
    float filterY = 0.0F;
    Node::mapToScene(filter, filter->width() * .5F, filter->height() * .5F, filterX, filterY);
    TEST_CHECK(window.m_window.input().inputAreaAt(filterX, filterY) == filter);
    TEST_CHECK(
        window.m_window.input().pointerButton(filterX, filterY, BTN_LEFT, true, 1, 1, false)
    );
    TEST_CHECK(
        window.m_window.input().pointerButton(filterX, filterY, BTN_LEFT, false, 2, 2, false)
    );
    TEST_CHECK(window.m_modifiedOnly && !window.m_window.input().focusedArea());
    rebuild();
    checkEmptyState();
    TEST_CHECK(!window.m_window.input().focusedArea());
    toggleFilter();
    TEST_CHECK(!window.m_modifiedOnly);
    toggleFilter();
    TEST_CHECK(window.m_modifiedOnly);
    for (const auto& page : kSettingsCategories) {
      window.selectCategory(page.category);
      rebuild();
      checkEmptyState();
    }

    window.selectCategory(SettingsCategory::General);
    TEST_CHECK(window.mutatePreferences([](FileManagerSettings& value) {
      return value.setRestoreTabs(!value.restoreTabs());
    }));
    rebuild();
    std::vector<const Node*> liveNodes;
    collectNodes(window.m_root.get(), liveNodes);
    TEST_CHECK(!window.m_collapsibleCards.empty());
    for (const auto& card : window.m_collapsibleCards) {
      TEST_CHECK(std::ranges::contains(liveNodes, card.header));
      TEST_CHECK(std::ranges::contains(liveNodes, card.headerHitArea));
    }
    for (const auto& [header, hit] : window.m_sectionHeaders) {
      TEST_CHECK(std::ranges::contains(liveNodes, header));
      TEST_CHECK(std::ranges::contains(liveNodes, hit));
    }
    TEST_CHECK(labelVisible("Startup"));
    TEST_CHECK(labelVisible("Restore tabs"));
    TEST_CHECK(!labelVisible("Startup location"));
    TEST_CHECK(!labelVisible("Closing"));

    TEST_CHECK(window.mutatePreferences([](FileManagerSettings& value) {
      return value.setThemeColorOverride(ColorRole::Secondary, hex("#247FC680"));
    }));
    window.selectCategory(SettingsCategory::Appearance);
    rebuild();
    TEST_CHECK(labelVisible("Colour overrides"));
    TEST_CHECK(labelVisible("Secondary"));
    TEST_CHECK(!labelVisible("Primary"));
    TEST_CHECK(!labelVisible("Theme"));
    std::vector<const Select*> selects;
    collectNodes(window.m_contentScroll, selects);
    TEST_CHECK(selects.size() == 1);
    TEST_CHECK(selects.front() == paletteRoleSelect(*window.m_contentScroll, "secondary"));
    window.resetCurrentPage();
    window.resetCurrentPage();
    rebuild();
    checkEmptyState();

    const auto folder = env.work().string();
    TEST_CHECK(window.mutatePreferences([&](FileManagerSettings& value) {
      const auto previous = value.loadDirectoryView(folder);
      auto next = previous;
      next.gridScale = 1.35F;
      return value.saveDirectoryView(folder, next, previous);
    }));
    window.selectCategory(SettingsCategory::FilesAndFolders);
    rebuild();
    TEST_CHECK(labelVisible("Folder Views"));
    TEST_CHECK(labelVisible(folder));
    TEST_CHECK(!labelVisible("Grid scale"));
    TEST_CHECK(!labelVisible("Automatically save folder views"));
    TEST_CHECK(!labelVisible("Configure View — Global Defaults"));

    auto& child = window.folderViewWindow({folder, "Test folder", env.work()});
    child.buildSceneForTesting(renderer, 640, 620);
    checkHeaderHitAreas(child);
    std::vector<const Label*> labels;
    collectNodes(child.m_root.get(), labels);
    const auto hasLabel = [&](std::string_view text) {
      return std::ranges::any_of(labels, [text](const Label* label) {
        return label->text() == text;
      });
    };
    TEST_CHECK(child.m_sidebar == nullptr && child.m_modifiedOnly);
    TEST_CHECK(hasLabel("Configure View") && hasLabel("Test folder") && hasLabel(folder));
    TEST_CHECK(hasLabel("Grid scale") && !hasLabel("List scale"));
    child.resetCurrentPage();
    child.resetCurrentPage();
    TEST_CHECK(settings.loadDirectoryView(folder) == settings.loadDirectoryView());
    window.onPreferencesReloaded();
    rebuild();
    checkEmptyState();

    window.selectCategory(SettingsCategory::Search);
    TEST_CHECK(window.mutateSearchPreferences([&](FileManagerSettings& value) {
      return value.saveSearchExclusions({env.work()});
    }));
    rebuild();
    TEST_CHECK(labelVisible("Global Search Exclusions"));
    TEST_CHECK(!labelVisible("Custom Search Scopes"));
    TEST_CHECK(window.mutateSearchPreferences([](FileManagerSettings& value) {
      return value.saveSearchExclusions({});
    }));
    rebuild();
    checkEmptyState();
    toggleFilter();
    TEST_CHECK(!window.m_modifiedOnly);
    TEST_CHECK(labelVisible("Custom Search Scopes"));
  }

  static void runLiveFolderWidthTest() {
    const nythera::test::ScopedTestEnv env({.prefix = "files-live-folder-widths"});
    const auto folder = env.work().string();
    FileManager manager(folder);
    auto& settings = manager.m_settings;
    TEST_CHECK(settings.setAutoSaveFolderView(false));
    const auto global = settings.loadDirectoryView();
    auto& header = manager.m_workspace.activeListHeader();
    auto headerNode = header.buildHeader();
    const auto detach = nythera::test::makeScopeExit([&] { header.detachUi(); });
    headerNode->setSize(640.F, filemanager::kFileListHeaderHeight);
    header.updateColumnHeaders();
    auto& window = manager.settingsWindow();
    window.selectCategory(SettingsCategory::FilesAndFolders);
    auto& child = window.folderViewWindow({folder, "Width test", env.work()});
    WrappingRenderer renderer;
    const auto widthControl = [&](int value, SettingsWindow& editor) -> const Slider* {
      editor.updateScene(renderer, 640, 620);
      std::vector<const Slider*> sliders;
      collectNodes(editor.m_contentScroll, sliders);
      const auto found = std::ranges::find_if(sliders, [=](const auto* slider) {
        return slider->maxValue() == 10000 && slider->value() == value;
      });
      return found == sliders.end() ? nullptr : *found;
    };
    const auto folderWidth = [&](int value) { return widthControl(value, child); };
    const auto pointer = [&](PointerEvent::Type type, float x, bool pressed, std::uint32_t time) {
      TEST_CHECK(header.handlePointer(
          {.type = type, .time = time, .button = BTN_LEFT, .pressed = pressed},
          x,
          12.F
      ));
    };
    const auto divider = [&] {
      return filemanager::listColumnBounds(
                 ViewColumn::Size,
                 header.listColumns(),
                 header.visibleColumns(),
                 Style::spaceSm,
                 header.scrollOffset()
             )
                 .right
          + Style::spaceSm * 0.5F;
    };
    TEST_CHECK(!folderWidth(337));
    auto edge = divider();
    pointer(PointerEvent::Type::Button, edge, true, 100);
    pointer(PointerEvent::Type::Motion, edge + 241.F, false, 120);
    TEST_CHECK(!folderWidth(337));
    pointer(PointerEvent::Type::Button, edge + 241.F, false, 140);
    TEST_CHECK(!folderWidth(337) && settings.folderViewOverrides().empty());
    TEST_CHECK(manager.m_runtimeState.loadFolderView(folder).empty());

    headerNode->setSize(1000.F, filemanager::kFileListHeaderHeight);
    header.applyColumnWidths();
    edge = divider();
    pointer(PointerEvent::Type::Button, edge, true, 800);
    pointer(PointerEvent::Type::Motion, edge - 40.F, false, 820);
    pointer(PointerEvent::Type::Leave, 0.F, false, 840);
    TEST_CHECK(header.preferredColumns()[ViewColumn::Size] == 337.F);

    TEST_CHECK(settings.setAutoSaveFolderView(true));
    edge = divider();
    pointer(PointerEvent::Type::Button, edge, true, 1500);
    pointer(PointerEvent::Type::Motion, edge - 60.F, false, 1520);
    TEST_CHECK(!folderWidth(277));
    pointer(PointerEvent::Type::Button, edge - 60.F, false, 1540);
    const auto globalWidth = static_cast<int>(global.widths[ViewColumn::Size]);
    TEST_CHECK(settings.loadDirectoryView(folder).widths[ViewColumn::Size] == globalWidth);
    TEST_CHECK(settings.folderViewOverrides().empty());
    TEST_CHECK(
        manager.m_viewPreferences.directoryViewForPath(folder).widths[ViewColumn::Size] == 277.F
    );
    TEST_CHECK(settings.loadDirectoryView() == global);

    TEST_CHECK(!widthControl(277, window));
    const auto beforeConfiguration = settings.loadDirectoryView(folder);
    auto customWidths = beforeConfiguration;
    customWidths.widths[ViewColumn::Name] = 240.F;
    TEST_CHECK(settings.saveDirectoryView(folder, customWidths, beforeConfiguration));
    child.onPreferencesReloaded();
    const auto* control = folderWidth(globalWidth);
    TEST_CHECK(control && control->minValue() == 32);
    auto* field = dynamic_cast<Input*>(control->parent()->children()[1].get());
    const auto* unit = dynamic_cast<const Label*>(control->parent()->children()[2].get());
    TEST_CHECK(field && field->value() == std::to_string(globalWidth));
    TEST_CHECK(unit && unit->text() == "px");
    TEST_CHECK(
        control->x() + control->width() < field->x() && field->x() + field->width() < unit->x()
    );
    const auto submit = [](Input& input, const std::string& text) {
      input.setValue(std::move(text));
      input.inputArea()->dispatchFocusLoss();
    };
    submit(*field, "10001");
    TEST_CHECK(
        field->invalid()
        && settings.loadDirectoryView(folder).widths[ViewColumn::Size] == globalWidth
    );
    submit(*field, "10000");
    TEST_CHECK(settings.loadDirectoryView(folder).widths[ViewColumn::Size] == 10000.F);
    control = folderWidth(10000);
    TEST_CHECK(control);
    auto* sliderInput = dynamic_cast<InputArea*>(control->children().back().get());
    TEST_CHECK(sliderInput);
    sliderInput->dispatchKey(XKB_KEY_Home, 0, 0, true);
    TEST_CHECK(settings.loadDirectoryView(folder).widths[ViewColumn::Size] == 32.F);
    TEST_CHECK(folderWidth(32));
    const auto nameWidth =
        static_cast<int>(settings.loadDirectoryView(folder).widths[ViewColumn::Name]);
    control = folderWidth(nameWidth);
    TEST_CHECK(control && control->minValue() == 0);
    auto* nameField = dynamic_cast<Input*>(control->parent()->children()[1].get());
    TEST_CHECK(nameField);
    submit(*nameField, "0");
    TEST_CHECK(settings.loadDirectoryView(folder).widths[ViewColumn::Name] == 0.F);
    TEST_CHECK(settings.loadDirectoryView() == global);

    auto customGlobal = global;
    customGlobal.widths[ViewColumn::Size] = 197.F;
    TEST_CHECK(settings.saveDirectoryView({}, customGlobal, global));
    window.onPreferencesReloaded();
    const auto* globalSlider = widthControl(197, window);
    TEST_CHECK(globalSlider);
    auto* globalField = dynamic_cast<Input*>(globalSlider->parent()->children()[1].get());
    TEST_CHECK(globalField && globalField->value() == "197");
    submit(*globalField, "198");
    TEST_CHECK(settings.loadDirectoryView().widths[ViewColumn::Size] == 198.F);
    TEST_CHECK(settings.loadDirectoryView(folder).widths[ViewColumn::Size] == 32.F);
  }

  static void runStage3BFilesAndFoldersPageTest() {
    const nythera::test::ScopedTestEnv env({.prefix = "files-settings-stage3b-page"});
    filemanager::InheritedPreferences shellConfig;
    FileManagerSettings settings(shellConfig);
    FilesRuntimeState runtimeState;

    WaylandConnection wayland;
    RenderContext renderContext;
    WrappingRenderer renderer;
    SettingsWindow win(wayland, renderContext, shellConfig, settings, runtimeState, {});
    win.selectCategory(SettingsCategory::FilesAndFolders);
    win.m_modifiedOnly = false;
    win.m_contentDirty = true;
    win.buildSceneForTesting(renderer, 860, 620);

    auto collectLabels = [&](const Node* root) {
      std::vector<const Label*> labels;
      collectNodes(root, labels);
      return labels;
    };
    const auto hasLabel = [](const std::vector<const Label*>& labels, std::string_view text) {
      return std::ranges::any_of(labels, [text](const Label* label) {
        return label->text() == text;
      });
    };

    const auto allLabels = collectLabels(win.m_contentScroll);
    TEST_CHECK(hasLabel(allLabels, "Size & Date Display"));
    TEST_CHECK(hasLabel(allLabels, "Wastebin"));
    TEST_CHECK(hasLabel(allLabels, "Undo & Redo"));

    // Modified-only filtering must still show modified Stage 3B cards even when
    // Preview & Thumbnails is unmodified.
    TEST_CHECK(settings.setSizeFormat(SizeFormat::Decimal));
    TEST_CHECK(settings.setWastebinAutoCleanupEnabled(true));
    TEST_CHECK(settings.setUndoHistoryLimit(64));
    win.onPreferencesReloaded();
    win.m_modifiedOnly = true;
    win.m_contentDirty = true;
    win.buildSceneForTesting(renderer, 860, 620);

    const auto modifiedLabels = collectLabels(win.m_contentScroll);
    TEST_CHECK(!hasLabel(modifiedLabels, "Preview & Thumbnails"));
    TEST_CHECK(hasLabel(modifiedLabels, "Size & Date Display"));
    TEST_CHECK(hasLabel(modifiedLabels, "Wastebin"));
    TEST_CHECK(hasLabel(modifiedLabels, "Undo & Redo"));

    // Page reset clears all Stage 3B keys back to defaults.
    TEST_CHECK(settings.resetKeys(categoryResettableKeys(SettingsCategory::FilesAndFolders)));
    TEST_CHECK(settings.sizeFormat() == SizeFormat::Binary);
    TEST_CHECK(!settings.wastebinAutoCleanupEnabled());
    TEST_CHECK(settings.undoHistoryLimit() == kDefaultUndoHistoryLimit);
  }

  static void runShortcutEditorTest() {
    const nythera::test::ScopedTestEnv env({.prefix = "files-shortcut-editor", .setXdgDirs = true});
    constexpr std::array actions{
        KeybindAction::Validate,
        KeybindAction::TabNext,
        KeybindAction::TabPrevious
    };
    for (auto action : actions)
      KeybindMatcher::setMatcher(action, [](std::uint32_t, std::uint32_t) { return false; });
    const auto resetMatchers = nythera::test::makeScopeExit([&] {
      for (auto action : actions)
        KeybindMatcher::setMatcher(action, {});
    });
    filemanager::InheritedPreferences shell;
    FileManagerSettings settings(shell);
    FilesRuntimeState runtimeState;
    WaylandConnection wayland;
    RenderContext renderContext;
    WrappingRenderer renderer;
    int saves = 0;
    SettingsWindow win(
        wayland,
        renderContext,
        shell,
        settings,
        runtimeState,
        {.onPreferencesChanged = [&](const toml::table&) { ++saves; }}
    );
    AnimationManager animations;
    win.m_window.setSurfaceForTesting(
        std::make_unique<ui::DetachedWindowHost>(wayland, renderContext, animations)
    );
    win.selectCategory(SettingsCategory::Shortcuts);
    win.buildSceneForTesting(renderer, 860, 620);

    const auto findArea = [&](std::string_view key) -> InputArea* {
      std::vector<const InputArea*> areas;
      collectNodes(win.m_contentScroll, areas);
      const auto found =
          std::ranges::find_if(areas, [&](const auto* item) { return item->tabFocusKey() == key; });
      return found == areas.end() ? nullptr : const_cast<InputArea*>(*found);
    };
    const auto area = [&](std::string_view key) -> InputArea* {
      auto* found = findArea(key);
      TEST_CHECK(found != nullptr);
      return found;
    };
    const auto heading = [&](std::string_view title) -> const Node& {
      std::vector<const Label*> labels;
      collectNodes(win.m_contentScroll, labels);
      const auto found =
          std::ranges::find_if(labels, [&](const auto* item) { return item->text() == title; });
      TEST_CHECK(found != labels.end());
      return *(*found)->parent();
    };
    const auto xPosition = [](const Node& node) {
      float x = 0.0F, y = 0.0F;
      Node::absolutePosition(&node, x, y);
      return x;
    };
    const auto activate = [&](std::string_view label) {
      std::vector<const Button*> buttons;
      collectNodes(win.m_contentScroll, buttons);
      const auto found = std::ranges::find_if(buttons, [&](const auto* item) {
        return item->label() && item->label()->text() == label;
      });
      TEST_CHECK(found != buttons.end());
      (*found)->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
    };

    TEST_CHECK(!win.m_shortcutEditor.expanded["Files"]);
    activate("Files");
    TEST_CHECK(win.m_shortcutEditor.expanded["Files"]);
    activate("Files");
    TEST_CHECK(!win.m_shortcutEditor.expanded["Files"]);

    TEST_CHECK(findArea("shortcut-category-reset-Files") == nullptr);
    TEST_CHECK(findArea("shortcut-action-reset-new-folder") == nullptr);

    activate("Files");
    activate("View");
    const auto checkColumns = [&](std::uint32_t width) {
      win.buildSceneForTesting(renderer, width, 620);
      const auto& primary = heading("Primary");
      const auto& alternative = heading("Alternative");
      const auto& headerRow = *alternative.parent();
      const float rightEdge = xPosition(headerRow) + headerRow.width();
      // Flex rounds column positions to whole pixels while keeping fractional widths.
      TEST_CHECK(std::abs(xPosition(alternative) + alternative.width() - rightEdge) <= 0.5F);
      for (const auto* id : {"new-folder", "refresh"}) {
        const std::string prefix = std::string("shortcut-") + id;
        const auto& primaryField = *area(prefix + "-0")->parent();
        const auto& alternativeField = *area(prefix + "-1")->parent();
        TEST_CHECK(std::abs(xPosition(primaryField) - xPosition(primary)) < 0.1F);
        TEST_CHECK(std::abs(xPosition(alternativeField) - xPosition(alternative)) < 0.1F);
        TEST_CHECK(std::abs(primaryField.width() - primary.width()) < 0.1F);
        TEST_CHECK(std::abs(alternativeField.width() - alternative.width()) < 0.1F);
      }
    };
    checkColumns(640);
    checkColumns(860);

    auto* query = area("shortcut-search");
    win.m_window.input().setFocus(query);
    for (const char value : std::string_view("new folder"))
      win.handleKeyboard(
          {.sym = static_cast<std::uint32_t>(value),
           .utf32 = static_cast<std::uint32_t>(value),
           .pressed = true}
      );
    TEST_CHECK(win.m_shortcutEditor.query == "new folder");

    auto* alternate = area("shortcut-new-folder-1");
    win.m_window.input().setFocus(alternate);
    alternate->dispatchPress(3.0F, 3.0F, BTN_LEFT, true);
    TEST_CHECK(alternate->capturesAllKeys());
    win.handleKeyboard({.sym = XKB_KEY_F5, .pressed = true, .preedit = true});
    TEST_CHECK(!win.m_shortcutEditor.pending);
    win.handleKeyboard({.sym = XKB_KEY_F5, .pressed = true});
    TEST_CHECK(win.m_shortcutEditor.pending && saves == 0);
    win.buildSceneForTesting(renderer, 860, 620);
    activate("Reassign");
    TEST_CHECK(saves == 1 && !win.m_shortcutEditor.pending);
    TEST_CHECK(settings.shortcutOverrides().at("new-folder")[1] == (KeyChord{XKB_KEY_F5, 0}));
    TEST_CHECK(!settings.shortcutOverrides().at("refresh")[0]);

    win.buildSceneForTesting(renderer, 860, 620);
    TEST_CHECK(findArea("shortcut-category-reset-Files") != nullptr);
    TEST_CHECK(findArea("shortcut-action-reset-new-folder") != nullptr);
    auto* clear = area("shortcut-clear-new-folder-1");
    auto* field = area("shortcut-new-folder-1")->parent();
    const auto* clearButton = clear->parent();
    TEST_CHECK(clearButton->parent() == field);
    TEST_CHECK(
        clearButton->x() >= 0.0F && clearButton->x() + clearButton->width() <= field->width()
    );
    TEST_CHECK(
        Node::hitTest(
            field,
            field->x() + clearButton->x() + clearButton->width() * 0.5F,
            field->y() + clearButton->y() + clearButton->height() * 0.5F
        )
        == clear
    );
    clear->dispatchKey(XKB_KEY_space, ' ', 0, true);
    TEST_CHECK(saves == 2 && !settings.shortcutOverrides().contains("new-folder"));

    win.m_shortcutEditor.query.clear();
    win.buildSceneForTesting(renderer, 860, 620);
    TEST_CHECK(findArea("shortcut-category-reset-Files") == nullptr);
    TEST_CHECK(findArea("shortcut-action-reset-new-folder") == nullptr);
    TEST_CHECK(findArea("shortcut-clear-new-folder-1") == nullptr);
    area("shortcut-category-reset-View")->dispatchKey(XKB_KEY_space, ' ', 0, true);
    TEST_CHECK(saves == 3 && settings.shortcutOverrides().empty());

    TEST_CHECK(settings.setShortcut({"new-folder", 1}, KeyChord{XKB_KEY_F6, 0}));
    win.buildSceneForTesting(renderer, 860, 620);
    area("shortcut-action-reset-new-folder")->dispatchKey(XKB_KEY_space, ' ', 0, true);
    TEST_CHECK(saves == 4 && settings.shortcutOverrides().empty());
  }

  static void runListColumnCategoryTest() {
    const nythera::test::ScopedTestEnv env({.prefix = "files-column-categories"});
    FileManager manager(env.work().string());
    auto& window = manager.settingsWindow();
    window.selectCategory(SettingsCategory::FilesAndFolders);
    const auto folderId = env.work().string();
    auto& folder = window.folderViewWindow({folderId, "Column test", env.work()});
    WrappingRenderer renderer;
    KeybindMatcher::setMatcher(KeybindAction::Validate, [](std::uint32_t sym, std::uint32_t mods) {
      return sym == XKB_KEY_Return && mods == 0;
    });
    const auto restoreMatcher = nythera::test::makeScopeExit([] {
      KeybindMatcher::setMatcher(KeybindAction::Validate, {});
    });

    const auto check = [&](SettingsWindow& editor, std::string_view id) {
      const auto rebuild = [&] { editor.updateScene(renderer, 800, 680); };
      const auto button = [&](std::string_view text) -> const Button* {
        std::vector<const Button*> buttons;
        collectNodes(editor.m_contentScroll, buttons);
        const auto match = std::ranges::find_if(buttons, [text](const auto* candidate) {
          return candidate->label() && candidate->label()->text() == text;
        });
        TEST_CHECK(match != buttons.end());
        return *match;
      };
      const auto category = [&](std::string_view text) -> const Node* {
        const auto* toggle = button(text);
        const auto& children = toggle->parent()->children();
        const auto element = std::ranges::find_if(children, [toggle](const auto& child) {
          return child.get() == toggle;
        });
        TEST_CHECK(element != children.end() && std::next(element) != children.end());
        return std::next(element)->get();
      };
      const auto titleColumn = [&](const Node* container) -> const StandardToggle* {
        std::vector<const Label*> labels;
        collectNodes(container, labels);
        const auto label =
            std::ranges::find_if(labels, [](const auto* item) { return item->text() == "Title"; });
        TEST_CHECK(label != labels.end());
        const Node* row = *label;
        while (row && row != container) {
          std::vector<const StandardToggle*> switches;
          collectNodes(row, switches);
          if (switches.size() == 1)
            return switches.front();
          row = row->parent();
        }
        TEST_CHECK(false);
        return nullptr;
      };
      const auto activateToggle = [](const StandardToggle* toggle) {
        auto* input = dynamic_cast<InputArea*>(toggle->children().back().get());
        TEST_CHECK(input);
        input->dispatchKey(XKB_KEY_Return, 0, 0, true);
      };

      rebuild();
      for (const auto* label : {"General", "Documents", "Images", "Audio", "Video", "Other"}) {
        const auto* body = category(label);
        TEST_CHECK(!body->visible() && !body->participatesInLayout());
      }
      auto originalLayout = manager.m_settings.loadDirectoryView(id).columns;
      const auto previous = originalLayout.displayed();
      const auto* addCategory = button("Documents");
      addCategory->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
      TEST_CHECK(category("Documents")->visible());
      const auto* disabled = titleColumn(category("Documents"));
      TEST_CHECK(!disabled->checked());
      activateToggle(disabled);
      TEST_CHECK(disabled->checked());
      TEST_CHECK(!editor.m_statusIsError);
      TEST_CHECK(manager.m_settings.loadDirectoryView(id)
                     .columns.visible[viewColumnIndex(ViewColumn::Title)]);
      rebuild();

      originalLayout.visible[viewColumnIndex(ViewColumn::Title)] = true;
      auto withTitle = originalLayout.displayed();
      TEST_CHECK(manager.m_settings.loadDirectoryView(id).columns.displayed() == withTitle);
      TEST_CHECK(category("Documents")->visible());
      const auto* enabled = titleColumn(editor.m_contentScroll);
      TEST_CHECK(enabled->checked());
      std::vector<const StandardToggle*> disabledRows;
      collectNodes(category("Documents"), disabledRows);
      TEST_CHECK(!std::ranges::contains(disabledRows, enabled));
      std::vector<const Button*> reorder;
      collectNodes(enabled->parent(), reorder);
      TEST_CHECK(reorder.size() == 2);
      reorder.front()->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
      rebuild();
      const auto title = std::ranges::find(withTitle, ViewColumn::Title);
      TEST_CHECK(title != withTitle.begin() && title != withTitle.end());
      std::iter_swap(title, std::prev(title));
      TEST_CHECK(manager.m_settings.loadDirectoryView(id).columns.displayed() == withTitle);
      activateToggle(titleColumn(editor.m_contentScroll));
      rebuild();
      TEST_CHECK(manager.m_settings.loadDirectoryView(id).columns.displayed() == previous);
      TEST_CHECK(
          category("Documents")->visible() && !titleColumn(category("Documents"))->checked()
      );
    };

    check(window, {});
    check(folder, folderId);
  }

  static void runCacheManagementTest() {
    const nythera::test::ScopedTestEnv env({.prefix = "files-stage6c-cache"});
    filemanager::InheritedPreferences config;
    FileManagerSettings settings(config);
    FilesRuntimeState runtimeState;
    WaylandConnection wayland;
    RenderContext renderContext;
    WrappingRenderer renderer;
    std::array<int, 3> clearCounts{};
    int usageChecks = 0;
    std::vector<std::function<void()>> pending;
    SettingsWindow window(
        wayland,
        renderContext,
        config,
        settings,
        runtimeState,
        {
            .onManageCache = [&](FilesCache cache, bool clear, auto reply) {
              auto index = static_cast<std::size_t>(cache);
              if (clear)
                ++clearCounts[index];
              else
                ++usageChecks;
              pending.push_back([reply = std::move(reply), clear, cache] {
                reply(
                    clear ? (cache == FilesCache::Metadata ? "Clear incomplete." : "Cleared.")
                          : "17 bytes"
                );
              });
            },
        }
    );
    window.selectCategory(SettingsCategory::MaintenanceAndDiagnostics);
    const auto click = [&](std::string_view name, std::size_t index = 0) {
      window.buildSceneForTesting(renderer, 860, 620);
      std::vector<const Button*> buttons;
      collectNodes(window.m_contentScroll, buttons);
      std::erase_if(buttons, [&](const auto* button) {
        return !button->label() || button->label()->text() != name;
      });
      TEST_CHECK(index < buttons.size());
      const_cast<Button*>(buttons[index])->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
    };
    click("Check Usage", 2);
    TEST_CHECK(usageChecks == 1 && pending.size() == 1 && window.m_pendingCacheRequests == 1);
    pending.back()();
    pending.clear();
    TEST_CHECK(window.m_cacheMessages[2] == "17 bytes" && window.m_pendingCacheRequests == 0);
    for (std::size_t i = 0; i < clearCounts.size(); ++i) {
      click("Clear", i);
      TEST_CHECK(pending.size() == 1);
      pending.back()();
      pending.clear();
    }
    TEST_CHECK((clearCounts == std::array{1, 1, 1}));
    click("Clear All");
    TEST_CHECK((clearCounts == std::array{2, 2, 2}) && pending.size() == 3);
    pending[1]();
    pending[0]();
    TEST_CHECK(window.m_pendingCacheRequests == 1);
    pending[2]();
    TEST_CHECK(
        (window.m_cacheMessages == CacheMessages{"Cleared.", "Clear incomplete.", "Cleared."})
    );
    TEST_CHECK(window.m_pendingCacheRequests == 0);
  }

  static void runOptionalDependenciesTest() {
    using namespace std::chrono_literals;
    const nythera::test::ScopedTestEnv env({.prefix = "files-stage6c-dependencies"});
    const auto bin = env.work() / "bin";
    TEST_CHECK(fs::create_directory(bin));
    const nythera::test::ScopedEnvVar path("PATH", bin.native());
    filemanager::InheritedPreferences config;
    FileManagerSettings settings(config);
    FilesRuntimeState runtimeState;
    WaylandConnection wayland;
    RenderContext renderContext;
    WrappingRenderer renderer;
    int refreshed = 0;
    SettingsWindow window(
        wayland,
        renderContext,
        config,
        settings,
        runtimeState,
        {
            .onDependenciesRefreshed = [&](const auto&) { ++refreshed; },
        }
    );

    window.m_modifiedOnly = true;
    window.showOptionalDependencies();
    TEST_CHECK(
        window.selectedCategory() == SettingsCategory::Integrations && !window.m_modifiedOnly
    );
    window.buildSceneForTesting(renderer, 860, 520);
    TEST_CHECK(window.m_optionalDependenciesSection && window.m_contentScrollState.offset > 0);
    TEST_CHECK(window.m_dependencyRefreshPending);
    const auto checkDescriptions = [&](bool missing, std::string_view status) {
      std::vector<const Label*> labels;
      collectNodes(window.m_optionalDependenciesSection, labels);
      const auto has = [&](std::string_view value) {
        return std::ranges::any_of(labels, [&](const Label* label) {
          return label->text() == value;
        });
      };
      for (const auto& [feature, package] : std::array{
#ifdef NYTHERA_FILES_ARCHIVES
               std::pair{"Open, extract, and create password-protected 7z archives.", "7zip"},
#endif
               std::pair{"Filmstrip borders on video thumbnails.", "ffmpegthumbnailer"},
               std::pair{"Fuzzy matching and advanced filename search modes.", "fzf"},
               std::pair{"Search plain-text file contents.", "ripgrep"},
               std::pair{
                   "Search extracted text from supported files and archives. Uses Ripgrep.",
                   "ripgrep-all"
               },
               std::pair{
                   "Search text in additional document formats such as DOCX and EPUB.",
                   "pandoc"
               },
               std::pair{"General local network host discovery.", "nmap"},
               std::pair{
                   "Discover advertised local network services and device metadata.",
                   "avahi"
               },
           }) {
        TEST_CHECK(has(feature));
        TEST_CHECK(has(std::string("Requires: ") + package) == missing);
      }
      const auto state =
          std::ranges::find_if(labels, [&](const Label* label) { return label->text() == status; });
      TEST_CHECK(state != labels.end());
      if (status == "Missing")
        TEST_CHECK((*state)->color() == resolveColorSpec(colorSpecFromRole(ColorRole::Error)));
      if (status == "Available")
        TEST_CHECK((*state)->color() == hex(isResolvedLightTheme() ? "#16803C" : "#4ADE80"));
    };
    checkDescriptions(false, "Checking…");
    const auto awaitRefresh = [&] {
      const auto deadline = std::chrono::steady_clock::now() + 4s;
      while (window.m_dependencyRefreshPending && std::chrono::steady_clock::now() < deadline) {
        if (!g_main_context_iteration(nullptr, false))
          std::this_thread::sleep_for(1ms);
      }
      TEST_CHECK(!window.m_dependencyRefreshPending && window.m_dependencyStatus);
      window.buildSceneForTesting(renderer, 860, 520);
    };
    awaitRefresh();
    TEST_CHECK(refreshed == 1 && *window.m_dependencyStatus == OptionalDependencyStatus{});
    checkDescriptions(true, "Missing");

    for (const auto* name :
         {"7zz",
          "ffmpegthumbnailer",
          "fzf",
          "rg",
          "rga",
          "rga-preproc",
          "pandoc",
          "nmap",
          "avahi-browse"}) {
      writeText(bin / name, "#!/bin/sh\nexit 0\n");
      fs::permissions(bin / name, fs::perms::owner_exec, fs::perm_options::add);
    }
    std::vector<const Button*> buttons;
    collectNodes(window.m_contentScroll, buttons);
    const auto refresh = std::ranges::find_if(buttons, [](const auto* button) {
      return button->label() && button->label()->text() == "Refresh";
    });
    TEST_CHECK(refresh != buttons.end());
    const_cast<Button*>(*refresh)->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
    TEST_CHECK(window.m_dependencyRefreshPending && refreshed == 1);
    awaitRefresh();
    TEST_CHECK(refreshed == 2);
    checkDescriptions(false, "Available");
    TEST_CHECK(
        (*window.m_dependencyStatus)[static_cast<std::size_t>(OptionalDependency::VideoFilmstrip)]
    );
    TEST_CHECK((*window.m_dependencyStatus)[static_cast<std::size_t>(OptionalDependency::Fzf)]);
    TEST_CHECK((*window.m_dependencyStatus)[static_cast<std::size_t>(OptionalDependency::Ripgrep)]);
    TEST_CHECK(
        (*window.m_dependencyStatus)[static_cast<std::size_t>(OptionalDependency::RipgrepAll)]
    );
    TEST_CHECK((*window.m_dependencyStatus)[static_cast<std::size_t>(OptionalDependency::Pandoc)]);
    TEST_CHECK((*window.m_dependencyStatus)[static_cast<std::size_t>(OptionalDependency::Nmap)]);
    TEST_CHECK((*window.m_dependencyStatus)[static_cast<std::size_t>(OptionalDependency::Avahi)]);
#ifdef NYTHERA_FILES_ARCHIVES
    TEST_CHECK(
        (*window.m_dependencyStatus)[static_cast<std::size_t>(OptionalDependency::SevenZip)]
    );
#endif
  }

  static void runLoggingAndDiagnosticsTest() {
    using namespace std::chrono_literals;
    const nythera::test::ScopedTestEnv env({.prefix = "files-stage6d", .setXdgDirs = true});
    const nythera::test::ScopedEnvVar socket(
        "UMBRIEL_SOCKET",
        "/private/DIAGNOSTIC-SENTINEL/umbriel.sock"
    );
    const nythera::test::ScopedEnvVar sensitive("UNRELATED_PRIVATE_VALUE", "DIAGNOSTIC-SENTINEL");
    const auto editor = env.work() / "text-handler";
    const auto opened = env.work() / "opened.txt";
    writeText(editor, "#!/bin/sh\nprintf '%s\\n' \"$1\" >>\"" + opened.string() + "\"\n");
    fs::permissions(editor, fs::perms::owner_exec, fs::perm_options::add);
    writeText(
        env.data() / "applications/test-text.desktop",
        "[Desktop Entry]\nType=Application\nName=Test Text\nMimeType=text/plain;\nExec="
            + editor.string()
            + " %f\n"
    );
    writeText(
        env.config() / "mimeapps.list",
        "[Default Applications]\ntext/plain=test-text.desktop;\n"
    );

    initLogFile({.application = "files", .basename = "files", .dailyRetentionDays = 7});
    setLogLevel(LogLevel::Info);
    const auto log = currentLogFilePath();
    TEST_CHECK(log.parent_path() == env.state() / "nythera/files/logs");
    FileManager manager(env.work().string());
    auto& settings = manager.m_settings;
    settings.setReloadCallback([&](const auto& previous) {
      manager.applyFilesPreferences(previous);
    });
    auto& window = manager.settingsWindow();
    window.selectCategory(SettingsCategory::MaintenanceAndDiagnostics);
    WrappingRenderer renderer;
    window.buildSceneForTesting(renderer, 860, 620);

    TEST_CHECK(settings.diskLogLevel() == LogLevel::Info);
    setDiskLogLevel(settings.diskLogLevel());
    logDebug("suppressed at default info");
    logInfo("info before change");
    TEST_CHECK(window.mutatePreferences([](auto& prefs) {
      return prefs.setDiskLogLevel(LogLevel::Warn);
    }));
    TEST_CHECK(currentLogLevel() == LogLevel::Info);
    logInfo("suppressed after change");
    logWarn("warn after change");
    FileManagerSettings reloaded(settings.inheritedPreferences(), settings.configDir());
    TEST_CHECK(reloaded.diskLogLevel() == LogLevel::Warn);
    const auto configPath = settings.configDir() / "config.toml";
    TEST_CHECK(readText(configPath).contains("warn"));
    TEST_CHECK(
        std::ranges::any_of(
            categoryResettableKeys(SettingsCategory::MaintenanceAndDiagnostics),
            [](const auto& item) {
              return item == nythera::config::ConfigKeyPath{"files", "log_level"};
            }
        )
    );
    window.resetCurrentPage();
    window.resetCurrentPage();
    TEST_CHECK(settings.diskLogLevel() == LogLevel::Info);
    logInfo("info after page reset");
    writeText(configPath, "[files]\nlog_level = 'error'\n# DIAGNOSTIC-SENTINEL\n");
    TEST_CHECK(settings.reload() && settings.diskLogLevel() == LogLevel::Error);
    logWarn("suppressed after reload");
    TEST_CHECK(currentLogLevel() == LogLevel::Info);
    window.resetAllPreferences();
    window.resetAllPreferences();
    TEST_CHECK(settings.diskLogLevel() == LogLevel::Info);
    logInfo("info after global reset DIAGNOSTIC-SENTINEL");
    flushLogFile();
    const auto logText = readText(currentLogFilePath());
    TEST_CHECK(!logText.contains("suppressed at default info"));
    TEST_CHECK(logText.contains("info before change") && logText.contains("warn after change"));
    TEST_CHECK(
        logText.contains("info after page reset") && logText.contains("info after global reset")
    );
    TEST_CHECK(
        !logText.contains("suppressed after change") && !logText.contains("suppressed after reload")
    );

    // Exercise the real actions without opening a Wayland window. The text application above
    // records its argument.
    writeText(configPath, "[files]\n# DIAGNOSTIC-SENTINEL\n");
    const auto themePath = settings.configDir() / "theme.toml";
    writeText(themePath, "[theme]\n");
    const auto statePath = manager.m_runtimeState.statePath();
    writeText(statePath, "[files]\n");
    const auto cachePath = env.cache() / "nythera-files";
    const auto report = env.work() / "diagnostic report.txt";
    auto ctx = window.makePageContext();
    int saveDialogs = 0;
    std::string status;
    ctx.chooseFile = [&](const FileDialogOptions& options, const auto& save) {
      TEST_CHECK(options.mode == FileDialogMode::Save);
      TEST_CHECK(options.extensions == std::vector<std::string>{"txt"});
      TEST_CHECK(options.defaultFilename == "nythera-files-diagnostics.txt");
      if (++saveDialogs > 1)
        save(report);
    };
    ctx.showStatus = [&](std::string message, bool error) {
      TEST_CHECK(!error);
      status = std::move(message);
    };
    Flex page;
    buildMaintenanceSettingsPage(page, ctx);
    std::vector<const Button*> buttons;
    collectNodes(&page, buttons);
    const auto click = [&](std::string_view title, std::size_t index = 0) {
      for (const auto* button : buttons)
        if (button->label() && button->label()->text() == title && index-- == 0) {
          const_cast<Button*>(button)->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
          return;
        }
      TEST_CHECK(false);
    };

    click("Export…");
    TEST_CHECK(!fs::exists(report) && status.empty());
    click("Export…");
    TEST_CHECK(status == "Diagnostic report exported.");
    const auto text = readText(report);
    for (const auto* field :
         {"Nythera Files version: ",
          "NytheraLib version: ",
          "Linux distribution: ",
          "Kernel version: ",
          "Compositor: Umbriel",
          "Optional dependencies",
          "ripgrep-all: "})
      TEST_CHECK(text.contains(field));
    TEST_CHECK(!text.contains("DIAGNOSTIC-SENTINEL") && !text.contains(env.root().string()));
    TEST_CHECK((fs::status(report).permissions() & fs::perms::group_all) == fs::perms::none);
    TEST_CHECK((fs::status(report).permissions() & fs::perms::others_all) == fs::perms::none);

    std::vector<const Label*> labels;
    collectNodes(&page, labels);
    for (const auto& path : {configPath, themePath, statePath, cachePath})
      TEST_CHECK(std::ranges::any_of(labels, [&](const auto* label) {
        return label->text() == path.string();
      }));

    for (const auto index : {0U, 2U, 3U, 4U})
      click("Open", index);
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (std::chrono::steady_clock::now() < deadline) {
      if (fs::exists(opened) && std::ranges::count(readText(opened), '\n') == 4)
        break;
      std::this_thread::sleep_for(10ms);
    }
    const auto launches = readText(opened);
    for (const auto& path : {log, configPath, themePath, statePath})
      TEST_CHECK(launches.contains(path.string() + "\n"));

    click("Open", 1);
    TEST_CHECK(manager.activeSession().path() == log.parent_path());
    click("Open", 5);
    TEST_CHECK(manager.activeSession().path() == cachePath);
  }

  static void runPreferenceColorPickerDialogTest() {
    const nythera::test::ScopedTestEnv env({.prefix = "files-color-picker-dialog"});
    filemanager::InheritedPreferences shellConfig;
    FileManagerSettings settings(shellConfig);
    FilesRuntimeState runtimeState;
    WaylandConnection wayland;
    RenderContext renderContext;
    ModalDialogHost host(wayland, renderContext, settings, runtimeState, {});

    bool presented = false;
    host.m_presentToplevelForTest =
        [&](ToplevelSurface&, ToplevelSurface*, ModalDialogHost::DialogSize size) {
          presented = true;
          TEST_CHECK(size.first == 440U);
        };

    const auto color = std::make_shared<Color>(hex("#336699CC"));
    std::optional<Color> applied;
    host.showDialog(
        "Edit Primary",
        {},
        {{"Cancel", 0, DialogChoiceStyle::Cancel}, {"Apply", 1, DialogChoiceStyle::Normal}},
        [color, &applied](int result) {
          if (result == 1)
            applied = *color;
        },
        nullptr,
        ModalDialogHost::CustomContent{
            .buildFields =
                [color](Flex& root, float) {
                  auto picker = std::make_unique<ColorPicker>();
                  picker->setFillWidth();
                  picker->setAlphaEnabled(true);
                  picker->setColor(*color);
                  picker->setOnColorChanged([color](const Color& next) { *color = next; });
                  root.addChild(std::move(picker));
                },
            .useMeasuredMinHeight = true,
            .selectDropdowns = true,
            .rememberSize = false,
            .preferredWidth = 440,
        }
    );
    TEST_CHECK(presented && host.m_root != nullptr);

    LayoutConstraints constraints;
    constraints.setExactWidth(440.0F);
    LayoutSize measured{};
    {
      auto transientMeasureRenderer = std::make_unique<WrappingRenderer>();
      measured = host.m_root->measure(*transientMeasureRenderer, constraints);
    }
    TEST_CHECK(measured.height > 0.0F);

    WrappingRenderer liveRenderer;
    host.m_root->rebindRenderer(liveRenderer);
    host.m_root->setSize(440.0F, measured.height);

    const auto nearColor = [](const Color& a, const Color& b) {
      return std::abs(a.r - b.r) < 0.01F
          && std::abs(a.g - b.g) < 0.01F
          && std::abs(a.b - b.b) < 0.01F
          && std::abs(a.a - b.a) < 0.01F;
    };
    std::vector<const ColorPicker*> pickers;
    collectNodes(host.m_root.get(), pickers);
    TEST_CHECK(pickers.size() == 1);
    TEST_CHECK(nearColor(pickers.front()->color(), hex("#336699CC")));
    const_cast<ColorPicker*>(pickers.front())->setColor(hex("#112233FF"));
    TEST_CHECK(nearColor(pickers.front()->color(), hex("#112233FF")));
    host.closeDialog(1);
    while (g_main_context_iteration(nullptr, FALSE)) {
    }
    TEST_CHECK(applied.has_value() && nearColor(*applied, hex("#336699CC")));
  }

  static void runGlobalSearchTests() {
    const nythera::test::ScopedTestEnv env({.prefix = "files-settings-search"});
    filemanager::InheritedPreferences shellConfig;
    FileManagerSettings settings(shellConfig);
    FilesRuntimeState runtimeState;
    WaylandConnection wayland;
    RenderContext renderContext;
    WrappingRenderer renderer;

    // FolderViewTarget mode omits sidebar and search input.
    {
      SettingsWindow folderWin(
          wayland,
          renderContext,
          shellConfig,
          settings,
          runtimeState,
          {},
          FolderViewTarget{.id = "downloads", .name = "Downloads", .path = "/tmp"}
      );
      folderWin.buildSceneForTesting(renderer, 660, 520);
      TEST_CHECK(folderWin.m_frame.sidebar() == nullptr);
      TEST_CHECK(folderWin.m_frame.searchInput() == nullptr);
    }

    SettingsWindow win(wayland, renderContext, shellConfig, settings, runtimeState, {});
    win.buildSceneForTesting(renderer, 860, 420);
    TEST_CHECK(win.m_frame.searchInput() != nullptr);
    TEST_CHECK(win.selectedCategory() == SettingsCategory::General);

    // Collapse Wastebin card in Files & Folders before searching for a Wastebin setting.
    win.m_disclosure.setExpanded("files_and_folders", "Wastebin", false);
    TEST_CHECK(!win.m_disclosure.isExpanded("files_and_folders", "Wastebin"));

    // Search for "Wastebin" across all categories.
    win.onSearchQueryChanged("Wastebin");
    win.buildSceneForTesting(renderer, 860, 420);
    TEST_CHECK(!win.m_searchIndex.entries().empty());

    // Verify all 11 categories are indexed.
    for (const auto& desc : kSettingsCategories) {
      TEST_CHECK(std::ranges::any_of(win.m_searchIndex.entries(), [&](const auto& entry) {
        return entry.categoryId == desc.id;
      }));
    }

    std::vector<const Button*> resultButtons;
    collectNodes(win.m_contentScroll, resultButtons);
    const auto wastebinResult = std::ranges::find_if(resultButtons, [](const Button* b) {
      return b->inputArea() != nullptr
          && b->inputArea()->tabFocusKey().starts_with("search-result:")
          && b->label() != nullptr
          && b->label()->text().contains("Wastebin");
    });
    TEST_CHECK(wastebinResult != resultButtons.end());

    // Modified-only filter hides unmodified search results.
    win.m_modifiedOnly = true;
    win.buildSceneForTesting(renderer, 860, 420);
    std::vector<const Button*> modifiedButtons;
    collectNodes(win.m_contentScroll, modifiedButtons);
    TEST_CHECK(std::ranges::none_of(modifiedButtons, [](const Button* b) {
      return b->inputArea() != nullptr
          && b->inputArea()->tabFocusKey().starts_with("search-result:");
    }));

    // Clearing modifiedOnly restores search results, and clearing search restores category view.
    win.m_modifiedOnly = false;
    win.buildSceneForTesting(renderer, 860, 420);
    resultButtons.clear();
    collectNodes(win.m_contentScroll, resultButtons);
    const auto targetResult = std::ranges::find_if(resultButtons, [](const Button* b) {
      return b->inputArea() != nullptr
          && b->inputArea()->tabFocusKey().starts_with("search-result:files.")
          && b->label() != nullptr
          && b->label()->text().contains("Wastebin");
    });
    TEST_CHECK(targetResult != resultButtons.end());

    // Click the search result to navigate to Files & Folders, expand Wastebin, clear search, and
    // scroll.
    float rx = 0.0F;
    float ry = 0.0F;
    Node::absolutePosition(*targetResult, rx, ry);
    rx += (*targetResult)->width() * 0.5F;
    ry += (*targetResult)->height() * 0.5F;
    win.m_window.input().pointerEnter(rx, ry, 1);
    TEST_CHECK(win.m_window.input().pointerButton(rx, ry, BTN_LEFT, true, 1, 1, false));
    TEST_CHECK(win.m_window.input().pointerButton(rx, ry, BTN_LEFT, false, 2, 2, false));

    win.buildSceneForTesting(renderer, 860, 420);
    TEST_CHECK(win.selectedCategory() == SettingsCategory::FilesAndFolders);
    TEST_CHECK(win.m_searchQuery.empty());
    TEST_CHECK(win.m_disclosure.isExpanded("files_and_folders", "Wastebin"));
    TEST_CHECK(win.m_nav.pendingScrollTargetKey().empty());
    TEST_CHECK(win.m_contentScrollState.offset > 0.0F);

    // Clearing search manually restores the active category view.
    win.onSearchQueryChanged("Menu bar");
    win.buildSceneForTesting(renderer, 860, 420);
    TEST_CHECK(!win.m_searchQuery.empty());
    win.onSearchQueryChanged("");
    win.buildSceneForTesting(renderer, 860, 420);
    TEST_CHECK(win.m_searchQuery.empty());
    TEST_CHECK(win.selectedCategory() == SettingsCategory::FilesAndFolders);
  }
};

int main(int argc, char** argv) {
  return nythera::test::runTest([&] {
    using Tests = FileManagerTestAccess;
    TEST_CHECK(argc == 1 || argc == 2);
    const std::string_view part = argc == 2 ? argv[1] : "";
    if (argc == 1) {
      Tests::runWindowAndCategoryTests();
      Tests::runModifiedFilterTests();
      Tests::runGlobalSearchTests();
    } else if (part == "--preferences") {
      Tests::runResetWithIncludesAndSymlinksTest();
      Tests::runStage3BFilesAndFoldersPageTest();
      Tests::runLiveFolderWidthTest();
      Tests::runListColumnCategoryTest();
    } else if (part == "--colours") {
      Tests::runColourEditorTests();
      Tests::runPreferenceColorPickerDialogTest();
    } else if (part == "--shortcuts")
      Tests::runShortcutEditorTest();
    else if (part == "--caches")
      Tests::runCacheManagementTest();
    else if (part == "--dependencies")
      Tests::runOptionalDependenciesTest();
    else if (part == "--logging")
      Tests::runLoggingAndDiagnosticsTest();
    else
      TEST_CHECK(false);
  });
}

#include "core/build_info.h"
#include "core/files/resource_paths.h"
#include "core/input/key_modifiers.h"
#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/app/file_manager.h"
#include "filemanager/app/files_identity.h"
#include "filemanager/archive/file_archive_actions.h"
#include "filemanager/settings/inline_settings_hint.h"
#include "render/core/renderer.h"
#include "render/scene/input_area.h"
#include "render/scene/rect_node.h"
#include "test_isolation.h"
#include "test_wrapping_renderer.h"
#include "ui/controls/application_menu_bar.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/image.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/select.h"
#include "ui/controls/select_popup_context.h"
#include "ui/controls/separator.h"
#include "ui/dialogs/dialog_background_artwork.h"
#include "ui/dialogs/file_dialog.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace {

  using filemanager::test::WrappingRenderer;

  const RectNode* backgroundRect(const Flex* flex) {
    if (flex == nullptr)
      return nullptr;
    for (const auto& child : flex->children()) {
      if (const auto* rect = dynamic_cast<const RectNode*>(child.get()))
        return rect;
    }
    return nullptr;
  }

  void collectLabels(const Node* node, std::vector<const Label*>& out) {
    if (node == nullptr)
      return;
    if (const auto* label = dynamic_cast<const Label*>(node))
      out.push_back(label);
    for (const auto& child : node->children())
      collectLabels(child.get(), out);
  }

  void collectLabelTexts(const Node* node, std::vector<std::string>& out) {
    std::vector<const Label*> labels;
    collectLabels(node, labels);
    for (const auto* label : labels)
      out.push_back(label->text());
  }

  bool containsText(const std::vector<std::string>& texts, std::string_view needle) {
    return std::ranges::any_of(texts, [needle](const std::string& text) { return text == needle; });
  }

  std::vector<ContextMenuControlEntry>
  interactiveOnly(const std::vector<ContextMenuControlEntry>& entries) {
    std::vector<ContextMenuControlEntry> out;
    for (const auto& entry : entries) {
      if (!entry.separator && !entry.header)
        out.push_back(entry);
    }
    return out;
  }

  void verifyHelpEntries(const std::vector<ContextMenuControlEntry>& entries) {
    const auto items = interactiveOnly(entries);
    TEST_CHECK(items.size() == 5);

    constexpr std::array<int, 5> expectedIds{
        filemanager::menu_id::kKeyboardShortcuts,
        filemanager::menu_id::kPatchNotes,
        filemanager::menu_id::kReportBug,
        filemanager::menu_id::kGitHub,
        filemanager::menu_id::kAboutFiles,
    };
    constexpr std::array<std::string_view, 5> expectedLabels{
        "Keyboard Shortcuts",
        "Patch Notes",
        "Report a Bug\xE2\x80\xA6",
        "Nythera Files on GitHub",
        "About Nythera Files",
    };
    constexpr std::array<std::string_view, 5> expectedGlyphs{
        "keyboard",
        "notes",
        "bug",
        "brand-github",
        "info-circle",
    };

    for (std::size_t i = 0; i < items.size(); ++i) {
      TEST_CHECK(items[i].id == expectedIds[i]);
      TEST_CHECK(items[i].label == expectedLabels[i]);
      TEST_CHECK(items[i].enabled);
      TEST_CHECK(items[i].actionGlyph == expectedGlyphs[i]);
    }
  }

  Palette
  makeTestPalette(Color primary, Color surfaceLow, Color surfaceContainer, Color onSurface) {
    Palette p{};
    p.primary = primary;
    p.onPrimary = rgba(1.0F, 1.0F, 1.0F, 1.0F);
    p.primaryContainer = primary;
    p.onPrimaryContainer = onSurface;
    p.secondary = primary;
    p.onSecondary = onSurface;
    p.secondaryContainer = surfaceContainer;
    p.onSecondaryContainer = onSurface;
    p.tertiary = primary;
    p.onTertiary = onSurface;
    p.tertiaryContainer = surfaceContainer;
    p.onTertiaryContainer = onSurface;
    p.error = rgba(0.9F, 0.2F, 0.2F, 1.0F);
    p.onError = rgba(1.0F, 1.0F, 1.0F, 1.0F);
    p.errorContainer = surfaceContainer;
    p.onErrorContainer = onSurface;
    p.surface = surfaceLow;
    p.onSurface = onSurface;
    p.onSurfaceVariant = rgba(onSurface.r * 0.7F, onSurface.g * 0.7F, onSurface.b * 0.7F, 1.0F);
    p.surfaceContainerLow = surfaceLow;
    p.surfaceContainer = surfaceContainer;
    p.surfaceContainerHigh = surfaceContainer;
    p.surfaceContainerHighest = surfaceContainer;
    p.outlineVariant = rgba(0.4F, 0.4F, 0.45F, 1.0F);
    p.shadow = rgba(0.0F, 0.0F, 0.0F, 1.0F);
    p.scrim = rgba(0.0F, 0.0F, 0.0F, 0.6F);
    p.hover = surfaceContainer;
    p.onHover = onSurface;
    return p;
  }

} // namespace

class FileManagerTestAccess {
public:
#ifdef NYTHERA_FILES_ARCHIVES
  static void validateArchiveUi(FileManager& manager, const std::filesystem::path& directory) {
    using namespace filemanager::menu_id;
    auto& session = manager.activeSession();
    auto& tab = manager.activeTab();
    const auto zip = directory / "download.zip";
    const auto tgz = directory / "report.tgz";
    const auto text = directory / "ordinary.txt";
    session.entries() = {
        {.name = "download.zip", .absPath = zip},
        {.name = "report.tgz", .absPath = tgz},
        {.name = "ordinary.txt", .absPath = text}
    };
    session.m_directoryWritablePath = directory;
    session.m_directoryWritable = true;
    tab.setSelection({zip.native(), tgz.native()}, zip, tab.selectionAnchor());
    {
      const auto sevenZip = directory / "private.7z";
      session.entries().push_back({.name = "private.7z", .absPath = sevenZip});
      tab.selectSingle(sevenZip, false);
      const nythera::test::ScopedEnvVar missingTools(
          "PATH",
          (directory / "no-optional-tools").native()
      );
      int opened = 0;
      filemanager::InlineSettingsHint hint([&] { ++opened; });
      manager.m_status.m_selectionDependencyHint = &hint;
      manager.m_preview.syncSelectionDependencyHint();
      TEST_CHECK(hint.visible() && hint.message().text() == "Encrypted 7z unavailable —");
      TEST_CHECK(!hint.message().hitTestVisible() && hint.settingsLink().text() == "see Settings");
      hint.settingsLink().dispatchKey(XKB_KEY_Return, 0, 0, true);
      TEST_CHECK(opened == 1);
      manager.m_status.m_selectionDependencyHint = nullptr;
      tab.setSelection({zip.native(), tgz.native()}, zip, tab.selectionAnchor());
      session.entries().pop_back();
    }
    auto archiveMenu = manager.m_menus.archiveMenuEntries();
    TEST_CHECK(
        archiveMenu.size() == 2
        && archiveMenu[0].id == kArchiveCompress
        && archiveMenu[1].id == kArchiveExtract
    );
    TEST_CHECK(archiveMenu[0].submenuEntries.front().label == R"(Compress to "Archive.tar.gz")");
    TEST_CHECK(archiveMenu[1].submenuEntries.size() == 3);
    const auto tools = manager.m_menus.toolsMenuEntries();
    const auto extract = std::ranges::find(tools, kArchiveExtract, &ContextMenuControlEntry::id);
    TEST_CHECK(extract != tools.end() && extract->submenuEntries[2].id == kExtractTo);
    tab.setSelection({zip.native(), tgz.native(), text.native()}, zip, tab.selectionAnchor());
    archiveMenu = manager.m_menus.archiveMenuEntries();
    TEST_CHECK(archiveMenu.size() == 1 && archiveMenu.front().id == kArchiveCompress);
    tab.setSelection({zip.native(), tgz.native()}, tab.selectedPath(), tab.selectionAnchor());

    class Picker : public FileDialogPresenter {
    public:
      int opens = 0;
      bool openFileDialog() override {
        ++opens;
        return true;
      }
      void closeFileDialogWithoutResult() override {}
    } picker;
    FileDialog::setPresenter(&picker);
    const auto restore = nythera::test::makeScopeExit([] {
      FileDialog::cancelIfPending();
      FileDialog::setPresenter(nullptr);
    });
    TEST_CHECK(manager.m_archive.activateArchiveAction(kExtractTo));
    TEST_CHECK(
        picker.opens == 1 && FileDialog::currentOptions().mode == FileDialogMode::SelectFolder
    );
    FileDialog::complete(std::nullopt);
    TEST_CHECK(manager.m_operations.operations().empty());
    const auto previousWindowState = manager.m_windowOpen;
    manager.m_windowOpen = true;
    TEST_CHECK(manager.m_archive.activateArchiveAction(kExtractTo));
    TEST_CHECK(picker.opens == 2);
    FileDialog::complete(directory);
    manager.m_windowOpen = previousWindowState;
    const auto& submitted = manager.m_operations.operations();
    TEST_CHECK(submitted.size() == 2 && submitted[0].id != submitted[1].id);
    TEST_CHECK(submitted[0].source != submitted[1].source);
    TEST_CHECK(submitted[0].destination == directory && submitted[1].destination == directory);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (manager.m_operations.active() && std::chrono::steady_clock::now() < deadline) {
      while (g_main_context_iteration(nullptr, false)) {
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(!manager.m_operations.active());

    auto& modal = manager.m_modalDialog;
    WrappingRenderer renderer;
    modal.m_initialLayoutRendererForTest = &renderer;
    std::pair<std::uint32_t, std::uint32_t> dialogSize;
    modal.m_presentToplevelForTest = [&](ToplevelSurface&, ToplevelSurface*, auto size) {
      dialogSize = std::move(size);
    };
    manager.m_compression.show({zip.native(), tgz.native()}, "Archive", false);
    TEST_CHECK(modal.m_root != nullptr);
    modal.prepareInitialLayout();
    TEST_CHECK(dialogSize.second > 0 && dialogSize.second < modal.normalHeight());
    const auto layout = [&] {
      modal.m_root->setSize(dialogSize.first, dialogSize.second);
      modal.m_root->layout(renderer);
    };
    layout();
    std::vector<std::string> labels;
    collectLabelTexts(modal.m_root.get(), labels);
    TEST_CHECK(containsText(labels, ".tar.gz") && containsText(labels, "Compression settings"));
    TEST_CHECK(containsText(labels, "Password protection"));
    const auto find = [&](const auto& walk, Node& node, std::string_view name) -> Button* {
      if (auto* button = dynamic_cast<Button*>(&node)) {
        std::vector<std::string> texts;
        collectLabelTexts(button, texts);
        if (containsText(texts, name))
          return button;
      }
      for (const auto& child : node.children())
        if (auto* button = walk(walk, *child, name))
          return button;
      return nullptr;
    };
    std::vector<Select*> selectors;
    const auto findSelect = [&](const auto& walk, Node& node) -> void {
      if (auto* select = dynamic_cast<Select*>(&node))
        selectors.push_back(select);
      for (const auto& child : node.children())
        walk(walk, *child);
    };
    findSelect(findSelect, *modal.m_root);
    TEST_CHECK(selectors.size() == 2);
    auto* formats = selectors.front();
    auto* methods = selectors.back();
    auto* password = find(find, *modal.m_root, "Password protection");
    auto* settings = find(find, *modal.m_root, "Compression settings");
    auto* browse = find(find, *modal.m_root, "Browse…");
    TEST_CHECK(formats->selectedText() == "TAR.GZ");
    TEST_CHECK(password && password->visible() && !password->enabled());
    TEST_CHECK(settings && browse);
    auto* destinationRow = browse->parent();
    TEST_CHECK(destinationRow && destinationRow->children().size() == 2);
    const auto* destination = dynamic_cast<const Input*>(destinationRow->children().front().get());
    TEST_CHECK(destination && destination->width() > browse->width());
    TEST_CHECK(destination->height() == browse->height() && destination->y() == browse->y());
    TEST_CHECK(browse->x() + browse->width() == destinationRow->width());
    class TestDropdown final : public SelectPopupContext {
    public:
      std::vector<std::string> options;
      DropdownCallbacks callbacks;
      void openSelectDropdown(const DropdownRequest& request, DropdownCallbacks next) override {
        options = request.options;
        callbacks = std::move(next);
      }
      void closeSelectDropdown() override {
        if (auto dismiss = std::exchange(callbacks, {}).onDismiss)
          dismiss();
      }
      bool isSelectDropdownOpen() const override { return static_cast<bool>(callbacks.onDismiss); }
    } dropdown;
    modal.m_root->setPopupContext(&dropdown);
    const auto click = [](InputArea* area) {
      area->dispatchPress(5, 5, BTN_LEFT, true);
      area->dispatchPress(5, 5, BTN_LEFT, false);
    };
    const auto options = [&](Select& select) {
      for (const auto& child : select.children())
        if (auto* area = dynamic_cast<InputArea*>(child.get()))
          click(area);
      TEST_CHECK(dropdown.isSelectDropdownOpen());
      dropdown.closeSelectDropdown();
      return dropdown.options;
    };
    const auto formatOptions = options(*formats);
    TEST_CHECK(std::ranges::is_sorted(formatOptions));
    TEST_CHECK(!containsText(formatOptions, "Gzip"));
    const auto selectFormat = [&](std::string_view title) {
      const auto found = std::ranges::find(formatOptions, title);
      TEST_CHECK(found != formatOptions.end());
      formats->setSelectedIndex(found - formatOptions.begin());
    };
    selectFormat("ZIP");
    labels.clear();
    collectLabelTexts(modal.m_root.get(), labels);
    TEST_CHECK(containsText(labels, ".zip") && !containsText(labels, ".tar.gz"));
    TEST_CHECK(password->enabled() == filemanager::archive_backend::canEncryptZip());
    const auto fitted = [&] {
      std::optional<float> height;
      TEST_CHECK(modal.m_customContent->onInitialLayout(renderer, dialogSize.second, height));
      return height.value();
    };
    layout();
    const float collapsedHeight = fitted();
    const auto toggleSettings = [&] {
      click(settings->inputArea());
      layout();
    };
    toggleSettings();
    TEST_CHECK(fitted() > collapsedHeight);
    const auto zipMethods = options(*methods);
    TEST_CHECK(zipMethods == (std::vector<std::string>{"Deflate", "Store"}));
    TEST_CHECK(methods->selectedText() == "Deflate");
    auto* normal = find(find, *modal.m_root, "Normal");
    TEST_CHECK(normal && normal->variant() == ButtonVariant::Primary && normal->enabled());
    methods->setSelectedIndex(1);
    TEST_CHECK(methods->selectedText() == "Store" && !normal->enabled());
    selectFormat("TAR");
    TEST_CHECK(!methods->parent()->visible() && !normal->enabled());
    if (containsText(formatOptions, "7z")) {
      const nythera::test::ScopedEnvVar missingTools(
          "PATH",
          (directory / "no-optional-tools").native()
      );
      selectFormat("7z");
      layout();
      labels.clear();
      collectLabelTexts(modal.m_root.get(), labels);
      TEST_CHECK(
          containsText(labels, "Encrypted 7z unavailable —") && containsText(labels, "see Settings")
      );
      TEST_CHECK(!password->enabled());
      const auto sevenZipMethods = options(*methods);
      TEST_CHECK(sevenZipMethods == (std::vector<std::string>{"Copy", "Deflate", "LZMA", "LZMA2"}));
      TEST_CHECK(methods->selectedText() == "LZMA2" && normal->enabled());
      methods->setSelectedIndex(0);
      TEST_CHECK(!normal->enabled());
    }
    selectFormat("ZIP");
    TEST_CHECK(methods->selectedText() == "Deflate" && normal->enabled());
    toggleSettings();
    TEST_CHECK(fitted() == collapsedHeight);
    modal.forceCloseImmediate();
    modal.m_presentToplevelForTest = {};
    modal.m_initialLayoutRendererForTest = nullptr;
    tab.clearSelection();
    session.entries().clear();
  }
#endif

  static void run(const std::filesystem::path& browseDir) {
    const Palette initialPalette = makeTestPalette(
        rgba(0.85F, 0.12F, 0.32F, 1.0F),
        rgba(0.08F, 0.08F, 0.11F, 1.0F),
        rgba(0.14F, 0.14F, 0.19F, 1.0F),
        rgba(0.95F, 0.95F, 0.97F, 1.0F)
    );
    setPalette(initialPalette);

    FileManager manager(browseDir.string());
    WrappingRenderer renderer;

#ifdef NYTHERA_FILES_ARCHIVES
    validateArchiveUi(manager, browseDir);
#endif

    {
      const nythera::test::ScopedEnvVar missingTools(
          "PATH",
          (browseDir / "no-optional-tools").native()
      );
      auto& tab = manager.activeTab();
      const auto video = browseDir / "sample.mp4";
      tab.session.entries() = {{.name = "sample.mp4", .absPath = video, .type = "video/mp4"}};
      tab.selectSingle(video, false);
      int opened = 0;
      filemanager::InlineSettingsHint hint([&] { ++opened; });
      manager.m_status.m_selectionDependencyHint = &hint;
      manager.m_preview.syncSelectionDependencyHint();
      TEST_CHECK(hint.visible() && hint.message().text() == "Video filmstrips unavailable —");
      TEST_CHECK(!hint.message().hitTestVisible() && hint.settingsLink().text() == "see Settings");
      hint.settingsLink().dispatchKey(XKB_KEY_Return, 0, 0, true);
      TEST_CHECK(opened == 1);
      manager.m_status.m_selectionDependencyHint = nullptr;
      tab.clearSelection();
      tab.session.entries().clear();
    }

    // 1. Help entries in both normal and Wastebin browsing states.
    verifyHelpEntries(manager.helpMenuEntries());
    manager.activeSession().m_browsingTrash = true;
    verifyHelpEntries(manager.helpMenuEntries());
    manager.activeSession().m_browsingTrash = false;

    // 2. Normal menu bar and collapsed hamburger menu exposure.
    Flex root;
    root.setDirection(FlexDirection::Vertical);
    root.setAlign(FlexAlign::Stretch);
    root.setPadding(8.0F);
    root.addChild(manager.m_window.buildHeaderAppBar());
    manager.m_window.addWindowResizeAreas(root);
    InputDispatcher dispatcher;
    dispatcher.setSceneRoot(&root);
    const auto areaAtCenter = [&dispatcher](const Node* node) {
      float x = 0.0F, y = 0.0F;
      Node::absolutePosition(node, x, y);
      return dispatcher.inputAreaAt(x + node->width() / 2.0F, y + node->height() / 2.0F);
    };
    const auto layoutWindow = [&](float width, float height) {
      root.setSize(width, height);
      root.layout(renderer);
      manager.m_window.layoutWindowDragAreas(renderer, width, height);
      const std::array<std::pair<float, float>, 8> edgePoints{{
          {width / 2.0F, 3.0F},
          {width / 2.0F, height - 3.0F},
          {3.0F, height / 2.0F},
          {width - 3.0F, height / 2.0F},
          {3.0F, 3.0F},
          {width - 3.0F, 3.0F},
          {3.0F, height - 3.0F},
          {width - 3.0F, height - 3.0F},
      }};
      for (std::size_t i = 0; i < edgePoints.size(); ++i) {
        const auto [x, y] = edgePoints[i];
        TEST_CHECK(dispatcher.inputAreaAt(x, y) == manager.m_window.m_windowResizeAreas[i]);
      }
      TEST_CHECK(dispatcher.inputAreaAt(width / 2.0F, height / 2.0F) == nullptr);
    };
    const auto& bar = manager.m_menus.m_applicationMenuBar;
    TEST_CHECK(bar);
    const auto* helpButton = bar->menuButton(filemanager::menu_id::kHelpMenuIndex);
    TEST_CHECK(helpButton && helpButton->label() && helpButton->label()->text() == "Help");
    const auto* items = helpButton->parent();
    const auto* compact = bar->compactMenuButton();
    TEST_CHECK(items && compact);

    manager.m_menus.syncResponsiveMenuBar(1120);
    layoutWindow(1120.0F, 760.0F);
    TEST_CHECK(
        areaAtCenter(manager.m_window.m_appBar->brandContainer())
        == manager.m_window.m_windowMoveArea
    );
    TEST_CHECK(manager.m_window.m_appBar->brandVisible());
    TEST_CHECK(manager.m_window.m_appBar->brandPrefixLabel()->text() == "NYTHERA");
    TEST_CHECK(manager.m_window.m_appBar->brandApplicationLabel()->text() == "FILES");
    TEST_CHECK(manager.m_window.m_appBar->brandApplicationLabel()->visible());

    // Branding modes update the shared branded application bar live.
    TEST_CHECK(manager.m_settings.setBrandingMode(filemanager::BrandingMode::Compact));
    manager.m_window.updateAdminHeaderUi();
    TEST_CHECK(manager.m_window.m_appBar->brandVisible());
    TEST_CHECK(manager.m_window.m_appBar->brandPrefixLabel()->text() == "N");
    TEST_CHECK(!manager.m_window.m_appBar->brandApplicationLabel()->visible());

    TEST_CHECK(manager.m_settings.setBrandingMode(filemanager::BrandingMode::Off));
    manager.m_window.updateAdminHeaderUi();
    TEST_CHECK(!manager.m_window.m_appBar->brandVisible());

    TEST_CHECK(manager.m_settings.setBrandingMode(filemanager::BrandingMode::ApplicationNameOnly));
    manager.m_window.updateAdminHeaderUi();
    TEST_CHECK(manager.m_window.m_appBar->brandVisible());
    TEST_CHECK(!manager.m_window.m_appBar->brandPrefixLabel()->visible());
    TEST_CHECK(manager.m_window.m_appBar->brandApplicationLabel()->visible());

    TEST_CHECK(manager.m_settings.setBrandingMode(filemanager::BrandingMode::Full));
    manager.m_window.updateAdminHeaderUi();
    TEST_CHECK(manager.m_window.m_appBar->brandVisible());
    TEST_CHECK(manager.m_window.m_appBar->brandPrefixLabel()->text() == "NYTHERA");
    TEST_CHECK(manager.m_window.m_appBar->brandPrefixLabel()->visible());
    TEST_CHECK(manager.m_window.m_appBar->brandApplicationLabel()->visible());
    TEST_CHECK(dispatcher.inputAreaAt(12.0F, 12.0F) == manager.m_window.m_windowMoveArea);
    TEST_CHECK(areaAtCenter(helpButton) == helpButton->inputArea());
    TEST_CHECK(items->visible());
    TEST_CHECK(!compact->visible());

    const auto directHelp =
        manager.m_menus.applicationMenuEntries(filemanager::menu_id::kHelpMenuIndex);
    TEST_CHECK(directHelp.has_value());
    verifyHelpEntries(*directHelp);

    const auto directFile = manager.m_menus.applicationMenuEntries(0);
    TEST_CHECK(directFile.has_value());
    TEST_CHECK(std::ranges::none_of(*directFile, [](const auto& entry) {
      return entry.id == filemanager::menu_id::kCompactHelpMenu;
    }));

    // Narrow width collapse exposes Help in the hamburger menu.
    manager.m_menus.syncResponsiveMenuBar(500);
    layoutWindow(560.0F, 380.0F);
    TEST_CHECK(areaAtCenter(compact) == compact->inputArea());
    TEST_CHECK(!items->visible());
    TEST_CHECK(compact->visible());
    const auto collapsedByWidth = manager.m_menus.applicationMenuEntries(0);
    TEST_CHECK(collapsedByWidth.has_value());
    const auto compactHelpIt = std::ranges::find_if(*collapsedByWidth, [](const auto& entry) {
      return entry.id == filemanager::menu_id::kCompactHelpMenu;
    });
    TEST_CHECK(compactHelpIt != collapsedByWidth->end());
    TEST_CHECK(compactHelpIt->label == "Help");
    TEST_CHECK(compactHelpIt->hasSubmenu);
    verifyHelpEntries(compactHelpIt->submenuEntries);
    for (const int expectedCompactId :
         {filemanager::menu_id::kCompactEditMenu,
          filemanager::menu_id::kCompactViewMenu,
          filemanager::menu_id::kCompactToolsMenu,
          filemanager::menu_id::kCompactHelpMenu}) {
      TEST_CHECK(std::ranges::any_of(*collapsedByWidth, [expectedCompactId](const auto& entry) {
        return entry.id == expectedCompactId;
      }));
    }

    // Menu bar preference toggle collapse at wide width also exposes Help in the hamburger menu.
    manager.m_menus.syncResponsiveMenuBar(1120);
    TEST_CHECK(manager.m_menus.m_showApplicationMenuBar);
    manager.activateContextMenuEntry({.id = filemanager::menu_id::kShowMenuBar});
    TEST_CHECK(!manager.m_menus.m_showApplicationMenuBar);
    manager.m_menus.syncResponsiveMenuBar(1120);
    TEST_CHECK(!items->visible());
    TEST_CHECK(compact->visible());
    const auto collapsedByPref = manager.m_menus.applicationMenuEntries(0);
    TEST_CHECK(collapsedByPref.has_value());
    const auto compactPrefHelp = std::ranges::find_if(*collapsedByPref, [](const auto& entry) {
      return entry.id == filemanager::menu_id::kCompactHelpMenu;
    });
    TEST_CHECK(compactPrefHelp != collapsedByPref->end());
    verifyHelpEntries(compactPrefHelp->submenuEntries);

    // Restore preference and verify existing View/Edit actions still work.
    manager.activateContextMenuEntry({.id = filemanager::menu_id::kShowMenuBar});
    TEST_CHECK(manager.m_menus.m_showApplicationMenuBar);
    manager.m_menus.syncResponsiveMenuBar(1120);
    TEST_CHECK(items->visible());

    TEST_CHECK(!manager.m_workspace.activeListHeader().gridMode());
    manager.activateContextMenuEntry({.id = filemanager::menu_id::kGridView});
    TEST_CHECK(manager.m_workspace.activeListHeader().gridMode());
    manager.activateContextMenuEntry({.id = filemanager::menu_id::kListView});
    TEST_CHECK(!manager.m_workspace.activeListHeader().gridMode());

    manager.m_menus.detachUi();

    // 3. External URL actions (Report a Bug & GitHub) + failure status handling.
    std::vector<std::string> openedUrls;
    bool openShouldSucceed = true;
    manager.m_helpDialog.m_callbacks.openUrl = [&](const std::string& url) {
      openedUrls.push_back(url);
      return openShouldSucceed;
    };

    manager.activateContextMenuEntry({.id = filemanager::menu_id::kPatchNotes});
    TEST_CHECK(openedUrls.size() == 1);
    TEST_CHECK(openedUrls.back() == "https://github.com/Nythera-Dev/Nythera-Files/tree/changelog");

    manager.activateContextMenuEntry({.id = filemanager::menu_id::kReportBug});
    TEST_CHECK(openedUrls.size() == 2);
    TEST_CHECK(openedUrls.back() == "https://github.com/Nythera-Dev/Nythera-Files/issues");

    manager.activateContextMenuEntry({.id = filemanager::menu_id::kGitHub});
    TEST_CHECK(openedUrls.size() == 3);
    TEST_CHECK(openedUrls.back() == "https://github.com/Nythera-Dev/Nythera-Files");

    openShouldSucceed = false;
    manager.activateContextMenuEntry({.id = filemanager::menu_id::kReportBug});
    TEST_CHECK(openedUrls.size() == 4);
    TEST_CHECK(manager.m_status.m_statusMessage == "Could not open link in default browser");
    openShouldSucceed = true;

    // 3b. Ctrl+Shift+N creates a New Folder on both shifted XKB_KEY_N and lowercase XKB_KEY_n.
    {
      const auto waitForPredicate = [](auto&& predicate) {
        bool timedOut = false;
        const guint timer = g_timeout_add(
            5000,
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
        TEST_CHECK(!timedOut && predicate());
        while (g_main_context_iteration(nullptr, FALSE)) {
        }
      };

      auto& tab = manager.activeTab();
      auto& session = tab.session;
      manager.m_navigation.navigate(browseDir, false);
      waitForPredicate([&] { return !session.loading() && manager.currentDirectoryWritable(); });
      session.closeMonitor();

      manager.m_input.handleWindowKeyEvent(
          KeyboardEvent{
              .sym = XKB_KEY_N,
              .modifiers = KeyMod::Ctrl | KeyMod::Shift,
              .pressed = true
          }
      );
      waitForPredicate([&] { return !manager.m_operations.active() && !session.loading(); });
      session.closeMonitor();
      const auto firstFolder = browseDir / "New Folder";
      TEST_CHECK(std::filesystem::is_directory(firstFolder));
      TEST_CHECK(tab.selectedPath() && *tab.selectedPath() == firstFolder);
      TEST_CHECK(
          manager.m_inlineEdit.m_pendingInlineRenamePath
          && *manager.m_inlineEdit.m_pendingInlineRenamePath == firstFolder
      );

      manager.m_inlineEdit.m_pendingInlineRenamePath.reset();
      manager.m_input.handleWindowKeyEvent(
          KeyboardEvent{
              .sym = XKB_KEY_n,
              .modifiers = KeyMod::Ctrl | KeyMod::Shift,
              .pressed = true
          }
      );
      waitForPredicate([&] { return !manager.m_operations.active() && !session.loading(); });
      session.closeMonitor();
      const auto secondFolder = browseDir / "New Folder 2";
      TEST_CHECK(std::filesystem::is_directory(secondFolder));
      TEST_CHECK(tab.selectedPath() && *tab.selectedPath() == secondFolder);
      TEST_CHECK(
          manager.m_inlineEdit.m_pendingInlineRenamePath
          && *manager.m_inlineEdit.m_pendingInlineRenamePath == secondFolder
      );

      manager.m_inlineEdit.m_pendingInlineRenamePath.reset();
      manager.m_input.handleWindowKeyEvent(
          KeyboardEvent{
              .sym = XKB_KEY_N,
              .modifiers = KeyMod::Ctrl | KeyMod::Shift | KeyMod::Alt,
              .pressed = true
          }
      );
      TEST_CHECK(!manager.m_operations.active());
      TEST_CHECK(!std::filesystem::exists(browseDir / "New Folder 3"));

      session.m_browsingTrash = true;
      manager.m_input.handleWindowKeyEvent(
          KeyboardEvent{
              .sym = XKB_KEY_N,
              .modifiers = KeyMod::Ctrl | KeyMod::Shift,
              .pressed = true
          }
      );
      TEST_CHECK(!manager.m_operations.active());
      TEST_CHECK(!std::filesystem::exists(browseDir / "New Folder 3"));
      session.m_browsingTrash = false;
    }

    // 4. Keyboard Shortcuts dialog tree, scrolling, verified shortcuts, and theme updates.
    {
      TEST_CHECK(manager.m_settings.setShortcut({"refresh", 0}, KeyChord{XKB_KEY_F7, 0}));
      auto& modal = manager.m_modalDialog;
      modal.m_title = "Keyboard Shortcuts";
      modal.m_message.clear();
      modal.m_choices = {{"Close", 0}};
      modal.m_customContent = manager.m_helpDialog.makeShortcutsCustomContent();
      modal.buildDialog(540.0F);

      TEST_CHECK(
          std::ranges::count_if(
              modal.m_root->children(),
              [](const auto& child) {
                return dynamic_cast<const DialogBackgroundArtwork*>(child.get()) != nullptr;
              }
          )
          == 2
      );
      TEST_CHECK(modal.m_deleteWarning == nullptr);
      TEST_CHECK(
          modal.m_footer && dynamic_cast<const Separator*>(modal.m_footer->children().front().get())
      );
      TEST_CHECK(
          modal.m_spacer != nullptr
          && !modal.m_spacer->visible()
          && !modal.m_spacer->participatesInLayout()
      );
      TEST_CHECK(manager.m_helpDialog.m_shortcutsScroll != nullptr);
      TEST_CHECK(manager.m_helpDialog.m_shortcutsClose != nullptr);
      TEST_CHECK(manager.m_helpDialog.m_shortcutsClose->label() != nullptr);
      TEST_CHECK(manager.m_helpDialog.m_shortcutsClose->label()->text() == "Close");
      TEST_CHECK(modal.m_cards.size() == manager.m_helpDialog.shortcutGroups().size());

      const auto* rootBg = backgroundRect(modal.m_root.get());
      TEST_CHECK(rootBg != nullptr);
      TEST_CHECK(rootBg->style().corners.tl == CornerShape::Convex);
      TEST_CHECK(rootBg->style().corners.br == CornerShape::Convex);
      TEST_CHECK(rootBg->style().border == initialPalette.primary);

      std::vector<std::string> texts;
      collectLabelTexts(modal.m_root.get(), texts);
      TEST_CHECK(containsText(texts, "Keyboard Shortcuts"));
      TEST_CHECK(containsText(texts, "Close"));
      for (const auto& group : manager.m_helpDialog.shortcutGroups()) {
        TEST_CHECK(containsText(texts, group.title));
        for (const auto& entry : group.entries) {
          TEST_CHECK(containsText(texts, entry.action));
          TEST_CHECK(containsText(texts, entry.shortcut));
        }
      }
      TEST_CHECK(containsText(texts, "New Folder"));
      TEST_CHECK(containsText(texts, "Ctrl + Shift + N"));
      TEST_CHECK(containsText(texts, "F7 / Ctrl + R"));
      TEST_CHECK(containsText(texts, "Search Files and Folders"));
      TEST_CHECK(containsText(texts, "Ctrl + F"));

      // Constrain dialog height to verify ScrollView scrollability and keyboard scrolling.
      modal.m_root->setSize(540.0F, 320.0F);
      modal.m_root->layout(renderer);
      auto* scroll = manager.m_helpDialog.m_shortcutsScroll;
      TEST_CHECK(scroll->scrollable());
      TEST_CHECK(scroll->maxScrollOffset() > 0.0F);
      TEST_CHECK(scroll->scrollOffset() == 0.0F);

      TEST_CHECK(
          modal.m_customContent->onKeyEvent(KeyboardEvent{.sym = XKB_KEY_Down, .pressed = true})
      );
      TEST_CHECK(scroll->scrollOffset() > 0.0F);
      const float afterDown = scroll->scrollOffset();

      TEST_CHECK(modal.m_customContent->onKeyEvent(
          KeyboardEvent{.sym = XKB_KEY_Page_Down, .pressed = true}
      ));
      TEST_CHECK(scroll->scrollOffset() >= afterDown);

      TEST_CHECK(
          modal.m_customContent->onKeyEvent(KeyboardEvent{.sym = XKB_KEY_End, .pressed = true})
      );
      TEST_CHECK(std::abs(scroll->scrollOffset() - scroll->maxScrollOffset()) < 0.01F);

      TEST_CHECK(
          modal.m_customContent->onKeyEvent(KeyboardEvent{.sym = XKB_KEY_Home, .pressed = true})
      );
      TEST_CHECK(scroll->scrollOffset() == 0.0F);

      // Theme reload updates root and all registered shortcut group cards.
      const Palette updatedPalette = makeTestPalette(
          rgba(0.18F, 0.72F, 0.85F, 1.0F),
          rgba(0.10F, 0.12F, 0.16F, 1.0F),
          rgba(0.18F, 0.22F, 0.28F, 1.0F),
          rgba(0.98F, 0.98F, 1.0F, 1.0F)
      );
      setPalette(updatedPalette);
      modal.updateTheme();
      const auto* updatedRootBg = backgroundRect(modal.m_root.get());
      TEST_CHECK(updatedRootBg != nullptr);
      TEST_CHECK(updatedRootBg->style().border == updatedPalette.primary);
      TEST_CHECK(
          std::abs(updatedRootBg->style().fill.r - updatedPalette.surfaceContainerLow.r) < 0.01F
      );
      for (const auto* card : modal.m_cards) {
        const auto* cardBg = backgroundRect(card);
        TEST_CHECK(cardBg != nullptr);
        TEST_CHECK(std::abs(cardBg->style().fill.r - updatedPalette.surfaceContainer.r) < 0.01F);
        TEST_CHECK(cardBg->style().border == updatedPalette.outlineVariant);
      }

      modal.m_customContent.reset();
      modal.m_cards.clear();
      modal.m_root.reset();
      manager.m_helpDialog.dismiss();
    }

    // 5. About Nythera Files dialog metadata, branding, icon, repo link click, and theme updates.
    {
      setPalette(initialPalette);
      const auto info = filemanager::HelpDialogController::aboutInfo();
      TEST_CHECK(info.appName == "Nythera Files");
      TEST_CHECK(info.version == nythera::build_info::displayVersion());
      TEST_CHECK(info.version.starts_with('v') && info.version.contains('-'));
      TEST_CHECK(info.version.find_first_of(" ()") == std::string::npos);
      TEST_CHECK(!info.description.empty());
      TEST_CHECK(info.licence == "MIT License");
      TEST_CHECK(info.copyright == "Copyright \xC2\xA9 2026 Kangy");
      TEST_CHECK(
          info.credits
          == "Incorporates rendering and UI infrastructure derived from Noctalia, and selected "
             "features adapted from "
             "Luciole."
      );
      TEST_CHECK(info.creditsCopyright == "Copyright \xC2\xA9 2026 noctalia-dev");
      TEST_CHECK(info.repositoryUrl == "https://github.com/Nythera-Dev/Nythera-Files");
      TEST_CHECK(info.iconPath.string().ends_with("concepts/nythera-files-icon.png"));
      TEST_CHECK(std::filesystem::is_regular_file(info.iconPath));
      TEST_CHECK(info.licencePath.filename() == "LICENSE");
      TEST_CHECK(std::filesystem::is_regular_file(info.licencePath));
      {
        std::ifstream licenceFile(info.licencePath);
        TEST_CHECK(licenceFile.is_open());
        std::ostringstream buffer;
        buffer << licenceFile.rdbuf();
        const std::string licenceContents = buffer.str();
        TEST_CHECK(licenceContents.contains("MIT License"));
        TEST_CHECK(licenceContents.contains("Copyright (c) 2026 Kangy"));
        TEST_CHECK(licenceContents.contains("Copyright (c) 2026 noctalia-dev"));
        TEST_CHECK(licenceContents.contains("Tabler Icons"));
      }

      auto& modal = manager.m_modalDialog;
      modal.m_title = "About Nythera Files";
      modal.m_message.clear();
      modal.m_choices = {{"Close", 0}};
      modal.m_customContent = manager.m_helpDialog.makeAboutCustomContent();
      modal.buildDialog(500.0F);

      TEST_CHECK(
          std::ranges::count_if(
              modal.m_root->children(),
              [](const auto& child) {
                return dynamic_cast<const DialogBackgroundArtwork*>(child.get()) != nullptr;
              }
          )
          == 2
      );
      TEST_CHECK(modal.m_cornerArtwork.topArtwork() != nullptr);
      TEST_CHECK(modal.m_cornerArtwork.bottomArtwork() != nullptr);
      modal.forceCloseImmediate();
      TEST_CHECK(modal.m_cornerArtwork.topArtwork() == nullptr);
      TEST_CHECK(modal.m_cornerArtwork.bottomArtwork() == nullptr);
      modal.m_title = "About Nythera Files";
      modal.m_message.clear();
      modal.m_choices = {{"Close", 0}};
      modal.m_customContent = manager.m_helpDialog.makeAboutCustomContent();
      modal.buildDialog(500.0F);
      TEST_CHECK(
          std::ranges::count_if(
              modal.m_root->children(),
              [](const auto& child) {
                return dynamic_cast<const DialogBackgroundArtwork*>(child.get()) != nullptr;
              }
          )
          == 2
      );
      TEST_CHECK(modal.m_cornerArtwork.topArtwork() != nullptr);
      TEST_CHECK(modal.m_cornerArtwork.bottomArtwork() != nullptr);
      TEST_CHECK(modal.m_deleteWarning == nullptr);
      TEST_CHECK(
          modal.m_footer && dynamic_cast<const Separator*>(modal.m_footer->children().front().get())
      );
      TEST_CHECK(modal.m_cards.size() == 1);
      TEST_CHECK(manager.m_helpDialog.m_aboutIcon != nullptr);
      TEST_CHECK(std::abs(manager.m_helpDialog.m_aboutIcon->width() - 84.0F) < 0.01F);
      TEST_CHECK(std::abs(manager.m_helpDialog.m_aboutIcon->height() - 63.0F) < 0.01F);
      TEST_CHECK(manager.m_helpDialog.m_versionButton != nullptr);
      TEST_CHECK(manager.m_helpDialog.m_versionCopyFeedback != nullptr);
      TEST_CHECK(!manager.m_helpDialog.m_versionCopyFeedback->visible());
      TEST_CHECK(manager.m_helpDialog.m_repositoryButton != nullptr);
      TEST_CHECK(manager.m_helpDialog.m_aboutClose != nullptr);
      TEST_CHECK(manager.m_helpDialog.m_aboutClose->label() != nullptr);
      TEST_CHECK(manager.m_helpDialog.m_aboutClose->label()->text() == "Close");

      std::vector<const Label*> labels;
      collectLabels(modal.m_root.get(), labels);
      bool foundNytheraDisplay = false;
      bool foundFilesDisplay = false;
      std::vector<std::string> texts;
      for (const auto* label : labels) {
        texts.push_back(label->text());
        if (label->text() == "NYTHERA" && label->font().directDisplay)
          foundNytheraDisplay = true;
        if (label->text() == "FILES" && label->font().directDisplay)
          foundFilesDisplay = true;
      }
      TEST_CHECK(foundNytheraDisplay);
      TEST_CHECK(foundFilesDisplay);
      TEST_CHECK(containsText(texts, "About Nythera Files"));
      TEST_CHECK(containsText(texts, info.description));
      TEST_CHECK(containsText(texts, info.version));
      TEST_CHECK(containsText(texts, "Licence"));
      TEST_CHECK(containsText(texts, info.licence));
      TEST_CHECK(containsText(texts, info.copyright));
      TEST_CHECK(containsText(texts, "Credits"));
      TEST_CHECK(containsText(texts, info.credits));
      TEST_CHECK(containsText(texts, info.creditsCopyright));
      TEST_CHECK(containsText(texts, "Repository"));
      TEST_CHECK(containsText(texts, info.repositoryUrl));

      TEST_CHECK(modal.m_customContent && modal.m_customContent->compositorBorder);
      const auto* rootBg = backgroundRect(modal.m_root.get());
      TEST_CHECK(rootBg == nullptr || rootBg->style().borderWidth == 0.0F);

      // Layout and click the repository link button via its InputArea.
      LayoutConstraints aboutConstraints;
      aboutConstraints.setExactWidth(560.0F);
      const auto measured = modal.m_root->measure(renderer, aboutConstraints);
      modal.m_root->setSize(560.0F, measured.height);
      modal.m_root->layout(renderer);
      TEST_CHECK(measured.height > 180.0F);
      auto* repoButton = manager.m_helpDialog.m_repositoryButton;
      auto* closeButton = manager.m_helpDialog.m_aboutClose;
      TEST_CHECK(repoButton->label() != nullptr);
      const float fullRepoLabelWidth = static_cast<float>(info.repositoryUrl.size()) * 8.0F;
      TEST_CHECK(repoButton->label()->width() >= fullRepoLabelWidth - 0.5F);
      float repoX = 0.0F;
      float repoY = 0.0F;
      Node::absolutePosition(repoButton, repoX, repoY);
      float closeX = 0.0F;
      float closeY = 0.0F;
      Node::absolutePosition(closeButton, closeX, closeY);
      TEST_CHECK(repoY > 0.0F && repoY + repoButton->height() < closeY);
      TEST_CHECK(closeY + closeButton->height() <= measured.height);
      TEST_CHECK(repoButton->inputArea() != nullptr);
      TEST_CHECK(repoButton->inputArea()->enabled());
      auto* versionButton = manager.m_helpDialog.m_versionButton;
      auto* versionFeedback = manager.m_helpDialog.m_versionCopyFeedback;
      TEST_CHECK(versionButton->inputArea() != nullptr);
      TEST_CHECK(versionButton->inputArea()->enabled());
      TEST_CHECK(
          versionButton->inputArea()->cursorShape() == WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER
      );
      std::string copiedVersion;
      manager.m_helpDialog.m_callbacks.copyText = [&](const std::string& text) {
        copiedVersion = text;
        return true;
      };
      versionButton->inputArea()->dispatchPress(5.0F, 5.0F, BTN_LEFT, true);
      versionButton->inputArea()->dispatchPress(5.0F, 5.0F, BTN_LEFT, false);
      TEST_CHECK(copiedVersion == info.version);
      TEST_CHECK(versionFeedback->visible());
      TEST_CHECK(versionFeedback->text() == "Copied to clipboard");

      const std::size_t beforeRepoClick = openedUrls.size();
      repoButton->inputArea()->dispatchPress(5.0F, 5.0F, BTN_LEFT, true);
      repoButton->inputArea()->dispatchPress(5.0F, 5.0F, BTN_LEFT, false);
      TEST_CHECK(openedUrls.size() == beforeRepoClick + 1);
      TEST_CHECK(openedUrls.back() == "https://github.com/Nythera-Dev/Nythera-Files");

      // Narrow dialog width constrains the repository button and ellipsizes its label cleanly.
      modal.m_customContent.reset();
      modal.m_cards.clear();
      modal.m_root.reset();
      manager.m_helpDialog.dismiss();
      modal.m_title = "About Nythera Files";
      modal.m_message.clear();
      modal.m_choices = {{"Close", 0}};
      modal.m_customContent = manager.m_helpDialog.makeAboutCustomContent();
      modal.buildDialog(360.0F);
      LayoutConstraints narrowConstraints;
      narrowConstraints.setExactWidth(360.0F);
      const auto narrowMeasured = modal.m_root->measure(renderer, narrowConstraints);
      modal.m_root->setSize(360.0F, narrowMeasured.height);
      modal.m_root->layout(renderer);
      auto* narrowRepoButton = manager.m_helpDialog.m_repositoryButton;
      TEST_CHECK(narrowRepoButton != nullptr);
      TEST_CHECK(narrowRepoButton->width() <= 210.0F);
      TEST_CHECK(narrowRepoButton->label() != nullptr);
      TEST_CHECK(narrowRepoButton->label()->ellipsize() == TextEllipsize::End);
      TEST_CHECK(narrowRepoButton->label()->width() < fullRepoLabelWidth);

      const Palette secondPalette = makeTestPalette(
          rgba(0.24F, 0.80F, 0.45F, 1.0F),
          rgba(0.09F, 0.11F, 0.10F, 1.0F),
          rgba(0.15F, 0.19F, 0.17F, 1.0F),
          rgba(0.94F, 0.96F, 0.95F, 1.0F)
      );
      setPalette(secondPalette);
      modal.updateTheme();
      const auto* cardBg = backgroundRect(modal.m_cards.front());
      TEST_CHECK(cardBg != nullptr);
      TEST_CHECK(std::abs(cardBg->style().fill.r - secondPalette.surfaceContainer.r) < 0.01F);

      modal.m_customContent.reset();
      modal.m_cards.clear();
      modal.m_root.reset();
      manager.m_helpDialog.dismiss();
    }
  }
};

int main() {
  return nythera::test::runTest([] {
    setApplicationRuntimeIdentity(filesApplicationIdentity());
    nythera::test::ScopedTestEnv env({.prefix = "nythera-fm-help-menu"});
    const auto browseDir = env.work() / "browse";
    std::filesystem::create_directory(browseDir);
    std::ofstream(browseDir / "sample.txt") << "hello";
    FileManagerTestAccess::run(browseDir);
  });
}

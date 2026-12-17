#include "core/input/key_modifiers.h"
#include "filemanager/app/file_manager.h"
#include "filemanager/checksum/checksum_store.h"
#include "render/core/renderer.h"
#include "render/scene/glyph_node.h"
#include "render/scene/rect_node.h"
#include "test_isolation.h"
#include "ui/controls/button.h"
#include "ui/controls/glyph.h"
#include "ui/controls/input.h"
#include "ui/controls/joined_action_row.h"
#include "ui/controls/label.h"
#include "ui/controls/progress_bar.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/select.h"
#include "ui/controls/select_popup_context.h"
#include "ui/controls/separator.h"
#include "ui/dialogs/file_dialog.h"
#include "ui/style.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace {
  class StubRenderer final : public Renderer {
  public:
    TextMetrics measureText(
        std::string_view text,
        float fontSize,
        const TextFont&,
        float maxWidth,
        int maxLines,
        TextAlign,
        TextEllipsize,
        bool
    ) override {
      const float naturalWidth = static_cast<float>(text.size()) * fontSize * .5F;
      const float width = maxWidth > 0.0F ? std::min(maxWidth, naturalWidth) : naturalWidth;
      int lines = width > 0.0F ? static_cast<int>(std::ceil(naturalWidth / width)) : 0;
      if (maxLines > 0)
        lines = std::min(lines, maxLines);
      return {
          .width = width,
          .right = width,
          .bottom = fontSize * static_cast<float>(lines),
          .lineCount = lines
      };
    }
    TextMetrics measureFont(float fontSize, const TextFont&) override {
      return {.bottom = fontSize};
    }
    void measureTextCursorStops(
        std::string_view,
        float,
        const std::vector<std::size_t>&,
        std::vector<float>&,
        const TextFont&
    ) override {}
    void measureTextCursorStopsWrapped(
        std::string_view,
        float,
        const std::vector<std::size_t>&,
        float,
        std::vector<TextCursorStop>&,
        const TextFont&
    ) override {}
    TextMetrics measureGlyph(char32_t, float size) override {
      return {.width = size, .right = size, .bottom = size};
    }
    TextureManager& textureManager() override { std::abort(); }
    [[nodiscard]] float renderScale() const noexcept override { return 1.0F; }
  };

  class TestDropdown final : public SelectPopupContext {
  public:
    void openSelectDropdown(const DropdownRequest& request, DropdownCallbacks callbacks) override {
      options = request.options;
      m_callbacks = std::move(callbacks);
    }

    void closeSelectDropdown() override {
      if (auto dismiss = std::exchange(m_callbacks, {}).onDismiss)
        dismiss();
    }

    [[nodiscard]] bool isSelectDropdownOpen() const override {
      return static_cast<bool>(m_callbacks.onSelect);
    }

    void choose(std::size_t index) {
      TEST_CHECK(index < options.size() && isSelectDropdownOpen());
      std::exchange(m_callbacks, {}).onSelect(index);
    }

    std::vector<std::string> options;

  private:
    DropdownCallbacks m_callbacks;
  };

  class TestManifestPicker final : public FileDialogPresenter {
  public:
    bool openFileDialog() override { return true; }
    void closeFileDialogWithoutResult() override {}
  };
} // namespace

class FileManagerTestAccess {
public:
  static void checkChecksumDialog(const std::filesystem::path& root) {
    TestDropdown dropdown;
    FileManager manager(root.string());
    auto& host = manager.m_modalDialog;
    StubRenderer renderer;
    host.m_initialLayoutRendererForTest = &renderer;
    std::pair<std::uint32_t, std::uint32_t> size;
    host.m_presentToplevelForTest = [&](auto&, auto*, auto measured) {
      size = std::move(measured);
    };
    const auto sample = root / "sample.txt";
    {
      std::ofstream writer(sample, std::ios::binary);
      writer << "abc";
      writer.close();
      TEST_CHECK(writer.good());
    }
    const auto sidecar = root / "sample.txt.sha256";
    const auto readSidecar = [&] {
      std::ifstream file(sidecar, std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(file), {});
    };

    manager.m_navigation.navigate(root);
    const auto loadDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (manager.activeSession().loading() && std::chrono::steady_clock::now() < loadDeadline) {
      g_main_context_iteration(nullptr, false);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    TEST_CHECK(!manager.activeSession().loading());
    manager.activeTab().selectSingle(sample);
    const auto menu = manager.toolsMenuEntries();
    const auto item = std::ranges::find(menu, "Checksum…", &ContextMenuControlEntry::label);
    TEST_CHECK(item != menu.end() && item->enabled);
    TEST_CHECK(std::ranges::count(menu, "Checksum…", &ContextMenuControlEntry::label) == 1);
    constexpr auto sizeKey = "checksum_dialog_size";
    constexpr std::uint32_t legacyWidth = 688;
    TEST_CHECK(manager.m_runtimeState.saveDialogWidth("checksum_dialog_width", legacyWidth));
    manager.activateContextMenuEntry(*item);
    auto& dialog = manager.m_checksumDialog;
    TEST_CHECK(host.m_title == "Checksum");
    TEST_CHECK(dialog.isOpen());
    TEST_CHECK(host.isOpen());
    TEST_CHECK(host.m_customContent->selectDropdowns);
    TEST_CHECK(host.m_customContent->compositorBorder);
    TEST_CHECK(size.first == legacyWidth && size.second > 0 && host.m_fitScroll);
    const auto fittedHeight = [&] { return host.contentFittedHeight(renderer, size.first); };
    const auto arrange = [&](std::uint32_t height) {
      host.m_root->arrange(
          renderer,
          {0, 0, static_cast<float>(size.first), static_cast<float>(height)}
      );
    };
    TEST_CHECK(fittedHeight() == size.second);
    arrange(size.second);
    TEST_CHECK(!host.m_fitScroll->scrollable());
    host.m_root->setPopupContext(&dropdown);

    const auto buttons = collect<Button>(*host.m_root);
    const auto findButton = [&buttons](std::string_view label) -> Button* {
      const auto found = std::ranges::find_if(buttons, [label](const Button* button) {
        return button->label() && button->label()->text() == label;
      });
      return found == buttons.end() ? nullptr : *found;
    };

    using namespace filemanager::checksum;
    const auto selects = collect<Select>(*host.m_root);
    TEST_CHECK(selects.size() == 1);
    auto& select = *selects.front();
    TEST_CHECK(
        select.enabled() && select.selectedText() == "SHA-256" && select.selectedIndex() == 0
    );
    auto* trigger = host.m_dispatcher.firstTabFocusUnder(&select);
    TEST_CHECK(trigger);
    const auto& row = select.parent()->children();
    TEST_CHECK(row.size() == 2 && row.back().get() == &select);
    const auto* title = dynamic_cast<const Label*>(row.front().get());
    TEST_CHECK(title && title->text() == "Algorithm");
    const auto* description =
        dynamic_cast<const Label*>(select.parent()->parent()->children().back().get());
    TEST_CHECK(description && !description->visible());

    if (Style::embeddedControls()) {
      const auto* selectFill = dynamic_cast<const RectNode*>(select.children().front().get());
      TEST_CHECK(
          selectFill
          && selectFill->style().fillMode == FillMode::None
          && selectFill->style().borderWidth == 0.0F
      );
      const auto labels = collect<Label>(select);
      const auto chevrons = collect<Glyph>(select);
      TEST_CHECK(labels.size() == 1 && chevrons.size() == 1);
      const auto* value = labels.front();
      const auto* chevron = chevrons.front();
      const auto* ink = dynamic_cast<const GlyphNode*>(chevron->children().front().get());
      TEST_CHECK(ink && value->text() == "SHA-256");
      TEST_CHECK(chevron->width() == 20.0F && chevron->height() == 20.0F);
      TEST_CHECK(chevron->rotation() == 0.0F);
      const float restingY = chevron->y();
      TEST_CHECK(std::abs(chevron->x() - value->x() - value->width() - Style::spaceXs) < 0.01F);
      TEST_CHECK(collect<RectNode>(*trigger).empty());
      TEST_CHECK(
          value->color() == colorForRole(ColorRole::OnSurface)
          && ink->color() == colorForRole(ColorRole::Primary)
      );
      float left = 0.0F, top = 0.0F, right = 0.0F, bottom = 0.0F;
      Node::transformedBounds(trigger, left, top, right, bottom);
      host.m_dispatcher.pointerEnter((left + right) / 2.0F, (top + bottom) / 2.0F, 0);
      TEST_CHECK(host.m_dispatcher.hoveredArea() == trigger);
      TEST_CHECK(
          value->color() == colorForRole(ColorRole::Primary) && ink->color() == value->color()
      );
      TEST_CHECK(host.m_dialogHeightAnimation.hasActive());
      std::this_thread::sleep_for(std::chrono::milliseconds(160));
      host.m_dialogHeightAnimation.tick(0.0F);
      TEST_CHECK(chevron->y() == restingY + 2.5F && chevron->rotation() == 0.0F);
      arrange(size.second);
      TEST_CHECK(chevron->y() == restingY + 2.5F);
      host.m_dispatcher.pointerLeave();
      TEST_CHECK(
          value->color() == colorForRole(ColorRole::OnSurface)
          && ink->color() == colorForRole(ColorRole::Primary)
      );
      TEST_CHECK(host.m_dialogHeightAnimation.hasActive());
      std::this_thread::sleep_for(std::chrono::milliseconds(160));
      host.m_dialogHeightAnimation.tick(0.0F);
      TEST_CHECK(chevron->y() == restingY && chevron->rotation() == 0.0F);
    }

    constexpr std::array<std::string_view, 7> expectedOptions{
        "SHA-256",
        "SHA-384",
        "SHA-512",
        "BLAKE3",
        "XXH3-128",
        "MD5",
        "SHA-1",
    };
    for (std::size_t index = 0; index < expectedOptions.size(); ++index) {
      if (index == 0)
        trigger->dispatchKey(XKB_KEY_Down, 0, KeyMod::Alt, true);
      else
        trigger->dispatchKey(XKB_KEY_space, ' ', 0, true);
      TEST_CHECK(std::ranges::equal(dropdown.options, expectedOptions));
      dropdown.choose(index);
      TEST_CHECK(!select.open() && select.selectedText() == expectedOptions[index]);
      const std::string_view qualified = label(manualAlgorithms[index]);
      const bool hasDescription = qualified != expectedOptions[index];
      TEST_CHECK(description->visible() == hasDescription);
      TEST_CHECK(description->text() == (hasDescription ? qualified : std::string_view{}));
      if (hasDescription)
        TEST_CHECK(fittedHeight() > size.second);
    }
    const auto expandedHeight = fittedHeight();
    host.recordConfiguredSize(size.first, size.second);
    host.resizeToFitContent(renderer);
    TEST_CHECK(host.m_dialogHeightAnimation.hasActive());
    TEST_CHECK(host.m_fittedSize == (std::pair{size.first, expandedHeight}));
    std::this_thread::sleep_for(std::chrono::milliseconds(175));
    host.m_dialogHeightAnimation.tick(0.0F);
    TEST_CHECK(!host.m_dialogHeightAnimation.hasActive());
    host.m_applyingDialogSize = true;
    host.recordConfiguredSize(size.first, expandedHeight);
    host.m_applyingDialogSize = false;
    TEST_CHECK(!host.m_pendingDialogSize);
    select.setSelectedIndex(0);
    host.resizeToFitContent(renderer);
    TEST_CHECK(host.m_dialogHeightAnimation.hasActive());
    TEST_CHECK(host.m_fittedSize == size);
    const auto resizedHeightOnly = std::pair{size.first, expandedHeight + 20};
    host.recordConfiguredSize(resizedHeightOnly.first, resizedHeightOnly.second);
    host.resizeToFitContent(renderer);
    TEST_CHECK(!host.m_dialogHeightAnimation.hasActive());
    auto* calculate = findButton("Calculate");
    auto* verify = findButton("Verify");
    const auto* copy = findButton("Copy");
    const bool grouped =
        dynamic_cast<JoinedActionRow*>(host.m_footer->children().back().get()) != nullptr;
    TEST_CHECK(grouped);
    const auto headerButtons = collect<Button>(*host.m_titleRow);
    auto* close = grouped && !headerButtons.empty() ? headerButtons.front() : findButton("Close");
    const auto* save = findButton("Save Checksum");
    TEST_CHECK(calculate && calculate->enabled() && verify && verify->enabled());
    TEST_CHECK(copy && !copy->enabled() && close && close->enabled() && save && !save->enabled());
    const auto* options = dynamic_cast<Button*>(save->parent()->children().back().get());
    TEST_CHECK(options && options != save && !options->enabled());
    arrange(size.second);
    const auto& group = *save->parent();
    const auto visibleInScene = [](const Node* node) {
      for (; node; node = node->parent()) {
        if (!node->visible())
          return false;
      }
      return true;
    };
    TEST_CHECK(!visibleInScene(copy) && !visibleInScene(save) && !visibleInScene(options));
    TEST_CHECK(visibleInScene(calculate) && visibleInScene(verify));
    if (grouped) {
      const auto settleButtons = [&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(Style::animFast + 10));
        host.m_dialogHeightAnimation.tick(0.0F);
      };
      TEST_CHECK(
          host.m_titleLabel->text() == "Checksum"
          && host.m_titleLabel->fontSize() == Style::fontSizeHeader
          && host.m_titleLabel->font().weight == FontWeight::Bold
      );
      TEST_CHECK(
          !findButton("Close")
          && !close->label()
          && close->glyph()
          && close->parent() == host.m_titleRow
      );
      constexpr float closeTargetSize = Style::controlHeight + 2.0F * Style::borderWidth;
      TEST_CHECK(close->width() == closeTargetSize && close->height() == closeTargetSize);
      TEST_CHECK(close->glyph()->width() == 22.0F);
      const auto* closeFill = dynamic_cast<RectNode*>(close->children().front().get());
      TEST_CHECK(closeFill && closeFill->style().fill.a == 0.0F);
      close->setHoveredVisual(true);
      settleButtons();
      const auto* closeInk = dynamic_cast<GlyphNode*>(close->glyph()->children().front().get());
      TEST_CHECK(closeInk && closeInk->color() == colorForRole(ColorRole::Primary));
      TEST_CHECK(closeFill->style().fill.a == 0.0F);
      close->setHoveredVisual(false);

      const auto* verifyFill = dynamic_cast<RectNode*>(verify->children().front().get());
      TEST_CHECK(verifyFill && verifyFill->style().fill == colorForRole(ColorRole::Primary));
      TEST_CHECK(verifyFill->style().radius == Radii{verify->height() / 2.0F});
      TEST_CHECK(verify->glyph() && verify->label()->color() == colorForRole(ColorRole::OnPrimary));
      verify->setHoveredVisual(true);
      TEST_CHECK(verifyFill->style().fill == colorForRole(ColorRole::Primary));
      verify->setHoveredVisual(false);
      const auto* background = dynamic_cast<RectNode*>(calculate->children().front().get());
      TEST_CHECK(
          background
          && background->style().fill.a == 0.0F
          && background->style().borderWidth == 0.0F
      );
      TEST_CHECK(calculate->label()->color() == colorForRole(ColorRole::OnSurface));
      calculate->setHoveredVisual(true);
      settleButtons();
      TEST_CHECK(
          background->style().fill.a == 0.0F
          && calculate->label()->color() == colorForRole(ColorRole::Primary)
      );
      auto* priorFocus = host.focusedArea();
      host.setFocus(calculate->inputArea());
      calculate->setHoveredVisual(false);
      TEST_CHECK(host.focusedArea() == calculate->inputArea());
      TEST_CHECK(
          background->style().fill.a == 0.0F
          && calculate->label()->color() == colorForRole(ColorRole::Primary)
      );
      host.setFocus(priorFocus);
      const auto* optionsInk =
          dynamic_cast<const GlyphNode*>(options->glyph()->children().front().get());
      TEST_CHECK(
          optionsInk
          && optionsInk->color()
              == colorForRole(ColorRole::OnSurface, Style::disabledForegroundAlpha)
      );
    }
    const auto* pasteHash = findButton("Paste Hash");
    const auto* chooseManifestButton = findButton("Choose Manifest…");
    TEST_CHECK(pasteHash && chooseManifestButton);
    if (grouped)
      TEST_CHECK(
          std::abs(chooseManifestButton->x() - pasteHash->x() - pasteHash->width() - Style::spaceMd)
          < 0.01F
      );
    const auto inputs = collect<Input>(*host.m_root);
    TEST_CHECK(inputs.size() == 2 && inputs.front()->value().empty());
    const std::string expectedHash =
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    const auto progress = collect<ProgressBar>(*host.m_root);
    TEST_CHECK(progress.size() == 1 && !progress.front()->visible());
    const std::string longHash =
        "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a219"
        "2992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f";
    for (auto* input : inputs) {
      const auto markers = collect<Label>(*input->inputArea());
      TEST_CHECK(markers.size() == 1 && markers.front()->text() == "…");
      const auto* marker = markers.front();
      input->setValue(expectedHash);
      arrange(size.second);
      TEST_CHECK(!marker->visible());
      host.m_root->arrange(
          renderer,
          {0, 0, static_cast<float>(size.first) / 2.0F, static_cast<float>(size.second)}
      );
      TEST_CHECK(marker->visible() && input->value() == expectedHash);
      input->setValue(longHash);
      arrange(size.second);
      TEST_CHECK(marker->visible() && input->value() == longHash);
      std::string copied;
      input->setOnCopyText([&](std::string text) { copied = std::move(text); });
      input->selectAll();
      TEST_CHECK(input->copySelectedText() && copied == longHash);
      input->setOnCopyText(nullptr);
      input->setValue("");
    }
    TEST_CHECK(std::ranges::any_of(collect<Label>(*host.m_root), [](const Label* label) {
      return label->visible()
          && label->text()
          == "If the file changes after the checksum was saved, verification will not match.";
    }));
    TEST_CHECK(host.focusedArea() == inputs.front()->inputArea());
    inputs.front()->textInputApplyEdit({.commitText = std::string(96, 'a'), .hasCommitText = true});
    TEST_CHECK(select.selectedText() == "SHA-384");
    inputs.front()->setValue("");
    inputs.front()->textInputApplyEdit({.commitText = std::string(64, 'a'), .hasCommitText = true});
    TEST_CHECK(select.selectedText() == "SHA-384");
    TEST_CHECK(std::ranges::any_of(collect<Label>(*host.m_root), [](const Label* label) {
      return label->visible()
          && label->text()
          == "This digest could be SHA-256 or BLAKE3. Check the selected algorithm.";
    }));
    const auto waitForCompletion = [&] {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
      while (!select.enabled() && std::chrono::steady_clock::now() < deadline) {
        g_main_context_iteration(nullptr, false);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      TEST_CHECK(select.enabled());
    };
    inputs.front()->textInputApplyEdit({.deleteBeforeLength = 64, .hasDelete = true});
    TEST_CHECK(inputs.front()->value().empty());
    select.setSelectedIndex(0);
    const auto database = savedChecksumsPath();
    TEST_CHECK(!database.empty() && !std::filesystem::exists(database));
    verify->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
    waitForCompletion();
    TEST_CHECK(
        !save->enabled() && inputs.back()->value().empty() && !std::filesystem::exists(database)
    );
    calculate->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
    TEST_CHECK(
        !select.enabled() && progress.front()->visible() && !save->enabled() && !verify->enabled()
    );
    const auto runningHeight = fittedHeight();
    TEST_CHECK(runningHeight > size.second);
    arrange(size.second);
    TEST_CHECK(host.m_fitScroll->scrollable());
    arrange(runningHeight);
    TEST_CHECK(!host.m_fitScroll->scrollable());
    waitForCompletion();
    TEST_CHECK(copy->enabled() && save->enabled() && inputs.back()->value() == expectedHash);
    std::this_thread::sleep_for(std::chrono::milliseconds(Style::animNormal + 10));
    host.m_dialogHeightAnimation.tick(0.0F);
    arrange(size.second);
    TEST_CHECK(visibleInScene(copy) && visibleInScene(save) && visibleInScene(options));
    const auto dividers = collect<Separator>(*host.m_root);
    const auto divider = std::ranges::find_if(dividers, [&](const Separator* line) {
      return line->parent() == &group;
    });
    TEST_CHECK(divider != dividers.end());
    const auto* frame = dynamic_cast<RectNode*>(group.children().front().get());
    TEST_CHECK(frame && frame->style().radius == Radii{Style::scaledRadiusMd()});
    TEST_CHECK(frame->style().borderWidth == 0.0F && frame->style().fill.a == 0.0F);
    for (const auto* segment : {save, options}) {
      const auto* background = dynamic_cast<RectNode*>(segment->children().front().get());
      TEST_CHECK(background && background->style().borderWidth == 0.0F);
      TEST_CHECK(std::abs(segment->height() - (*divider)->height()) < 0.01F);
      TEST_CHECK(std::abs(segment->y() - (*divider)->y()) < 0.01F);
    }
    TEST_CHECK(std::abs(save->x() + save->width() - (*divider)->x()) < 0.01F);
    TEST_CHECK(std::abs((*divider)->x() + (*divider)->width() - options->x()) < 0.01F);

    {
      const auto& actions = *host.m_footer->children().back();
      const auto positionInRow = [&actions](const Node& action) {
        LayoutRect position;
        float rootX = 0.0F;
        float rootY = 0.0F;
        Node::absolutePosition(&actions, rootX, rootY);
        Node::absolutePosition(&action, position.x, position.y);
        position.x -= rootX;
        position.y -= rootY;
        return position;
      };
      const auto copyPosition = positionInRow(*copy);
      const auto splitPosition = positionInRow(group);
      const auto& pair = *calculate->parent();
      TEST_CHECK(verify->parent() == &pair && pair.parent() == &actions);
      TEST_CHECK(std::abs(pair.x() - splitPosition.x - group.width() - Style::spaceMd) < 0.01F);
      TEST_CHECK(
          std::abs(verify->x() - calculate->x() - calculate->width() - Style::spaceSm) < 0.01F
      );
      const auto& surface = *actions.children().front();
      const auto* surfaceFill = dynamic_cast<RectNode*>(surface.children().front().get());
      TEST_CHECK(
          surfaceFill && surfaceFill->style().fill == colorForRole(ColorRole::SurfaceContainerHigh)
      );
      TEST_CHECK(surface.height() == Style::controlHeightSm);
      TEST_CHECK(surfaceFill->style().radius == Radii{surface.height() / 2.0F});
      TEST_CHECK(std::abs(copyPosition.x - surface.x() - Style::spaceMd) < 0.01F);
      TEST_CHECK(
          std::abs(surface.x() + surface.width() - pair.x() - verify->x() - verify->width()) < 0.01F
      );
      TEST_CHECK(pair.y() + verify->y() == surface.y() && verify->height() == surface.height());
      constexpr float verticalPadding = Style::spaceXs / 2.0F;
      TEST_CHECK(std::abs(copyPosition.y - surface.y() - verticalPadding) < 0.01F);
      TEST_CHECK(
          std::abs(
              surface.y() + surface.height() - copyPosition.y - copy->height() - verticalPadding
          )
          < 0.01F
      );
      TEST_CHECK(std::abs(pair.y() + calculate->y() - copyPosition.y) < 0.01F);
      TEST_CHECK(
          std::abs(splitPosition.x - copyPosition.x - copy->width() - Style::spaceMd) < 0.01F
      );
      TEST_CHECK(group.height() == copy->height());
      TEST_CHECK(options->width() == 2.0F * Style::spaceMd);
      const float chevronLeft = options->x() + options->glyph()->x();
      const float saveLabelRight = save->x() + save->label()->x() + save->label()->width();
      TEST_CHECK(std::abs(chevronLeft - saveLabelRight - Style::spaceSm) < 0.01F);
      TEST_CHECK(
          std::ranges::count_if(
              actions.children(),
              [&surface](const auto& child) {
                if (child.get() == &surface || child->participatesInLayout() || !child->visible())
                  return false;
                TEST_CHECK(dynamic_cast<const Separator*>(child.get()));
                const auto* fill = dynamic_cast<RectNode*>(child->children().back().get());
                TEST_CHECK(fill && fill->style().fillMode == FillMode::LinearGradient);
                TEST_CHECK(fill->style().fill == colorForRole(ColorRole::OutlineVariant));
                return true;
              }
          )
          == 2
      );
    }
    const auto hasStatus = [&](std::string_view status) {
      return std::ranges::any_of(collect<Label>(*host.m_root), [status](const Label* label) {
        return label->visible() && label->text() == status;
      });
    };
    TEST_CHECK(hasStatus("Checksum calculated.") && fittedHeight() > size.second);
    TEST_CHECK(!std::filesystem::exists(sidecar));
    TEST_CHECK(inputs.front()->value() == expectedHash && std::filesystem::exists(database));
    const auto savedHash = [&](const auto& path, Algorithm algorithm) {
      std::string hash;
      TEST_CHECK(readSavedChecksum(database, path, algorithm, nullptr, hash, nullptr));
      return hash;
    };
    TEST_CHECK(savedHash(sample, Algorithm::Sha256) == expectedHash);
    TEST_CHECK(savedHash(sample, Algorithm::Blake3).empty());
    const auto expectedContents = expectedHash + "  sample.txt\n";
    save->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
    waitForCompletion();
    TEST_CHECK(readSidecar() == expectedContents);
    TEST_CHECK(inputs.front()->value() == expectedHash && hasStatus("Checksum saved."));
    constexpr std::string_view ambiguity =
        "This digest could be SHA-256 or BLAKE3. Check the selected algorithm.";
    TEST_CHECK(!hasStatus(ambiguity));

    {
      std::ofstream writer(sidecar, std::ios::binary);
      writer << "old checksum\n";
      writer.close();
      TEST_CHECK(writer.good());
    }
    calculate->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
    waitForCompletion();
    TEST_CHECK(save->enabled() && readSidecar() == "old checksum\n");

    inputs.front()->setValue(expectedHash);
    verify->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
    waitForCompletion();
    TEST_CHECK(hasStatus("Checksums match") && copy->enabled() && !save->enabled());
    TEST_CHECK(readSidecar() == "old checksum\n");

    calculate->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
    waitForCompletion();
    TEST_CHECK(inputs.front()->value() == expectedHash && save->enabled());
    save->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
    waitForCompletion();
    TEST_CHECK(readSidecar() == expectedContents);

    {
      std::ofstream writer(sample, std::ios::binary);
      writer << "changed";
      writer.close();
      TEST_CHECK(writer.good());
    }
    verify->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
    waitForCompletion();
    TEST_CHECK(hasStatus("Checksums do not match") && inputs.back()->value() != expectedHash);
    TEST_CHECK(!save->enabled() && readSidecar() == expectedContents);
    TEST_CHECK(savedHash(sample, Algorithm::Sha256) == expectedHash);

    calculate->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
    waitForCompletion();
    TEST_CHECK(save->enabled());
    const auto changedHash = inputs.back()->value();
    TEST_CHECK(savedHash(sample, Algorithm::Sha256) == changedHash);

    const auto unknownManifest = root / "checksums.txt";
    const auto namedManifest = root / "checksums.sha256";
    const auto writeManifest = [](const auto& path, std::string_view hash) {
      std::ofstream writer(path, std::ios::binary);
      writer << hash << "  sample.txt\n";
      writer.close();
      TEST_CHECK(writer.good());
    };
    writeManifest(unknownManifest, expectedHash);
    writeManifest(namedManifest, expectedHash);
    TestManifestPicker picker;
    FileDialog::setPresenter(&picker);
    const auto resetPicker = nythera::test::makeScopeExit([] {
      FileDialog::cancelIfPending();
      FileDialog::setPresenter(nullptr);
    });
    const auto chooseSaveOption = [&](std::size_t index) {
      options->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
      constexpr std::array<std::string_view, 3> expectedOptions{
          "Create new manifest…",
          "Add to existing manifest…",
          "Add to existing manifest (All Files)…",
      };
      TEST_CHECK(std::ranges::equal(dropdown.options, expectedOptions));
      dropdown.choose(index);
      TEST_CHECK(FileDialog::currentOptions().startDirectory == root);
    };
    const auto newManifest = root / "new.sha256";
    chooseSaveOption(0);
    TEST_CHECK(FileDialog::currentOptions().mode == FileDialogMode::Save);
    FileDialog::complete(newManifest);
    waitForCompletion();
    TEST_CHECK(
        std::filesystem::is_regular_file(newManifest) && hasStatus("Checksum manifest saved.")
    );
    chooseSaveOption(1);
    TEST_CHECK(FileDialog::currentOptions().mode == FileDialogMode::Open);
    TEST_CHECK(FileDialog::currentOptions().extensions == std::vector<std::string>{".sha256"});
    FileDialog::complete(namedManifest);
    waitForCompletion();
    TEST_CHECK(hasStatus("Checksum manifest saved."));
    chooseSaveOption(2);
    TEST_CHECK(FileDialog::currentOptions().extensions.empty());
    FileDialog::complete(unknownManifest);
    waitForCompletion();
    TEST_CHECK(hasStatus("Checksum manifest saved."));

    writeManifest(unknownManifest, expectedHash);
    writeManifest(namedManifest, expectedHash);
    select.setSelectedIndex(1);
    TEST_CHECK(!save->enabled() && inputs.back()->value().empty());
    std::this_thread::sleep_for(std::chrono::milliseconds(Style::animNormal + 10));
    host.m_dialogHeightAnimation.tick(0.0F);
    arrange(size.second);
    TEST_CHECK(!visibleInScene(copy) && !visibleInScene(save) && !visibleInScene(options));
    TEST_CHECK(visibleInScene(calculate) && visibleInScene(verify));
    const auto chooseManifest = [&](const auto& path) {
      findButton("Choose Manifest…")->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
      TEST_CHECK(FileDialog::currentOptions().title == "Choose Checksum Manifest");
      FileDialog::complete(path);
      waitForCompletion();
      TEST_CHECK(
          inputs.front()->value() == expectedHash
          && inputs.back()->value().empty()
          && !save->enabled()
      );
    };
    select.setSelectedIndex(3);
    chooseManifest(namedManifest);
    TEST_CHECK(
        select.selectedText() == "SHA-256" && hasStatus("checksums.sha256") && !hasStatus(ambiguity)
    );
    chooseManifest(unknownManifest);
    TEST_CHECK(hasStatus(std::string(ambiguity) + "\nchecksums.txt"));
    chooseManifest(namedManifest);
    writeManifest(namedManifest, changedHash);
    verify->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
    waitForCompletion();
    TEST_CHECK(hasStatus("Checksums match") && inputs.front()->value() == changedHash);
    close->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
    TEST_CHECK(host.closeQueued());
    while (host.closeQueued())
      g_main_context_iteration(nullptr, false);
    TEST_CHECK(!dialog.isOpen());

    const filemanager::FilesRuntimeState heightOnlySaved(manager.m_runtimeState.statePath());
    TEST_CHECK(heightOnlySaved.loadDialogSize(sizeKey) == resizedHeightOnly);
    dialog.show(sample);
    TEST_CHECK(size == resizedHeightOnly);
    for (const auto& manualSize : {std::pair{820U, 700U}, std::pair{320U, 240U}}) {
      host.recordConfiguredSize(size.first, size.second);
      host.recordConfiguredSize(manualSize.first, manualSize.second);
      host.resizeToFitContent(renderer);
      TEST_CHECK(!host.m_dialogHeightAnimation.hasActive());
      host.forceCloseImmediate();

      const filemanager::FilesRuntimeState saved(manager.m_runtimeState.statePath());
      TEST_CHECK(saved.loadDialogSize(sizeKey, 1, 1) == manualSize);
      dialog.show(sample);
      TEST_CHECK(collect<Input>(*host.m_root).front()->value() == expectedHash);
      TEST_CHECK(size == manualSize);
    }
    host.recordConfiguredSize(size.first, size.second);
    arrange(size.second);
    TEST_CHECK(host.m_fitScroll->scrollable());
    host.resizeToFitContent(renderer);
    TEST_CHECK(!host.m_dialogHeightAnimation.hasActive());
    host.forceCloseImmediate();

    TEST_CHECK(std::filesystem::remove(sidecar));
    dialog.show(sample);
    auto* expectedInput = collect<Input>(*host.m_root).front();
    const auto waitUntil = [](auto condition) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
      while (!condition() && std::chrono::steady_clock::now() < deadline) {
        g_main_context_iteration(nullptr, false);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      TEST_CHECK(condition());
    };
    waitUntil([&] { return expectedInput->value() == changedHash; });
    const auto click = [&](std::string_view text) {
      const auto controls = collect<Button>(*host.m_root);
      const auto found = std::ranges::find_if(controls, [text](const Button* b) {
        return b->label() && b->label()->text() == text;
      });
      TEST_CHECK(found != controls.end());
      (*found)->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
    };
    const auto checkCompleted = [&] {
      const auto* algorithm = collect<Select>(*host.m_root).front();
      waitUntil([&] { return algorithm->enabled(); });
    };
    click("Verify");
    checkCompleted();
    TEST_CHECK(hasStatus("Checksums match") && expectedInput->value() == changedHash);
    expectedInput->selectAll();
    expectedInput->textInputApplyEdit({.commitText = expectedHash, .hasCommitText = true});
    click("Calculate");
    checkCompleted();
    TEST_CHECK(expectedInput->value() == expectedHash);
    click("Verify");
    checkCompleted();
    TEST_CHECK(hasStatus("Checksums do not match") && expectedInput->value() == expectedHash);
    TEST_CHECK(savedHash(sample, Algorithm::Sha256) == changedHash);
    host.forceCloseImmediate();

    const auto renamed = root / "renamed.txt";
    std::filesystem::rename(sample, renamed);
    dialog.show(renamed);
    click("Verify");
    checkCompleted();
    TEST_CHECK(hasStatus(
        "There is no saved checksum for this path and algorithm. Paste a hash or choose a manifest "
        "to verify."
    ));
    TEST_CHECK(savedHash(renamed, Algorithm::Sha256).empty());
    host.forceCloseImmediate();
  }

private:
  template <typename Control> static std::vector<Control*> collect(Node& root) {
    std::vector<Control*> controls;
    const auto visit = [&controls](const auto& self, Node& node) -> void {
      if (auto* control = dynamic_cast<Control*>(&node))
        controls.push_back(control);
      for (const auto& child : node.children())
        self(self, *child);
    };
    visit(visit, root);
    return controls;
  }
};

int main() {
  Style::setEmbeddedControls(true);
  return nythera::test::runTest([] {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-fm-checksum-dialog"});
    FileManagerTestAccess::checkChecksumDialog(env.work());
  });
}

#include "filemanager/file_manager.h"
#include "render/core/renderer.h"
#include "test_isolation.h"
#include "ui/controls/button.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/progress_bar.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/select.h"
#include "ui/controls/select_popup_context.h"
#include "ui/controls/separator.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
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
        std::string_view text, float fontSize, const TextFont&, float maxWidth, int maxLines, TextAlign, TextEllipsize,
        bool
    ) override {
      const float naturalWidth = static_cast<float>(text.size()) * fontSize * .5F;
      const float width = maxWidth > 0.0F ? std::min(maxWidth, naturalWidth) : naturalWidth;
      int lines = width > 0.0F ? static_cast<int>(std::ceil(naturalWidth / width)) : 0;
      if (maxLines > 0)
        lines = std::min(lines, maxLines);
      return {.width = width, .right = width, .bottom = fontSize * static_cast<float>(lines), .lineCount = lines};
    }
    TextMetrics measureFont(float fontSize, const TextFont&) override { return {.bottom = fontSize}; }
    void measureTextCursorStops(
        std::string_view, float, const std::vector<std::size_t>&, std::vector<float>&, const TextFont&
    ) override {}
    void measureTextCursorStopsWrapped(
        std::string_view, float, const std::vector<std::size_t>&, float, std::vector<TextCursorStop>&, const TextFont&
    ) override {}
    TextMetrics measureGlyph(char32_t, float size) override { return {.width = size, .right = size, .bottom = size}; }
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

    [[nodiscard]] bool isSelectDropdownOpen() const override { return static_cast<bool>(m_callbacks.onSelect); }

    void choose(std::size_t index) {
      TEST_CHECK(index < options.size() && isSelectDropdownOpen());
      std::exchange(m_callbacks, {}).onSelect(index);
    }

    std::vector<std::string> options;

  private:
    DropdownCallbacks m_callbacks;
  };
} // namespace

class FileManagerTestAccess {
public:
  static void checkChecksumDialogs(const std::filesystem::path& root) {
    TestDropdown dropdown;
    FileManager manager(root.string());
    auto& host = manager.m_modalDialog;
    StubRenderer renderer;
    host.m_initialLayoutRendererForTest = &renderer;
    std::pair<std::uint32_t, std::uint32_t> size;
    host.m_presentToplevelForTest = [&](auto&, auto*, auto measured) { size = measured; };
    const auto sample = root / "sample.txt";
    {
      std::ofstream writer(sample, std::ios::binary);
      writer << "abc";
      writer.close();
      TEST_CHECK(writer.good());
    }

    std::uint32_t calculateHeight = 0;
    std::uint32_t calculateWidth = 0;
    for (const bool verify : {false, true}) {
      auto& dialog = manager.m_checksumDialog;
      dialog.show(sample, verify);
      TEST_CHECK(dialog.isOpen());
      TEST_CHECK(host.isOpen());
      TEST_CHECK(host.m_customContent->selectDropdowns);
      TEST_CHECK(size.first > 0 && size.second > 0 && host.m_fitScroll);
      const auto fittedHeight = [&] { return host.contentFittedHeight(renderer, size.first); };
      const auto arrange = [&](std::uint32_t height) {
        host.m_root->arrange(renderer, {0, 0, static_cast<float>(size.first), static_cast<float>(height)});
      };
      TEST_CHECK(fittedHeight() == size.second);
      arrange(size.second);
      TEST_CHECK(!host.m_fitScroll->scrollable());
      if (verify) {
        TEST_CHECK(size.second > calculateHeight);
        TEST_CHECK(size.first == calculateWidth);
      } else {
        calculateHeight = size.second;
        calculateWidth = size.first;
      }
      host.m_root->setPopupContext(&dropdown);

      const auto buttons = collect<Button>(*host.m_root);
      const auto findButton = [&buttons](std::string_view label) -> const Button* {
        const auto found = std::ranges::find_if(buttons, [label](const Button* button) {
          return button->label() && button->label()->text() == label;
        });
        return found == buttons.end() ? nullptr : *found;
      };

      using namespace filemanager::checksum;
      const auto selects = collect<Select>(*host.m_root);
      TEST_CHECK(selects.size() == 1);
      auto& select = *selects.front();
      TEST_CHECK(select.enabled() && select.selectedText() == "SHA-256" && select.selectedIndex() == 0);
      auto* trigger = host.m_dispatcher.firstTabFocusUnder(&select);
      TEST_CHECK(trigger);
      const auto& row = select.parent()->children();
      TEST_CHECK(row.size() == 2 && row.back().get() == &select);
      const auto* title = dynamic_cast<const Label*>(row.front().get());
      TEST_CHECK(title && title->text() == "Algorithm");
      const auto* description = dynamic_cast<const Label*>(select.parent()->parent()->children().back().get());
      TEST_CHECK(description && !description->visible());
      TEST_CHECK(collect<Separator>(*host.m_root).size() == 2);

      constexpr std::array<std::string_view, 7> expectedOptions{
          "SHA-256", "SHA-384", "SHA-512", "BLAKE3", "XXH3-128", "MD5", "SHA-1",
      };
      for (std::size_t index = 0; index < expectedOptions.size(); ++index) {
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
      host.recordConfiguredSize(size.first, expandedHeight);
      select.setSelectedIndex(0);
      host.resizeToFitContent(renderer);
      TEST_CHECK(host.m_dialogHeightAnimation.hasActive());
      TEST_CHECK(host.m_fittedSize == size);
      host.recordConfiguredSize(size.first, expandedHeight + 20);
      host.resizeToFitContent(renderer);
      TEST_CHECK(!host.m_dialogHeightAnimation.hasActive());
      const auto* run = findButton(verify ? "Verify" : "Calculate");
      const auto* copy = findButton("Copy");
      const auto* close = findButton("Close");
      TEST_CHECK(run && run->enabled() && copy && !copy->enabled() && close && close->enabled());
      TEST_CHECK((findButton("Paste Hash") != nullptr) == verify);
      TEST_CHECK((findButton("Choose Manifest…") != nullptr) == verify);
      const auto inputs = collect<Input>(*host.m_root);
      TEST_CHECK(inputs.size() == (verify ? 2 : 1));
      const auto progress = collect<ProgressBar>(*host.m_root);
      TEST_CHECK(progress.size() == 1 && !progress.front()->visible());
      const std::string expectedHash = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
      const std::string longHash = "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a219"
                                   "2992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f";
      for (auto* input : inputs) {
        const auto markers = collect<Label>(*input->inputArea());
        TEST_CHECK(markers.size() == 1 && markers.front()->text() == "…");
        const auto* marker = markers.front();
        input->setValue(expectedHash);
        arrange(size.second);
        TEST_CHECK(!marker->visible());
        host.m_root->arrange(renderer, {0, 0, static_cast<float>(size.first) / 2.0F, static_cast<float>(size.second)});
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
      if (verify) {
        TEST_CHECK(host.focusedArea() == inputs.front()->inputArea());
        inputs.front()->textInputApplyEdit({.commitText = std::string(96, 'a'), .hasCommitText = true});
        TEST_CHECK(select.selectedText() == "SHA-384");
        inputs.front()->setValue("");
        inputs.front()->textInputApplyEdit({.commitText = std::string(64, 'a'), .hasCommitText = true});
        TEST_CHECK(select.selectedText() == "SHA-384");
        TEST_CHECK(std::ranges::any_of(collect<Label>(*host.m_root), [](const Label* label) {
          return label->visible()
              && label->text() == "This digest could be SHA-256 or BLAKE3. Check the selected algorithm.";
        }));
        TEST_CHECK(fittedHeight() > size.second);
        inputs.front()->setValue(longHash);
      }
      select.setSelectedIndex(verify ? 2 : 0);
      run->inputArea()->dispatchKey(XKB_KEY_space, ' ', 0, true);
      TEST_CHECK(!select.enabled() && progress.front()->visible());
      const auto runningHeight = fittedHeight();
      TEST_CHECK(runningHeight > size.second);
      arrange(size.second);
      TEST_CHECK(host.m_fitScroll->scrollable());
      arrange(runningHeight);
      TEST_CHECK(!host.m_fitScroll->scrollable());
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
      while (!select.enabled() && std::chrono::steady_clock::now() < deadline) {
        g_main_context_iteration(nullptr, false);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      TEST_CHECK(select.enabled() && copy->enabled() && inputs.back()->value() == (verify ? longHash : expectedHash));
      TEST_CHECK(std::ranges::any_of(collect<Label>(*host.m_root), [verify](const Label* label) {
        return label->visible() && label->text() == (verify ? "Checksums match" : "Checksum calculated.");
      }));
      TEST_CHECK(fittedHeight() > size.second);
      host.forceCloseImmediate();
      TEST_CHECK(!dialog.isOpen());
    }

    auto& dialog = manager.m_checksumDialog;
    constexpr std::uint32_t manualHeight = 700;
    for (const auto manualWidth : {820U, 320U}) {
      dialog.show(sample, false);
      host.recordConfiguredSize(size.first, size.second);
      host.recordConfiguredSize(manualWidth, manualHeight);
      host.resizeToFitContent(renderer);
      TEST_CHECK(!host.m_dialogHeightAnimation.hasActive());
      host.forceCloseImmediate();

      const filemanager::FilesRuntimeState saved(manager.m_runtimeState.statePath());
      TEST_CHECK(saved.loadDialogWidth("checksum_dialog_width") == manualWidth);
      dialog.show(sample, true);
      TEST_CHECK(size.first == manualWidth && size.second != manualHeight);
      TEST_CHECK(size.second == host.contentFittedHeight(renderer, manualWidth));
      host.forceCloseImmediate();
    }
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
  return nythera::test::runTest([] {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-fm-checksum-dialog"});
    FileManagerTestAccess::checkChecksumDialogs(env.work());
  });
}

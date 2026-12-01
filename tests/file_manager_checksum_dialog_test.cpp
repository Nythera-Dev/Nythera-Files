#include "filemanager/file_manager.h"
#include "test_isolation.h"
#include "ui/controls/button.h"
#include "ui/controls/label.h"

#include <algorithm>
#include <filesystem>
#include <string_view>
#include <vector>

class FileManagerTestAccess {
public:
  static void checkChecksumDialogs(const std::filesystem::path& root) {
    FileManager manager(root.string());
    auto& host = manager.m_modalDialog;
    host.m_presentToplevelForTest = [](auto&, auto*, auto) {};

    for (const bool verify : {false, true}) {
      auto& dialog = manager.m_checksumDialog;
      dialog.show(root / "sample.txt", verify);
      TEST_CHECK(dialog.isOpen());
      TEST_CHECK(host.isOpen());

      std::vector<const Button*> buttons;
      collectButtons(*host.m_root, buttons);
      const auto findButton = [&buttons](std::string_view label) -> const Button& {
        const auto found = std::ranges::find_if(buttons, [label](const Button* button) {
          return button->label() && button->label()->text() == label;
        });
        TEST_CHECK(found != buttons.end());
        return **found;
      };

      using namespace filemanager::checksum;
      for (const auto algorithm : manualAlgorithms) {
        const auto& button = findButton(label(algorithm));
        TEST_CHECK(button.enabled());
        TEST_CHECK(
            button.variant() == (algorithm == Algorithm::Sha256 ? ButtonVariant::Primary : ButtonVariant::Outline)
        );
      }
      TEST_CHECK(findButton(verify ? "Verify" : "Calculate").enabled());
      TEST_CHECK(!findButton("Copy").enabled());
      host.forceCloseImmediate();
      TEST_CHECK(!dialog.isOpen());
    }
  }

private:
  static void collectButtons(const Node& node, std::vector<const Button*>& buttons) {
    if (const auto* button = dynamic_cast<const Button*>(&node))
      buttons.push_back(button);
    for (const auto& child : node.children())
      collectButtons(*child, buttons);
  }
};

int main() {
  return nythera::test::runTest([] {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-fm-checksum-dialog"});
    FileManagerTestAccess::checkChecksumDialogs(env.work());
  });
}

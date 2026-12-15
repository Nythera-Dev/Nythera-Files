#include "config/color_spec.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/inherited_preferences.h"
#include "filemanager/settings/palette_colour_preference.h"
#include "filemanager/settings/settings_pages.h"
#include "render/core/color.h"
#include "render/scene/node.h"
#include "test_isolation.h"
#include "ui/controls/flex.h"
#include "ui/controls/select.h"
#include "ui/style.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <vector>

namespace {
  using namespace filemanager;

  template <typename T> void collectNodes(const Node* node, std::vector<const T*>& out) {
    if (!node)
      return;
    if (const auto* typed = dynamic_cast<const T*>(node))
      out.push_back(typed);
    for (const auto& child : node->children())
      collectNodes(child.get(), out);
  }

  void testPaletteColourPreference() {
    const nythera::test::ScopedTestEnv env({.prefix = "files-palette-preference"});
    filemanager::InheritedPreferences shellConfig;
    FileManagerSettings settings(shellConfig);
    const auto key = PreferencePath{"theme", "theme_file"};
    std::optional<ColorSpec> saved;
    std::function<void(Color)> apply;
    Color pickerInitial{};
    const auto inherited = colorSpecFromRole(ColorRole::Primary);
    const SettingsPageContext ctx{
        .settings = settings,
        .mutate = [&](const auto& fn) { return fn(settings); },
        .pickColor =
            [&](const std::string&, Color initial, auto callback) {
              pickerInitial = initial;
              apply = std::move(callback);
            },
    };
    const auto make = [&](Flex& card, std::optional<ColorSpec> overrideValue) {
      paletteColourPreference(
          card,
          ctx,
          "Example colour",
          {},
          key,
          overrideValue,
          inherited,
          "Inherit",
          [&](FileManagerSettings&, ColorSpec color) {
            saved = color;
            return true;
          }
      );
      std::vector<const Select*> selects;
      collectNodes(&card, selects);
      TEST_CHECK(selects.size() == 1);
      return const_cast<Select*>(selects.front());
    };

    Flex base;
    auto* dropdown = make(base, std::nullopt);
    TEST_CHECK(dropdown->selectedText() == "Inherit");
    dropdown->setSelectedIndex(kColorRoleTokens.size() + 1);
    TEST_CHECK(dropdown->selectedText() == "Inherit");
    TEST_CHECK(pickerInitial == resolveColorSpec(inherited));
    TEST_CHECK(apply && !saved);
    apply(hex("#247FC680"));
    TEST_CHECK(saved && colorSpecToConfigString(*saved) == "#247FC680");

    Flex customized;
    dropdown = make(customized, saved);
    TEST_CHECK(dropdown->selectedText() == "#247FC680");
    dropdown->setSelectedIndex(kColorRoleTokens.size() + 2);
    TEST_CHECK(pickerInitial == hex("#247FC680"));
    dropdown->setSelectedIndex(1);
    TEST_CHECK(saved && saved->role == kColorRoleTokens.front().role);
    TEST_CHECK(colorSpecToConfigString(*saved) == kColorRoleTokens.front().token);
    TEST_CHECK(settings.setThemeFile(env.work() / "palette.json"));
    dropdown->setSelectedIndex(0);
    TEST_CHECK(!settings.hasPreferenceKey(key));
  }

} // namespace

int main() {
  Style::setEmbeddedControls(true);
  return nythera::test::runTest(testPaletteColourPreference);
}

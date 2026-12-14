#pragma once

#include <array>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct ContextMenuControlEntry;

namespace filemanager {
  struct CustomAction;

  namespace context_menus {
    enum class Menu { File, Folder, Empty, Places, Tab };
    struct MenuInfo {
      Menu menu;
      const char* key;
      const char* label;
    };
    inline constexpr std::array menuInfos{
        MenuInfo{Menu::File, "context_menu_file", "File"},
        MenuInfo{Menu::Folder, "context_menu_folder", "Folder"},
        MenuInfo{Menu::Empty, "context_menu_empty", "Empty area"},
        MenuInfo{Menu::Places, "context_menu_places", "Places"},
        MenuInfo{Menu::Tab, "context_menu_tab", "Tab"},
    };
    constexpr const MenuInfo& info(Menu menu) { return menuInfos[static_cast<std::size_t>(menu)]; }

    struct Row {
      // An empty action is a separator. Custom actions use "custom:" followed by their persistent
      // ID.
      std::string action;
      bool shown = true;
      bool operator==(const Row&) const = default;
    };
    using Layout = std::vector<Row>;

    Layout decode(std::span<const std::string> tokens);
    std::vector<std::string> encode(const Layout& layout);
    std::string customKey(std::string_view id);

    Layout defaults(Menu menu, std::span<const CustomAction> customActions);
    // Include newly introduced built-ins and custom actions in an existing layout.
    Layout editableLayout(Layout saved, const Layout& defaults);
    std::string actionLabel(std::string_view key, std::span<const CustomAction> customActions);

    // Only transform rows already produced by the menu owner, preserving their payload and enabled
    // state. The callback resolves a transient custom menu ID to its persistent action ID for this
    // invocation.
    void apply(
        std::vector<ContextMenuControlEntry>& entries,
        const Layout& layout,
        const std::function<std::string_view(int)>& customId = {}
    );
  } // namespace context_menus
} // namespace filemanager

#include "filemanager/menus/context_menu_layout.h"

#include "filemanager/integrations/custom_actions.h"
#include "filemanager/menus/file_view_menu.h"

#include <algorithm>
#include <unordered_set>

namespace filemanager::context_menus {
  namespace {
    struct Action {
      int id;
      const char* key;
      const char* label;
      unsigned menus;
    };
    constexpr unsigned bit(Menu menu) { return 1U << static_cast<unsigned>(menu); }
    constexpr auto file = bit(Menu::File);
    constexpr auto folder = bit(Menu::Folder);
    constexpr auto target = file | folder;
    constexpr auto empty = bit(Menu::Empty);
    constexpr auto places = bit(Menu::Places);
    constexpr auto tab = bit(Menu::Tab);

    using namespace menu_id;
    // The existing group builder supplies the normal Files and Places ordering.
    constexpr Action actions[]{
        {kOpen, "open", "Open", target},
        {kOpenWithSubmenu, "open_with", "Open With", file},
        {kQuickLook, "quick_look", "Quick Look", target},
        {kGoToLinkTarget, "go_to_link_target", "Go to Link Target", target},
        {kOpenFolderInNewTab, "open_in_tab", "Open in New Tab", folder},
        {kOpenInSplitSubmenu, "open_in_split", "Open in Split", target},
        {kOpenFolderNewWindow, "open_in_window", "Open in New Window", folder},
        {kOpenFolderAsAdministrator, "open_as_administrator", "Open as Administrator", folder},
        {kOpenTerminalHere, "open_terminal_here", "Open Terminal Here", target | empty},
        {kCut, "cut", "Cut", target},
        {kCopy, "copy", "Copy", target},
        {kPaste, "paste", "Paste", target | empty},
        {kCopyLocation, "copy_location", "Copy Location", target},
        {kCreateNewSubmenu, "create_new", "Create New", target | empty},
        {kDuplicate, "duplicate", "Duplicate", target},
        {kRename, "rename", "Rename", target},
        {kTrash, "move_to_wastebin", "Move to Trash", target},
        {kDeletePermanently, "delete_permanently", "Delete Permanently", target},
        {kArchiveCompress, "compress", "Compress", target},
        {kArchiveExtract, "extract", "Extract", target},
        {kPinTargetToPlaces, "add_to_places", "Add to Places", folder},
        {kSortBySubmenu, "sort_by", "Sort By", target | empty},
        {kSaveProtectedChanges, "save_protected_changes", "Save Changes Back", target},
        {kChecksum, "calculate_checksum", "Checksum", file},
        {kBrowseArchive, "browse_archive", "Browse Archive in Files", file},
        {kOpenArchiveMemberWith, "open_archive_member_with", "Open Archive Member With…", target},
        {kExtractSelected, "extract_selected", "Extract Selected…", target},
        {kRestore, "restore", "Restore", target},
        {kRestoreTo, "restore_to", "Restore to…", target},
        {kProperties, "properties", "Properties", target},
        {kToggleViewMode, "switch_view", "Switch List/Grid View", empty},
        {kShowHidden, "show_hidden", "Show Hidden Files", empty},
        {kPinCurrentToPlaces, "add_current_folder_to_places", "Add This Folder to Places", empty},
        {kPlaceOpen, "place_open", "Open", places},
        {kPlaceOpenInNewTab, "place_open_in_tab", "Open in New Tab", places},
        {kPlaceOpenNewWindow, "place_open_in_window", "Open in New Window", places},
        {kPlaceMount, "place_mount", "Mount", places},
        {kPlaceUnmount, "place_unmount", "Unmount", places},
        {kPlaceEject, "place_eject", "Eject", places},
        {kPlaceRemove, "place_remove", "Remove from Places", places},
        {kPlacePin, "place_pin", "Add to Places", places},
        {kPlaceHide, "place_hide", "Hide from Places", places},
        {kPlaceUnhide, "place_unhide", "Show in Places", places},
        {kPlaceToggleShowHidden, "place_show_hidden", "Show Hidden Mounts", places},
        {kPlaceProperties, "place_properties", "Properties", places},
        {kEmptyWastebin, "empty_wastebin", "Empty Wastebin…", places | empty},
        {kTabContextNew, "tab_new", "New Tab", tab},
        {kTabContextDuplicate, "tab_duplicate", "Duplicate Tab", tab},
        {kTabContextSplitLeft, "tab_split_left", "Split Left", tab},
        {kTabContextSplitRight, "tab_split_right", "Split Right", tab},
        {kTabContextSplitUp, "tab_split_up", "Split Up", tab},
        {kTabContextSplitDown, "tab_split_down", "Split Down", tab},
        {kTabContextClose, "tab_close", "Close Tab", tab},
        {kTabContextCloseOthers, "tab_close_others", "Close Other Tabs", tab},
        {kTabContextCloseRight, "tab_close_right", "Close Tabs to the Right", tab},
        {kOpenContainingFolder, "open_containing_folder", "Open Containing Folder", target},
    };

    constexpr std::string_view customPrefix = "custom:";
    constexpr std::string_view hiddenPrefix = "hide:";
    constexpr std::string_view separator = "|";

    const Action* findAction(int id) { return std::ranges::find(actions, id, &Action::id); }

    std::string entryKey(int id, const std::function<std::string_view(int)>& customId = {}) {
      const auto* action = findAction(id);
      if (action != std::end(actions))
        return action->key;
      if (customId) {
        const auto idString = customId(id);
        if (!idString.empty())
          return customKey(idString);
      }
      return {};
    }
  } // namespace

  Layout decode(std::span<const std::string> tokens) {
    Layout layout;
    std::unordered_set<std::string_view> seen;
    const bool hasChecksum = std::ranges::any_of(tokens, [](std::string_view token) {
      return token == "calculate_checksum" || token == "hide:calculate_checksum";
    });
    for (std::string_view token : tokens) {
      if (token == separator) {
        layout.emplace_back();
        continue;
      }
      const bool shown = !token.starts_with(hiddenPrefix);
      if (!shown)
        token.remove_prefix(hiddenPrefix.size());
      if (token == "verify_checksum") {
        if (hasChecksum)
          continue;
        token = "calculate_checksum";
      }
      if (!token.empty() && token != separator && seen.insert(token).second)
        layout.push_back({std::string(token), shown});
    }
    return layout;
  }

  std::vector<std::string> encode(const Layout& layout) {
    std::vector<std::string> tokens;
    tokens.reserve(layout.size());
    for (const auto& row : layout) {
      if (row.action.empty())
        tokens.emplace_back(separator);
      else
        tokens.push_back(row.shown ? row.action : std::string(hiddenPrefix) + row.action);
    }
    return tokens;
  }

  std::string customKey(std::string_view id) { return std::string(customPrefix) + std::string(id); }

  Layout defaults(Menu menu, std::span<const CustomAction> customActions) {
    std::vector<ContextMenuControlEntry> entries;
    for (const auto& action : actions) {
      if ((action.menus & bit(menu)) != 0 && action.id != kOpenContainingFolder)
        entries.push_back({.id = action.id});
    }
    switch (menu) {
    case Menu::File:
    case Menu::Folder:
      groupFileMenuEntries(
          entries,
          menu == Menu::File ? FileMenuContext::File : FileMenuContext::Folder
      );
      entries.insert(entries.begin() + 1, {.id = kOpenContainingFolder});
      break;
    case Menu::Empty:
      groupFileMenuEntries(entries, FileMenuContext::Empty);
      break;
    case Menu::Places:
      groupFileMenuEntries(entries, FileMenuContext::Places);
      break;
    case Menu::Tab:
      entries.insert(entries.begin() + 2, {.separator = true});
      entries.insert(entries.begin() + 7, {.separator = true});
      break;
    }

    Layout layout;
    for (const auto& entry : entries)
      layout.push_back({entry.separator ? std::string{} : entryKey(entry.id)});

    if (menu == Menu::File || menu == Menu::Folder) {
      bool addedCustom = false;
      for (const auto& action : customActions) {
        if (!action.contextMenu || !(menu == Menu::File ? action.files : action.directories))
          continue;
        if (!addedCustom) {
          layout.emplace_back();
          addedCustom = true;
        }
        layout.push_back({customKey(action.id)});
      }
    }
    return layout;
  }

  Layout editableLayout(Layout saved, const Layout& defaults) {
    if (saved.empty())
      return defaults;
    bool missingCustomGroup = true;
    for (const auto& row : defaults) {
      if (row.action.empty() || std::ranges::find(saved, row.action, &Row::action) != saved.end())
        continue;
      if (row.action.starts_with(customPrefix) && missingCustomGroup) {
        saved.emplace_back();
        missingCustomGroup = false;
      }
      saved.push_back(row);
    }
    return saved;
  }

  std::string actionLabel(std::string_view key, std::span<const CustomAction> customActions) {
    if (key.starts_with(customPrefix)) {
      const auto id = key.substr(customPrefix.size());
      if (const auto found = std::ranges::find(customActions, id, &CustomAction::id);
          found != customActions.end())
        return found->name + (found->enabled ? "" : " (disabled)");
      return "Unavailable custom action";
    }
    const auto* action = std::ranges::find(actions, key, &Action::key);
    return action != std::end(actions) ? action->label : std::string(key);
  }

  void apply(
      std::vector<ContextMenuControlEntry>& entries,
      const Layout& layout,
      const std::function<std::string_view(int)>& customId
  ) {
    if (layout.empty())
      return;
    std::vector<std::string> keys;
    keys.reserve(entries.size());
    for (const auto& entry : entries)
      keys.push_back(entry.separator ? std::string{} : entryKey(entry.id, customId));

    std::vector<bool> used(entries.size());
    std::vector<ContextMenuControlEntry> result;
    bool pendingSeparator = false;
    const auto append = [&](std::size_t i) {
      if (pendingSeparator && !result.empty())
        result.push_back({.separator = true});
      result.push_back(std::move(entries[i]));
      pendingSeparator = false;
    };
    for (const auto& row : layout) {
      if (row.action.empty()) {
        pendingSeparator = true;
        continue;
      }
      for (std::size_t i = 0; i < entries.size(); ++i) {
        if (!used[i] && keys[i] == row.action) {
          used[i] = true;
          if (row.shown)
            append(i);
        }
      }
    }

    // Actions introduced since the layout was saved retain their relative default order.
    bool firstNewCustom = true;
    for (std::size_t i = 0; i < entries.size(); ++i) {
      if (used[i] || entries[i].separator)
        continue;
      if (firstNewCustom && keys[i].starts_with(customPrefix)) {
        pendingSeparator = true;
        firstNewCustom = false;
      }
      append(i);
    }
    entries = std::move(result);
  }
} // namespace filemanager::context_menus

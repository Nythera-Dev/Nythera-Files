#pragma once

#include "filemanager/file_manager_settings.h"
#include "ui/dialogs/file_dialog.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class Flex;

namespace filemanager {

  struct FolderViewTarget {
    std::string id;
    std::string name;
    std::filesystem::path path;

    bool operator==(const FolderViewTarget&) const = default;
  };

  struct ShortcutEditorState {
    std::string query;
    std::map<std::string, bool, std::less<>> expanded;
    std::optional<std::pair<shortcuts::Slot, KeyChord>> pending;
  };

  struct SettingsPageContext {
    FileManagerSettings& settings;
    float scale = 1.0F;
    bool modifiedOnly = false;
    std::vector<std::pair<Flex*, Flex*>>* cards = nullptr;
    // Executes a preference mutation against FileManagerSettings. On success,
    // FileManager applies live changes and the settings page rebuilds; on failure,
    // an error banner is shown and controls revert to the unchanged settings state.
    std::function<bool(std::function<bool(FileManagerSettings&)>)> mutate;
    // Executes a search/config.toml mutation against FileManagerSettings.
    std::function<bool(std::function<bool(FileManagerSettings&)>)> mutateSearch;
    std::function<void()> manageCustomSearches;
    std::function<void(std::optional<CustomSearch>)> editCustomSearch;
    std::function<void()> inspectThumbnailCache;
    std::string_view thumbnailCacheUsage;
    std::function<void()> clearThumbnailCache;
    std::function<void(FileDialogOptions, std::function<void(const std::filesystem::path&)>)> chooseFile;
    std::function<bool(const std::filesystem::path&, std::string&)> exportTheme;
    std::function<void(std::string, Color, std::function<void(Color)>)> pickColor;
    std::function<bool()> clearRecentHistory;
    std::function<bool()> clearSearchHistory;
    std::function<void(std::string, bool)> showStatus;
    std::optional<std::pair<std::string, FileColumns>> currentFolderWidths;
    std::function<void(std::string_view)> applyFolderWidths;
    std::function<void(FolderViewTarget)> configureFolderView;
    std::function<void(external_tools::Tool)> editCustomTool;
    std::function<void()> manageAssociations;
    std::function<void(std::optional<std::string>)> editCustomAction;
    std::function<void(std::string)> removeCustomAction;
    std::function<void(context_menus::Menu)> editContextMenu;
    std::function<void()> openTemplatesDirectory;
    ShortcutEditorState* shortcutEditor = nullptr;
    std::function<void()> rebuild;
  };

  void buildGeneralSettingsPage(Flex& parent, const SettingsPageContext& ctx);
  void buildAppearanceSettingsPage(Flex& parent, const SettingsPageContext& ctx);
  void buildNavigationSettingsPage(Flex& parent, const SettingsPageContext& ctx);
  void buildFilesFoldersSettingsPage(Flex& parent, const SettingsPageContext& ctx);
  void buildFolderViewEditor(Flex& parent, const SettingsPageContext& ctx, const FolderViewTarget& folder);
  void buildSearchSettingsPage(Flex& parent, const SettingsPageContext& ctx);
  void buildIntegrationsSettingsPage(Flex& parent, const SettingsPageContext& ctx);
  void buildShortcutsSettingsPage(Flex& parent, const SettingsPageContext& ctx);
  void buildAdvancedSettingsPage(Flex& parent, const SettingsPageContext& ctx);

} // namespace filemanager

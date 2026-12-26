#pragma once

#include "filemanager/config/file_manager_settings.h"
#include "filemanager/settings/optional_dependencies.h"
#include "ui/dialogs/file_dialog.h"
#include "ui/settings/settings_disclosure.h"
#include "ui/settings/settings_search.h"

#include <array>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

class Flex;
class InputArea;
class Node;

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

  enum class FilesCache : std::size_t { Thumbnails, Metadata, Extraction, Count };
  using CacheMessages = std::array<std::string, static_cast<std::size_t>(FilesCache::Count)>;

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
    std::function<void(std::optional<FilesCache>, bool)> manageCaches;
    const CacheMessages* cacheMessages = nullptr;
    bool cacheBusy = false;
    const OptionalDependencyStatus* dependencyStatus = nullptr;
    bool dependencyRefreshPending = false;
    std::function<void()> refreshDependencies;
    Flex** optionalDependenciesSection = nullptr;
    std::function<void(FileDialogOptions, std::function<void(const std::filesystem::path&)>)>
        chooseFile;
    std::function<bool(const std::filesystem::path&, std::string&)> exportTheme;
    std::function<void(std::string, Color, std::function<void(Color)>)> pickColor;
    std::function<bool()> clearRecentHistory;
    std::function<bool()> clearSearchHistory;
    std::function<void(std::string, bool)> showStatus;
    std::function<void(FolderViewTarget)> configureFolderView;
    std::function<void(external_tools::Tool)> editCustomTool;
    std::function<void()> manageAssociations;
    std::function<void(std::optional<std::string>)> editCustomAction;
    std::function<void(std::string)> removeCustomAction;
    std::function<void(context_menus::Menu)> editContextMenu;
    std::filesystem::path statePath;
    std::function<bool(const std::filesystem::path&)> openDirectory;
    std::function<void()> openTemplatesDirectory;
    ShortcutEditorState* shortcutEditor = nullptr;
    std::set<std::string_view>* expandedColumnCategories = nullptr;
    std::string_view categoryId;
    std::string_view categoryLabel;
    ui::SettingsDisclosureState* disclosure = nullptr;
    const std::set<std::string>* collapsedSections = nullptr;
    std::function<void(std::string)> toggleSection;
    std::function<void()> onDisclosureChanged;
    std::vector<std::pair<Flex*, InputArea*>>* sectionHeaders = nullptr;
    std::vector<ui::SettingsCollapsibleCard>* collapsibleCards = nullptr;
    std::string* activeGroupId = nullptr;
    std::string* activeGroupLabel = nullptr;
    std::unordered_map<std::string, Node*>* scrollTargets = nullptr;
    std::vector<ui::SettingsSearchEntry>* searchEntries = nullptr;
    std::function<void()> rebuild;
  };

  void buildFilePickerSettingsPage(Flex& parent, const SettingsPageContext& ctx);
  void buildGeneralSettingsPage(Flex& parent, const SettingsPageContext& ctx);
  void buildAppearanceSettingsPage(Flex& parent, const SettingsPageContext& ctx);
  void buildNavigationSettingsPage(Flex& parent, const SettingsPageContext& ctx);
  void buildFilesFoldersSettingsPage(Flex& parent, const SettingsPageContext& ctx);
  void buildFolderViewEditor(
      Flex& parent,
      const SettingsPageContext& ctx,
      const FolderViewTarget& folder
  );
  void buildSearchSettingsPage(Flex& parent, const SettingsPageContext& ctx);
  void buildIntegrationsSettingsPage(Flex& parent, const SettingsPageContext& ctx);
  void buildCustomisationSettingsPage(Flex& parent, const SettingsPageContext& ctx);
  void buildShortcutsSettingsPage(Flex& parent, const SettingsPageContext& ctx);
  void buildAdvancedSettingsPage(Flex& parent, const SettingsPageContext& ctx);
  void buildMaintenanceSettingsPage(Flex& parent, const SettingsPageContext& ctx);

} // namespace filemanager

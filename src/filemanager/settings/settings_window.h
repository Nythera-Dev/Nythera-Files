#pragma once

#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/dialogs/integration_dialog_controller.h"
#include "filemanager/settings/settings_category.h"
#include "filemanager/settings/settings_pages.h"
#include "render/animation/animation_manager.h"
#include "render/scene/input_dispatcher.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/select_dropdown_popup.h"
#include "ui/palette.h"
#include "ui/settings/settings_disclosure.h"
#include "ui/settings/settings_frame.h"
#include "ui/settings/settings_navigation.h"
#include "ui/settings/settings_search.h"
#include "wayland/toplevel_surface.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class Box;
class FileManagerTestAccess;
class Flex;
class InputArea;
class Label;
class Node;
class RenderContext;
class Renderer;
class RovingListNavHost;
class WaylandConnection;
struct KeyboardEvent;
struct PointerEvent;
struct wl_surface;

namespace filemanager {

  class SettingsWindow {
  public:
    struct Callbacks {
      std::function<void(const toml::table& previous)> onPreferencesChanged;
      std::function<void(const SearchSettings& previous)> onSearchSettingsChanged;
      std::function<void()> onManageCustomSearches;
      std::function<void(std::optional<CustomSearch>)> onEditCustomSearch;
      std::function<void(FilesCache, bool, std::function<void(std::string)>)> onManageCache;
      std::function<void(const OptionalDependencyStatus&)> onDependenciesRefreshed;
      std::function<bool(const std::filesystem::path&, std::string&)> onExportTheme;
      std::function<void(std::string, Color, std::function<void(Color)>)> onPickColor;
      std::function<bool()> onClearRecentHistory;
      std::function<bool()> onClearSearchHistory;
      std::function<void(ToplevelSurface*, external_tools::Tool, IntegrationDialogController::Save)>
          editCustomTool;
      std::function<void(ToplevelSurface*, IntegrationDialogController::Save)> manageAssociations;
      std::function<
          void(ToplevelSurface*, std::optional<std::string>, IntegrationDialogController::Save)>
          editCustomAction;
      std::function<void(ToplevelSurface*, std::string, IntegrationDialogController::Save)>
          removeCustomAction;
      std::function<void(ToplevelSurface*, context_menus::Menu, IntegrationDialogController::Save)>
          editContextMenu;
      std::function<bool(const std::filesystem::path&)> openDirectory;
      std::function<std::string()> openTemplatesDirectory;
    };

    SettingsWindow(
        WaylandConnection& wayland,
        RenderContext& renderContext,
        InheritedPreferences& inheritedPreferences,
        FileManagerSettings& settings,
        FilesRuntimeState& runtimeState,
        Callbacks callbacks,
        std::optional<FolderViewTarget> folder = std::nullopt
    );
    ~SettingsWindow();

    bool open(ToplevelSurface* parent = nullptr);
    void showOptionalDependencies();
    void close();

    [[nodiscard]] bool isOpen() const noexcept {
      return m_surface != nullptr && m_surface->isRunning();
    }
    [[nodiscard]] wl_surface* wlSurface() const noexcept;
    [[nodiscard]] bool ownsSurface(wl_surface* surface) const noexcept;
    [[nodiscard]] ToplevelSurface* surface() const noexcept { return m_surface.get(); }

    void prepareFrame(bool update, bool layout);
    [[nodiscard]] bool handlePointer(const PointerEvent& event);
    void handleKeyboard(const KeyboardEvent& event);

    void updateTheme();
    void onPreferencesReloaded();

    void selectCategory(SettingsCategory category);
    [[nodiscard]] SettingsCategory selectedCategory() const noexcept { return m_selectedCategory; }

  private:
    friend class ::FileManagerTestAccess;

    SettingsWindow& folderViewWindow(FolderViewTarget folder);
    void openFolderView(FolderViewTarget folder);
    void deferClose();
    void requestRebuild();
    void updateScene(Renderer& renderer, std::uint32_t width, std::uint32_t height);
    void layoutScene(Flex& root, Renderer& renderer, float width, float height);
    void buildScene(Renderer& renderer, std::uint32_t width, std::uint32_t height);
    void buildSceneForTesting(Renderer& renderer, std::uint32_t width, std::uint32_t height);
    void buildCategoryPage(SettingsCategory category, Flex& parent, const SettingsPageContext& ctx);
    void onSearchQueryChanged(std::string_view query);
    void rebuildSearchIndexIfNeeded();
    void buildSearchResults(Flex& parent, float scale);
    void navigateToSearchResult(const ui::SettingsSearchEntry& entry);
    void persistCollapsedSections();
    [[nodiscard]] bool mutatePreferences(const std::function<bool(FileManagerSettings&)>& fn);
    [[nodiscard]] bool mutateSearchPreferences(const std::function<bool(FileManagerSettings&)>& fn);
    [[nodiscard]] bool currentPageHasOverrides() const;
    [[nodiscard]] bool anySettingsHasOverrides() const;
    void resetCurrentPage();
    void resetAllPreferences();
    void showStatus(std::string message, bool isError);
    void dismissStatus();
    void addResizeEdges(Flex& root);
    void layoutResizeEdges(float width, float height);
    [[nodiscard]] SettingsPageContext makePageContext();

    WaylandConnection& m_wayland;
    RenderContext& m_renderContext;
    InheritedPreferences& m_inheritedPreferences;
    FileManagerSettings& m_settings;
    FilesRuntimeState& m_runtimeState;
    Callbacks m_callbacks;
    const std::optional<FolderViewTarget> m_folder;
    std::unique_ptr<SettingsWindow> m_folderWindow;

    AnimationManager m_animations;
    InputDispatcher m_input;
    std::unique_ptr<ToplevelSurface> m_surface;
    std::unique_ptr<SelectDropdownPopup> m_dropdown;
    std::unique_ptr<Flex> m_root;
    ui::SettingsFrame m_frame;
    Flex* m_sidebar = nullptr;
    RovingListNavHost* m_sidebarNav = nullptr;
    ScrollView* m_contentScroll = nullptr;
    InputArea* m_moveHandle = nullptr;
    Flex* m_headerRow = nullptr;
    Flex* m_modifiedFilter = nullptr;
    Flex* m_statusBanner = nullptr;
    std::array<InputArea*, 8> m_resizeEdges{};

    ScrollViewState m_sidebarScrollState;
    ScrollViewState m_contentScrollState;
    ui::SettingsDisclosureState m_disclosure{ui::SettingsDisclosureState::Mode::DefaultExpanded};
    ui::SettingsSearchIndex m_searchIndex;
    ui::SettingsNavigationController m_nav;
    std::string m_searchQuery;
    bool m_searchIndexDirty = true;
    SettingsCategory m_selectedCategory = SettingsCategory::General;
    bool m_modifiedOnly = false;
    ShortcutEditorState m_shortcutEditor;
    std::set<std::string_view> m_expandedColumnCategories;
    std::set<std::string_view> m_expandedSearchColumnCategories;
    bool m_confirmingPageReset = false;
    bool m_confirmingGlobalReset = false;
    bool m_contentDirty = true;
    bool m_suppressExternalReload = false;
    CacheMessages m_cacheMessages;
    std::size_t m_pendingCacheRequests = 0;
    void manageCaches(std::optional<FilesCache> cache, bool clear);
    void refreshDependencies();
    void toggleSection(const std::string& sectionKey);
    std::vector<std::pair<Flex*, InputArea*>> m_sectionHeaders;
    std::vector<ui::SettingsCollapsibleCard> m_collapsibleCards;
    std::unordered_map<std::string, Node*> m_scrollTargets;
    std::optional<OptionalDependencyStatus> m_dependencyStatus;
    bool m_dependencyRefreshPending = false;
    bool m_scrollToDependencies = false;
    Flex* m_optionalDependenciesSection = nullptr;
    std::uint64_t m_openGeneration = 0;
    std::string m_statusMessage;
    bool m_statusIsError = false;
    std::uint32_t m_preferredWidth = 860;
    std::uint32_t m_preferredHeight = 620;
    float m_sidebarWidth = ui::kSettingsSidebarDefaultWidth;
    std::uint32_t m_pointerSerial = 0;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
  };

} // namespace filemanager

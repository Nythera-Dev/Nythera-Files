#pragma once

#include "app/poll_source.h"
#include "config/config_merge.h"
#include "config/config_monitor.h"
#include "config/schema/declarative_schema.h"
#include "core/files/directory_scanner.h"
#include "core/files/file_display_format.h"
#include "filemanager/config/configuration_notice.h"
#include "filemanager/config/inherited_preferences.h"
#include "filemanager/config/recent_activity.h"
#include "filemanager/integrations/custom_actions.h"
#include "filemanager/integrations/integration_preferences.h"
#include "filemanager/interaction/application_shortcuts.h"
#include "filemanager/menus/context_menu_layout.h"
#include "filemanager/preview/preview_options.h"
#include "filemanager/search/fzf_search.h"
#include "filemanager/search/search_scope.h"
#include "filemanager/views/view_columns.h"
#include "filemanager/workspace/tab_presentation.h"
#include "theme/application_theme_overrides.h"
#include "ui/controls/branded_application_bar.h"
#include "util/checksum_engine.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

enum class LogLevel;
enum class ColorRole : std::uint8_t;
enum class PanelTransparencyMode : std::uint8_t;
struct Color;

namespace filemanager {
  namespace folder_icons {
    enum class StoragePreference;
  }

  struct StandardViewFolder {
    std::string_view id;
    std::string_view label;
    std::filesystem::path path;
  };

  [[nodiscard]] std::vector<StandardViewFolder> standardViewFolders();

  struct SavedPlace {
    std::string id;
    std::filesystem::path path;
    std::string label;
  };

  struct FileViewSettings {
    bool gridMode = false;
    bool showHidden = false;
    bool foldersFirst = true;
    bool hiddenLast = true;
    FileDialogSortField sortField = FileDialogSortField::Name;
    FileDialogSortOrder sortOrder = FileDialogSortOrder::Ascending;
  };

  struct SearchSettings {
    SearchLocations exclusions;
    std::vector<CustomSearch> profiles;
    SearchOptions standardOptions;
    bool operator==(const SearchSettings&) const = default;
  };

  enum class PickerView : std::uint8_t { List, Grid, Column };
  struct PickerPreferences {
    bool startLast = false;
    PickerView view = PickerView::List;
    FileDialogSortField sortField = FileDialogSortField::Name;
    bool descending = false;
    bool hidden = false;
    int zoom = 100;
    bool preview = false;
  };

  enum class StartupLocation : std::uint8_t { Home, Last, Custom };
  enum class ExternalOpenMode : std::uint8_t { NewTab, NewWindow };
  using BrandingMode = ui::ApplicationBrandingMode;
  enum class WindowDecorationsMode : std::uint8_t { Auto, On, Off };
  enum class NewTabLocation : std::uint8_t { Current, Home, Custom, Startup };
  enum class NewTabPosition : std::uint8_t { End, AfterCurrent };
  enum class MiddleClickFolderAction : std::uint8_t {
    BackgroundTab,
    ForegroundTab,
    NewWindow,
    None
  };
  enum class ClickActivation : std::uint8_t { Double, Single };
  enum class AddressBarMode : std::uint8_t { Breadcrumbs, FullPath };
  enum class AddressBarStyle : std::uint8_t { Precision, ChevronSegments, Pathline };

  using SizeFormat = nythera::files::SizeUnitFormat;
  using nythera::files::DateTimeFormat;

  inline constexpr int kDefaultWastebinAutoCleanupDays = 30;
  inline constexpr int kMinWastebinAutoCleanupDays = 1;
  inline constexpr int kMaxWastebinAutoCleanupDays = 365;
  inline constexpr int kDefaultUndoHistoryLimit = 32;
  inline constexpr int kMinUndoHistoryLimit = 1;
  inline constexpr int kMaxUndoHistoryLimit = 256;

  [[nodiscard]] const nythera::config::DeclarativeConfigSchema& filesConfigSchema();
  [[nodiscard]] std::optional<ConfigurationProblem>
  validateFilesConfig(const nythera::config::SourcedMergeResult& loaded);

  class FileManagerSettings final : public PollSource {
  public:
    using ProblemCallback =
        std::function<void(const ConfigurationProblem&, const std::filesystem::path&)>;
    using ReloadCallback = std::function<void(const toml::table& previous)>;

    explicit FileManagerSettings(const InheritedPreferences& inheritedPreferences);
    explicit FileManagerSettings(
        const InheritedPreferences& inheritedPreferences,
        const std::filesystem::path& configDir
    );
    void setReloadCallback(ReloadCallback callback) { m_onReload = std::move(callback); }
    void setManualReloadCallback(std::function<void()> callback) {
      m_onManualReload = std::move(callback);
    }
    void setProblemCallback(ProblemCallback callback);
    void dispatch(const std::vector<pollfd>& fds, std::size_t startIdx) override;
    bool reload();
    [[nodiscard]] const toml::table& preferences() const { return m_preferences; }
    [[nodiscard]] const nythera::config::ConfigSourceMap& sourceMap() const noexcept {
      return m_sources;
    }
    [[nodiscard]] const std::filesystem::path& configDir() const noexcept { return m_configDir; }
    [[nodiscard]] const SearchSettings& searchSettings() const { return m_searchSettings; }
    [[nodiscard]] bool saveStandardSearchOptions(SearchOptions options);
    [[nodiscard]] bool saveSearchExclusions(const SearchLocations& exclusions);
    [[nodiscard]] bool editCustomSearch(
        const std::optional<CustomSearch>& previous,
        const std::optional<CustomSearch>& replacement
    );
    void setSearchReloadCallback(std::function<void(const SearchSettings&)> callback) {
      m_onSearchReload = std::move(callback);
    }
    [[nodiscard]] const std::vector<shortcuts::Definition>& shortcutActions() const {
      return m_shortcutActions;
    }
    [[nodiscard]] const shortcuts::Overrides& shortcutOverrides() const {
      return m_shortcutOverrides;
    }
    bool
    setShortcut(const shortcuts::Slot& slot, std::optional<KeyChord> chord, bool reassign = false);
    bool resetShortcuts(std::string_view category, std::string_view id = {});
    bool importShortcuts(const std::filesystem::path& path);
    bool exportShortcuts(const std::filesystem::path& path, std::string& error) const;
    [[nodiscard]] bool readlineShortcuts() const;
    [[nodiscard]] std::optional<bool> readlineShortcutsOverride() const;
    [[nodiscard]] bool setReadlineShortcuts(std::optional<bool> enabled);
    [[nodiscard]] PanelTransparencyMode transparencyMode() const;
    [[nodiscard]] std::optional<PanelTransparencyMode> transparencyModeOverride() const;
    [[nodiscard]] bool setTransparencyMode(std::optional<PanelTransparencyMode> mode);
    [[nodiscard]] bool hasPreferenceKey(const nythera::config::ConfigKeyPath& path) const;
    [[nodiscard]] bool reset(const nythera::config::ConfigKeyPath& path);
    [[nodiscard]] bool resetKeys(std::span<const nythera::config::ConfigKeyPath> paths);
    [[nodiscard]] const std::string& lastSaveError() const noexcept { return m_lastSaveError; }
    [[nodiscard]] const InheritedPreferences& inheritedPreferences() const noexcept {
      return m_inheritedPreferences;
    }

    [[nodiscard]] bool fzfSearchEnabled() const;
    [[nodiscard]] bool setFzfSearchEnabled(bool enabled);
    [[nodiscard]] SearchMode searchDefaultMode() const;
    [[nodiscard]] bool setSearchDefaultMode(SearchMode mode);

    // Stage 3C: Search defaults, global inclusion policy, search presentation, and history
    [[nodiscard]] SearchScope searchDefaultScope() const;
    [[nodiscard]] bool setSearchDefaultScope(SearchScope scope);
    [[nodiscard]] std::string searchDefaultCustomScope() const;
    [[nodiscard]] bool setSearchDefaultCustomScope(std::string_view name);
    [[nodiscard]] bool searchGlobalIncludeSystem() const;
    [[nodiscard]] bool setSearchGlobalIncludeSystem(bool include);
    [[nodiscard]] bool searchGlobalIncludeInternal() const;
    [[nodiscard]] bool setSearchGlobalIncludeInternal(bool include);
    [[nodiscard]] bool searchGlobalIncludeRemovable() const;
    [[nodiscard]] bool setSearchGlobalIncludeRemovable(bool include);
    [[nodiscard]] bool searchGlobalIncludeNetwork() const;
    [[nodiscard]] bool setSearchGlobalIncludeNetwork(bool include);
    [[nodiscard]] GlobalSearchPolicy globalSearchPolicy() const;
    [[nodiscard]] ThumbnailPolicy searchThumbnailPolicy() const;
    [[nodiscard]] bool setSearchThumbnailPolicy(ThumbnailPolicy policy);
    [[nodiscard]] bool searchHistoryEnabled() const;
    [[nodiscard]] bool setSearchHistoryEnabled(bool enabled);
    [[nodiscard]] RecentRetention searchHistoryRetention() const;
    [[nodiscard]] bool setSearchHistoryRetention(RecentRetention retention);

    [[nodiscard]] static nythera::config::ConfigKeyPath searchViewKey(std::string_view key);
    [[nodiscard]] TabViewState loadSearchView() const;
    [[nodiscard]] bool saveSearchView(const TabViewState& next, const TabViewState& previous);

    [[nodiscard]] FileViewSettings loadFileView(bool search = false) const;
    [[nodiscard]] bool saveFileView(
        const FileViewSettings& settings,
        const FileViewSettings& previous,
        bool search = false
    );

    [[nodiscard]] TabViewState loadDirectoryView(std::string_view overrideId = {}) const;
    [[nodiscard]] static TabViewState resolveDirectoryView(
        const toml::table& preferences,
        const std::filesystem::path& directory,
        const toml::table& remembered = {}
    );
    [[nodiscard]] static bool hasSavedDirectoryViewMode(
        const toml::table& preferences,
        const std::filesystem::path& directory,
        const toml::table& remembered = {}
    );
    [[nodiscard]] static toml::table
    directoryViewPatch(const TabViewState& next, const TabViewState& previous);
    [[nodiscard]] bool includeSubfolders(std::string_view id) const;
    bool setIncludeSubfolders(std::string_view id, bool enabled);
    [[nodiscard]] static std::string
    folderViewId(const toml::table& preferences, const std::filesystem::path& directory);
    [[nodiscard]] std::vector<std::string> folderViewOverrides() const;
    [[nodiscard]] static nythera::config::ConfigKeyPath
    directoryViewKey(std::string_view id, std::string_view key);
    [[nodiscard]] bool
    saveDirectoryView(std::string_view id, const TabViewState& next, const TabViewState& previous);
    [[nodiscard]] bool resetFolderView(std::string_view id);
    [[nodiscard]] bool autoSaveFolderView() const;
    [[nodiscard]] bool setAutoSaveFolderView(bool enabled);
    [[nodiscard]] folder_icons::StoragePreference folderIconStorage() const;
    [[nodiscard]] bool setFolderIconStorage(folder_icons::StoragePreference preference);

    [[nodiscard]] bool showApplicationMenuBar() const;
    [[nodiscard]] bool setShowApplicationMenuBar(bool show);

    [[nodiscard]] bool alwaysShowTabBar() const;
    [[nodiscard]] bool setAlwaysShowTabBar(bool show);

    [[nodiscard]] bool openTabsInBackground() const;
    [[nodiscard]] bool setOpenTabsInBackground(bool background);

    [[nodiscard]] bool verifyTransferChecksums() const;
    [[nodiscard]] bool setVerifyTransferChecksums(bool enabled);
    [[nodiscard]] nythera::util::checksum::Algorithm transferChecksumAlgorithm() const;
    [[nodiscard]] bool setTransferChecksumAlgorithm(nythera::util::checksum::Algorithm algorithm);

    [[nodiscard]] LogLevel diskLogLevel() const;
    bool setDiskLogLevel(LogLevel level);

    [[nodiscard]] bool adminModeEnabled() const;
    [[nodiscard]] bool setAdminModeEnabled(bool enabled);
    [[nodiscard]] int adminInactivityTimeoutSeconds() const;
    [[nodiscard]] bool setAdminInactivityTimeoutSeconds(int seconds);

    void loadListColumnWidths(ViewColumns& out, bool search = false) const;
    [[nodiscard]] bool saveListColumnWidths(const ViewColumns& columns, bool search = false);

    void loadListColumnLayout(ViewColumnLayout& out, bool search = false) const;
    [[nodiscard]] bool saveListColumnLayout(const ViewColumnLayout& layout, bool search = false);

    [[nodiscard]] float loadViewScale(float defaultScale = 1.0F, bool search = false) const;
    [[nodiscard]] bool saveViewScale(float scale, bool search = false);

    [[nodiscard]] PreviewMode previewMode() const;
    [[nodiscard]] bool setPreviewMode(PreviewMode mode);
    [[nodiscard]] external_tools::Preference toolPreference(external_tools::Tool tool) const;
    bool setToolPreference(external_tools::Tool tool, const external_tools::Preference& preference);
    [[nodiscard]] bool preferExternalArchives() const;
    bool setPreferExternalArchives(bool external);
    [[nodiscard]] bool hasFileAssociations() const;
    [[nodiscard]] std::string fileAssociation(std::string_view mime) const;
    [[nodiscard]] std::map<std::string, std::string> fileAssociations() const;
    bool setFileAssociation(std::string_view mime, std::string_view desktopId);

    [[nodiscard]] std::optional<CustomAction> customAction(std::string_view id) const;
    [[nodiscard]] std::vector<CustomAction> customActions() const;
    bool setCustomAction(const CustomAction& action);
    bool removeCustomAction(std::string_view id);

    [[nodiscard]] context_menus::Layout contextMenuLayout(context_menus::Menu menu) const;
    bool saveContextMenuLayout(context_menus::Menu menu, const context_menus::Layout& layout);
    bool resetContextMenuLayout(context_menus::Menu menu);

    [[nodiscard]] bool avoidRedundantExtractionFolders() const;
    bool setAvoidRedundantExtractionFolders(bool enabled);
    [[nodiscard]] nythera::metadata::Scope metadataScope() const;
    [[nodiscard]] bool metadataCache() const;
    [[nodiscard]] bool metadataPrefetch() const;
    bool setMetadataScope(nythera::metadata::Scope scope);
    bool setMetadataCache(bool enabled);
    bool setMetadataPrefetch(bool enabled);

    [[nodiscard]] ThumbnailPolicy thumbnailPolicy() const;
    [[nodiscard]] bool setThumbnailPolicy(ThumbnailPolicy policy);
    [[nodiscard]] int thumbnailMaxFileMiB() const;
    [[nodiscard]] bool setThumbnailMaxFileMiB(int mib);
    [[nodiscard]] int metadataCacheMiB() const;
    bool setMetadataCacheMiB(int mib);
    [[nodiscard]] int thumbnailCacheMiB() const;
    [[nodiscard]] bool setThumbnailCacheMiB(int mib);

    [[nodiscard]] std::vector<SavedPlace> loadSavedPlaces() const;
    [[nodiscard]] bool saveSavedPlaces(
        const std::vector<SavedPlace>& places,
        const std::vector<std::string>* order = nullptr
    );

    [[nodiscard]] std::vector<std::string> loadPlaceOrder() const;
    [[nodiscard]] bool savePlaceOrder(const std::vector<std::string>& order);

    [[nodiscard]] std::vector<std::string> loadHiddenMounts() const;
    [[nodiscard]] bool saveHiddenMounts(const std::vector<std::string>& identities);

    // Stage 2: General preferences
    [[nodiscard]] PickerPreferences pickerPreferences() const;
    bool setPickerStartLast(bool value);
    bool setPickerView(PickerView value);
    bool setPickerSortField(FileDialogSortField value);
    bool setPickerDescending(bool value);
    bool setPickerHidden(bool value);
    bool setPickerZoom(int value);
    bool setPickerPreview(bool value);

    [[nodiscard]] StartupLocation startupLocation() const;
    [[nodiscard]] bool setStartupLocation(StartupLocation location);
    [[nodiscard]] std::filesystem::path startupCustomPath() const;
    [[nodiscard]] bool setStartupCustomPath(const std::filesystem::path& path);
    [[nodiscard]] bool restoreTabs() const;
    [[nodiscard]] bool setRestoreTabs(bool restore);
    [[nodiscard]] bool rememberWindowGeometry() const;
    [[nodiscard]] bool setRememberWindowGeometry(bool remember);
    [[nodiscard]] ExternalOpenMode externalOpenMode() const;
    [[nodiscard]] bool setExternalOpenMode(ExternalOpenMode mode);
    [[nodiscard]] bool confirmCloseMultipleTabs() const;
    [[nodiscard]] bool setConfirmCloseMultipleTabs(bool confirm);
    [[nodiscard]] bool confirmCloseActiveOperations() const;
    [[nodiscard]] bool setConfirmCloseActiveOperations(bool confirm);

    // Stage 2: Appearance preferences
    [[nodiscard]] bool inheritShellTheme() const;
    [[nodiscard]] bool setInheritShellTheme(bool inherit);
    [[nodiscard]] std::optional<ThemeMode> themeModeOverride() const;
    [[nodiscard]] bool setThemeModeOverride(std::optional<ThemeMode> mode);
    [[nodiscard]] std::filesystem::path themeFile() const;
    [[nodiscard]] bool setThemeFile(const std::filesystem::path& path);
    [[nodiscard]] std::map<ColorRole, Color> themeColorOverrides() const;
    [[nodiscard]] std::optional<Color> themeColorOverride(ColorRole role) const;
    [[nodiscard]] bool setThemeColorOverride(ColorRole role, std::optional<Color> color);
    [[nodiscard]] bool clearAllThemeColorOverrides();
    [[nodiscard]] nythera::theme::ApplicationThemeOverrides applicationThemeOverrides() const;
    [[nodiscard]] std::optional<std::string> fontFamilyOverride() const;
    [[nodiscard]] std::string effectiveFontFamily() const;
    [[nodiscard]] bool setFontFamilyOverride(std::optional<std::string> family);
    [[nodiscard]] std::optional<std::string> iconThemeOverride() const;
    [[nodiscard]] bool setIconThemeOverride(std::optional<std::string> theme);
    [[nodiscard]] std::optional<bool> animationsEnabledOverride() const;
    [[nodiscard]] bool effectiveAnimationsEnabled() const;
    [[nodiscard]] bool setAnimationsEnabledOverride(std::optional<bool> enabled);
    [[nodiscard]] std::optional<float> animationSpeedOverride() const;
    [[nodiscard]] float effectiveAnimationSpeed() const;
    [[nodiscard]] bool setAnimationSpeedOverride(std::optional<float> speed);
    [[nodiscard]] std::optional<bool> hazeEnabledOverride() const;
    [[nodiscard]] bool effectiveHazeEnabled() const;
    [[nodiscard]] bool setHazeEnabledOverride(std::optional<bool> enabled);
    [[nodiscard]] BrandingMode brandingMode() const;
    [[nodiscard]] bool setBrandingMode(BrandingMode mode);
    [[nodiscard]] WindowDecorationsMode windowDecorationsMode() const;
    [[nodiscard]] bool setWindowDecorationsMode(WindowDecorationsMode mode);

    // Stage 2: Navigation preferences
    [[nodiscard]] NewTabLocation newTabLocation() const;
    [[nodiscard]] bool setNewTabLocation(NewTabLocation location);
    [[nodiscard]] std::filesystem::path newTabCustomPath() const;
    [[nodiscard]] bool setNewTabCustomPath(const std::filesystem::path& path);
    [[nodiscard]] NewTabPosition newTabPosition() const;
    [[nodiscard]] bool setNewTabPosition(NewTabPosition position);
    [[nodiscard]] MiddleClickFolderAction middleClickFolder() const;
    [[nodiscard]] bool setMiddleClickFolder(MiddleClickFolderAction action);
    [[nodiscard]] ClickActivation clickActivation() const;
    [[nodiscard]] bool setClickActivation(ClickActivation activation);
    [[nodiscard]] AddressBarMode addressBarMode() const;
    [[nodiscard]] bool setAddressBarMode(AddressBarMode mode);
    [[nodiscard]] AddressBarStyle addressBarStyle() const;
    [[nodiscard]] bool setAddressBarStyle(AddressBarStyle style);
    [[nodiscard]] bool showPlacesPersonal() const;
    [[nodiscard]] bool setShowPlacesPersonal(bool show);
    [[nodiscard]] bool showPlacesDevices() const;
    [[nodiscard]] bool setShowPlacesDevices(bool show);
    [[nodiscard]] bool showPlacesNetwork() const;
    [[nodiscard]] bool setShowPlacesNetwork(bool show);
    [[nodiscard]] bool showPlacesCapacity() const;
    [[nodiscard]] bool setShowPlacesCapacity(bool show);
    [[nodiscard]] bool recentActivityEnabled() const;
    [[nodiscard]] bool setRecentActivityEnabled(bool enabled);
    [[nodiscard]] bool showRecentSidebar() const;
    [[nodiscard]] bool setShowRecentSidebar(bool show);
    [[nodiscard]] bool showFrequentLocations() const;
    [[nodiscard]] bool setShowFrequentLocations(bool show);
    [[nodiscard]] int frequentLocationsCount() const;
    [[nodiscard]] bool setFrequentLocationsCount(int count);
    [[nodiscard]] RecentRetention recentRetention() const;
    [[nodiscard]] bool setRecentRetention(RecentRetention retention);

    // Stage 3B: Size display, date/time formatting, Wastebin, and Undo/Redo preferences
    [[nodiscard]] SizeFormat sizeFormat() const;
    [[nodiscard]] bool setSizeFormat(SizeFormat format);
    [[nodiscard]] bool showFolderItemCount() const;
    [[nodiscard]] bool setShowFolderItemCount(bool show);
    [[nodiscard]] DateTimeFormat dateFormat() const;
    [[nodiscard]] bool setDateFormat(DateTimeFormat format);
    [[nodiscard]] std::string dateCustomFormat() const;
    [[nodiscard]] bool setDateCustomFormat(std::string_view format);
    [[nodiscard]] nythera::files::FileDisplayFormat displayFormat() const;
    [[nodiscard]] bool confirmMoveToWastebin() const;
    [[nodiscard]] bool setConfirmMoveToWastebin(bool confirm);
    [[nodiscard]] bool confirmEmptyWastebin() const;
    [[nodiscard]] bool setConfirmEmptyWastebin(bool confirm);
    [[nodiscard]] bool wastebinAutoCleanupEnabled() const;
    [[nodiscard]] bool setWastebinAutoCleanupEnabled(bool enabled);
    [[nodiscard]] int wastebinAutoCleanupDays() const;
    [[nodiscard]] bool setWastebinAutoCleanupDays(int days);
    [[nodiscard]] bool undoRedoEnabled() const;
    [[nodiscard]] bool setUndoRedoEnabled(bool enabled);
    [[nodiscard]] int undoHistoryLimit() const;
    [[nodiscard]] bool setUndoHistoryLimit(int limit);

  protected:
    void doAddPollFds(std::vector<pollfd>& fds) override;

  private:
    using Change = std::pair<nythera::config::ConfigKeyPath, std::optional<std::string>>;
    bool save(std::vector<Change> changes, bool checkShortcutSnapshot = false);
    bool saveShortcutOverrides(const shortcuts::Overrides& next);
    void recordSelfWrite(const std::filesystem::path& path, std::string content);
    bool reloadSearchSettings();
    [[nodiscard]] std::filesystem::path searchSettingsPath() const;
    void reportProblem(ConfigurationProblem problem);
    void accept(nythera::config::SourcedMergeResult loaded, bool notify);

    const InheritedPreferences& m_inheritedPreferences;
    const std::filesystem::path m_configDir;
    toml::table m_preferences;
    std::vector<shortcuts::Definition> m_shortcutActions = shortcuts::builtins();
    shortcuts::Overrides m_shortcutOverrides;
    nythera::config::ConfigSourceMap m_sources;
    SearchSettings m_searchSettings;
    std::function<void(const SearchSettings&)> m_onSearchReload;
    ReloadCallback m_onReload;
    std::function<void()> m_onManualReload;
    ProblemCallback m_onProblem;
    std::optional<ConfigurationProblem> m_problem;
    std::string m_lastSaveError;
    std::optional<nythera::config::ApplicationConfigMonitor> m_monitor;
  };

} // namespace filemanager

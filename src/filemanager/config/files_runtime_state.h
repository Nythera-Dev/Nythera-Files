#pragma once

#include "config/state_store.h"
#include "filemanager/workspace/split_layout.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace filemanager {

  struct WindowGeometryState {
    std::uint32_t width = 1120;
    std::uint32_t height = 760;
    bool maximized = false;
  };

  struct SavedSplitNodeData {
    std::filesystem::path path;
    SplitOrientation orientation = SplitOrientation::Horizontal;
    float fraction = kDefaultSplitFraction;
    int first = -1;
    int second = -1;
  };

  struct SavedTabLayout {
    std::vector<SavedSplitNodeData> nodes;
    std::size_t activeLeafIndex = 0;
  };

  struct SavedTabsState {
    std::vector<std::filesystem::path> paths;
    std::size_t activeIndex = 0;
    std::vector<SavedTabLayout> layouts;
  };

  struct WastebinAutoCleanupRecord {
    std::int64_t timestampSec = 0;
    std::string policyToken;
  };

  class FilesRuntimeState {
  public:
    FilesRuntimeState();
    explicit FilesRuntimeState(std::filesystem::path runtimeStatePath);

    [[nodiscard]] static std::filesystem::path defaultStatePath();
    [[nodiscard]] static bool prepareStateLayout();
    [[nodiscard]] std::filesystem::path stateDir() const;
    [[nodiscard]] const std::filesystem::path& statePath() const noexcept { return m_state.path(); }
    [[nodiscard]] std::filesystem::path wastebinLockPath() const;

    [[nodiscard]] toml::table loadFolderView(const std::filesystem::path& directory) const;
    [[nodiscard]] bool
    saveFolderView(const std::filesystem::path& directory, const toml::table& changes);
    [[nodiscard]] bool resetFolderView(const std::filesystem::path& directory);

    [[nodiscard]] std::unordered_map<std::string, std::string> loadNetworkDeviceLabels() const;
    [[nodiscard]] bool saveNetworkDeviceLabel(std::string_view deviceKey, std::string_view label);
    [[nodiscard]] float loadNetworkGridZoom() const;
    [[nodiscard]] float loadNetworkListZoom() const;
    [[nodiscard]] bool saveNetworkGridZoom(float scale);
    [[nodiscard]] bool saveNetworkListZoom(float scale);

    [[nodiscard]] float loadPreviewWidth() const;
    [[nodiscard]] bool savePreviewWidth(float width);

    [[nodiscard]] float loadSidebarWidth(float defaultWidth, float minWidth, float maxWidth) const;
    [[nodiscard]] bool saveSidebarWidth(float width);

    [[nodiscard]] float
    loadStatusHeight(float defaultHeight, float minHeight, float maxHeight) const;
    [[nodiscard]] bool saveStatusHeight(float height);

    [[nodiscard]] bool placesSectionExpanded(std::string_view key) const;
    [[nodiscard]] bool setPlacesSectionExpanded(std::string_view key, bool expanded);

    [[nodiscard]] static std::string
    dialogSizeStateKey(std::string_view title, bool conflictDialog);
    [[nodiscard]] std::optional<std::pair<std::uint32_t, std::uint32_t>> loadDialogSize(
        std::string_view key,
        std::uint32_t minWidth = 360,
        std::uint32_t minHeight = 180
    ) const;
    [[nodiscard]] bool
    saveDialogSize(std::string_view key, std::uint32_t width, std::uint32_t height);
    [[nodiscard]] std::optional<std::uint32_t> loadDialogWidth(std::string_view key) const;
    [[nodiscard]] bool saveDialogWidth(std::string_view key, std::uint32_t width);

    [[nodiscard]] std::optional<std::pair<std::uint32_t, std::uint32_t>> loadPropertiesSize() const;
    [[nodiscard]] bool savePropertiesSize(std::uint32_t width, std::uint32_t height);

    [[nodiscard]] std::optional<std::pair<std::uint32_t, std::uint32_t>>
    loadSettingsWindowSize() const;
    [[nodiscard]] bool saveSettingsWindowSize(std::uint32_t width, std::uint32_t height);
    [[nodiscard]] std::vector<std::string> loadCollapsedSettingsSections() const;
    [[nodiscard]] bool saveCollapsedSettingsSections(const std::vector<std::string>& sections);

    [[nodiscard]] std::optional<WindowGeometryState> loadMainWindowGeometry() const;
    [[nodiscard]] bool saveMainWindowGeometry(const WindowGeometryState& geometry);

    [[nodiscard]] std::optional<std::filesystem::path> loadLastVisitedLocation() const;
    [[nodiscard]] bool saveLastVisitedLocation(const std::filesystem::path& path);

    [[nodiscard]] std::optional<std::filesystem::path> loadLastPickerFolder() const;
    bool saveLastPickerFolder(const std::filesystem::path& path);

    [[nodiscard]] SavedTabsState loadLastWindowTabs() const;
    [[nodiscard]] bool saveLastWindowTabs(const SavedTabsState& tabs);

    [[nodiscard]] std::optional<WastebinAutoCleanupRecord>
    loadWastebinAutoCleanupRecord(bool reloadFromDisk = false);
    [[nodiscard]] bool saveWastebinAutoCleanupRecord(const WastebinAutoCleanupRecord& record);
    [[nodiscard]] bool clearWastebinAutoCleanupPolicyToken();

    [[nodiscard]] std::optional<std::int64_t>
    loadWastebinLastAutoCleanup(bool reloadFromDisk = false);
    [[nodiscard]] bool saveWastebinLastAutoCleanup(std::int64_t unixSec);

  private:
    bool updateRuntimeState(const std::function<bool()>& update);
    [[nodiscard]] std::optional<std::pair<std::uint32_t, std::uint32_t>>
    loadWindowSize(std::string_view key, std::uint32_t minWidth, std::uint32_t minHeight) const;

    StateStore m_state;
  };

} // namespace filemanager

#pragma once

#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/config/recent_activity_store.h"
#include "filemanager/directory/path_resolution_cache.h"
#include "filemanager/places/places_model.h"
#include "ui/controls/context_menu_popup.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <gio/gio.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

class Button;
class FileManagerTestAccess;
class FileOperationManager;
class Flex;
class Label;
class ProgressBar;
class ScrollView;
class ToplevelSurface;

struct PointerEvent;

namespace filemanager {
  class FileManagerSettings;
  class FilesRuntimeState;
  class PathResolutionCache;
  class RuntimeFileLock;
} // namespace filemanager

namespace filemanager {

  class PlacesSidebarController {
  public:
    struct Callbacks {
      std::function<std::filesystem::path()> currentPath;
      std::function<bool()> isBrowsingTrash;
      std::function<bool()> isQuitting;
      std::function<float()> sidebarWidth;
      std::function<bool()> hasPendingClipboardOrRename;
      std::function<void(const std::filesystem::path&, bool recordHistory)> onNavigate;
      std::function<void(std::vector<ContextMenuControlEntry>, float x, float y)> onShowMenu;
      std::function<void(std::uint32_t serial)> onInputSerial;
      std::function<
          void(std::string title, std::string message, bool password, std::function<void(std::optional<std::string>)>)>
          onTextPrompt;
      std::function<void(
          std::string title, std::string message, std::vector<std::pair<std::string, int>> choices,
          std::function<void(int)> response
      )>
          onShowDialog;
      std::function<void(std::string)> onStatus;
      std::function<void()> onUpdateNavigationControls;
      std::function<void()> onRequestLayout;
      std::function<void()> onRequestRedraw;
      std::function<void(std::uint32_t serial, std::uint32_t shape)> onSetCursorShape;
      std::function<void()> onCancelPointerCapture;
      std::function<void(const PointerEvent&, float x, float y)> onPointerAxis;
      std::function<void()> onClearDropPlace;
      std::function<void(const std::filesystem::path& mountPath)> onMountRemoved;
      std::function<void(const Place& place)> onMiddleClickPlace;
      std::function<bool()> isBrowsingRecent;
      std::function<std::vector<LocationActivityRecord>()> frequentLocations;
      std::function<void(const std::filesystem::path& path, bool pin)> onTogglePinFrequentLocation;
      std::function<void(std::vector<ContextMenuControlEntry>, const Node&, std::function<void(int)>)>
          onShowFrequentMenu;
      std::function<void(const std::filesystem::path& path)> onRemoveFrequentLocation;
      std::function<void(const std::filesystem::path& path)> onExcludeFrequentLocation;
    };

    PlacesSidebarController(
        FileManagerSettings& settings, FilesRuntimeState& runtimeState, FileOperationManager& operations,
        PathResolutionCache& pathCache, Callbacks callbacks
    );
    ~PlacesSidebarController();

    void attachUi(ScrollView* scroll, Flex* content);
    void detachUi();
    void shutdown();

    void reloadPreferences();
    void markDirty(bool refreshCapacity = false);
    [[nodiscard]] bool isDirty() const noexcept { return m_dirty; }
    void rebuild();

    void savePlace(const std::filesystem::path& requested, bool verifiedDirectory = false);
    void removeSavedPlace(std::string_view identity);
    void persistSavedPlaces();
    [[nodiscard]] bool isPersonalPlaceSaved(const std::filesystem::path& path) const;

    [[nodiscard]] std::optional<std::string>
    placeInsertionAt(float x, float y, std::string_view group, bool edgesOnly) const;
    void showPlaceInsertion(const std::optional<std::string>& before);
    void reorderPlace(const std::string& identity, const std::string& before);
    void pinFolders(const std::vector<std::string>& paths, const std::string& before, bool verifiedDirectories = false);

    [[nodiscard]] std::vector<ContextMenuControlEntry> placeMenuEntries(const Place& place) const;
    void openPlaceMenu(const Place& place, float x, float y);
    void openPlacesVisibilityMenu(float x, float y);
    void setPlaceHidden(const Place& place, bool hidden);
    void toggleShowHiddenMounts();
    void operatePlace(const Place& place, PlaceOperation operation);

    void refreshCapacities();
    void cancelCapacityQueries();
    void updateCapacityBarWidths(float sidebarWidth);
    void updateActiveHighlight(const std::filesystem::path& currentPath, bool browsingTrash);
    void invalidateMountCapacitiesForPath(const std::filesystem::path& path);

    [[nodiscard]] bool gestureActive() const noexcept { return m_reorderId.has_value(); }
    [[nodiscard]] bool isReordering() const noexcept { return m_reordering; }
    void cancelGesture();
    bool handleActiveReorderPointer(const PointerEvent& event, float x, float y, std::uint32_t pointerSerial);
    bool tryBeginReorderPress(const PointerEvent& event, float x, float y);

    [[nodiscard]] std::optional<std::filesystem::path> dropDestinationAt(float x, float y) const;
    [[nodiscard]] std::optional<std::size_t> rowIndexAt(float x, float y) const;
    [[nodiscard]] bool hasActiveDeviceOperations() const noexcept { return !m_deviceOperations.empty(); }
    [[nodiscard]] const std::optional<Place>& placeMenuTarget() const noexcept { return m_placeMenuTarget; }
    [[nodiscard]] const std::vector<std::pair<Button*, Place>>& placeRows() const noexcept { return m_placeRows; }
    [[nodiscard]] std::vector<Place> discoverPlaces() const {
      return m_model ? m_model->discover(false) : std::vector<Place>{};
    }
    [[nodiscard]] ScrollView* scrollView() const noexcept { return m_scroll; }

  private:
    std::unique_ptr<Flex> buildRecentRow(const Place& place);
    friend class ::FileManagerTestAccess;

    struct PlaceCapacityView {
      std::string identity;
      std::string capacityIdentity;
      std::filesystem::path mountPath;
      Label* freeSpaceLabel = nullptr;
      ProgressBar* bar = nullptr;
      Button* row = nullptr;
    };

    struct CapacityInfo {
      std::uint64_t total = 0;
      std::uint64_t free = 0;
      std::string filesystemType;
      std::string filesystemId;
      std::chrono::steady_clock::time_point updatedAt;
    };

    void requestPlaceCapacity(const PlaceCapacityView& place, bool forceRefresh = false);
    void completePlaceCapacityQuery(
        const std::string& identity, const std::string& requestKey, GCancellable* cancellable, GFileInfo* info,
        bool cancelled
    );
    static void placeCapacityReady(GObject* source, GAsyncResult* result, gpointer data);

    FileManagerSettings& m_settings;
    FilesRuntimeState& m_runtimeState;
    FileOperationManager& m_operations;
    PathResolutionCache& m_pathCache;
    Callbacks m_callbacks;

    std::unique_ptr<PlacesModel> m_model;
    ScrollView* m_scroll = nullptr;
    Flex* m_content = nullptr;

    std::vector<SavedPlace> m_savedPlaces;
    bool m_savedPlacesLoaded = false;
    bool m_showHiddenMounts = false;
    bool m_dirty = false;
    bool m_refreshCapacity = false;

    std::vector<std::pair<std::string, Flex*>> m_insertionLines;
    std::optional<Place> m_placeMenuTarget;
    std::vector<std::pair<Button*, Place>> m_placeRows;
    std::vector<std::pair<Button*, std::filesystem::path>> m_placeButtons;
    std::vector<PlaceCapacityView> m_placeCapacities;
    std::unordered_map<std::string, CapacityInfo> m_capacityCache;
    std::unordered_map<std::string, std::string> m_placeFilesystemIds;
    std::unordered_map<std::string, GCancellable*> m_capacityQueries;
    std::unordered_set<std::string> m_deviceOperations;
    std::unordered_map<std::string, std::shared_ptr<RuntimeFileLock>> m_deviceWastebinLocks;
    std::vector<std::shared_ptr<GMountOperation>> m_mountPrompts;

    bool m_reordering = false;
    std::optional<std::string> m_reorderId;
    std::optional<std::string> m_reorderBefore;
    float m_dragStartX = 0.0F;
    float m_dragStartY = 0.0F;

    std::shared_ptr<int> m_placesAlive = std::make_shared<int>(0);
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
  };

} // namespace filemanager

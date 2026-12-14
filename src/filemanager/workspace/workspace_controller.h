#pragma once

#include "filemanager/network/network_explorer_view.h"
#include "filemanager/views/file_list_header.h"
#include "filemanager/views/folder_columns.h"
#include "filemanager/workspace/pane_hit.h"
#include "filemanager/workspace/pane_view_adapter.h"
#include "filemanager/workspace/tab_manager.h"
#include "render/animation/animation_manager.h"
#include "render/scene/input_dispatcher.h"

#include <array>
#include <functional>
#include <memory>
#include <optional>

class Box;
class Glyph;

namespace filemanager {
  class WorkspaceController {
  public:
    struct Callbacks {
      PaneViewAdapter::Callbacks adapter;
      network::NetworkExplorerView::Callbacks network;
      std::function<void(network::NetworkExplorerView&)> syncExplorer;
      std::function<bool()> hasSurface;
      std::function<void()> requestLayout;
      std::function<void()> requestRedraw;
      std::function<std::uint32_t()> pointerSerial;
      std::function<TabViewState(const std::filesystem::path&)> directoryView;
      std::function<void(BrowserTab&, FileListHeaderController&)> persistView;
      std::function<void()> restoreSelection;
      std::function<void()> updateNavigation;
      std::function<void()> applyViewScale;
      std::function<void(std::string)> status;
      std::function<bool()> headerBlocked;
      std::function<bool()> paneFocusBlocked;
      std::function<bool()> renaming;
      std::function<void()> cancelRename;
      std::function<void(std::optional<ViewColumn>, float, float)> headerMenu;
      std::function<void(const std::vector<std::size_t>&, bool, bool)> rubberBand;
      std::function<bool()> restoringSelection;
      std::function<void(std::optional<std::size_t>)> selectionChanged;
      std::function<void(std::size_t, const std::filesystem::path&, const std::filesystem::path&)>
          selectColumnEntry;
    };
    WorkspaceController(
        TabManager& tabs,
        FileManagerSettings& settings,
        WaylandConnection& wayland,
        InputDispatcher& dispatcher,
        AnimationManager& animations,
        ThumbnailService& thumbnails,
        Callbacks callbacks
    );
    WorkspaceController(const WorkspaceController&) = delete;
    WorkspaceController& operator=(const WorkspaceController&) = delete;

    [[nodiscard]] VirtualGridView* activeGrid() const noexcept;
    [[nodiscard]] VirtualGridView* gridForPane(TabId id) const noexcept;
    [[nodiscard]] bool resizing() const noexcept { return m_activeSplitResize.has_value(); }
    [[nodiscard]] bool headerGestureActive() const;
    void cancelAllListHeaderGestures();
    void reloadColumnPreferences();
    void resetFolderColumns();
    void syncNetworkExplorerViews();
    void selectNetworkDevice(const std::string& id);
    void syncActiveNetworkMode();
    void resetActiveGridGeometry();
    void applyBoundView(TabId id);
    bool handlePanePointer(const PointerEvent& event, float x, float y, std::uint32_t modifiers);
    enum class PaneGridScope : std::uint8_t { Bound, Administrator };
    void notifyPaneGrids(PaneGridScope scope);
    void setPaneAdapterRenderers(Renderer* renderer);
    void buildSplitWorkspace(Flex& fileViewRow);
    void detachSplitWorkspace();
    void syncPaneBindings();
    void syncSplitLayout(Renderer& renderer);
    void updateSplitPaneHeaderStyles();
    void updateSplitPaneHover(TabId hoveredPaneId);
    [[nodiscard]] bool isPointOverSplitCloseButton(float x, float y) const;
    bool handleSplitPointer(const PointerEvent& event, float x, float y);
    [[nodiscard]] PaneHit paneAt(float x, float y) const;
    [[nodiscard]] FileListHeaderController& activeListHeader() noexcept;
    [[nodiscard]] const FileListHeaderController& activeListHeader() const noexcept;
    [[nodiscard]] BrowserTab* paneForSlot(std::size_t slotIndex) const noexcept;
    void splitActivePane(SplitDirection direction);
    void openLocationInSplit(const BrowserLocation& location, SplitDirection direction);
    void moveTabToActiveSplit(TabId sourceTabId, SplitDirection direction);
    void closeSplitPane(TabId paneId);
    void focusNextSplitPane();

  private:
    friend class ::FileManagerTestAccess;
    TabManager& m_tabs;
    FileManagerSettings& m_settings;
    WaylandConnection& m_wayland;
    InputDispatcher& m_dispatcher;
    AnimationManager& m_menuAnimations;
    Callbacks m_callbacks;
    struct PaneSlot {
      TabId paneId = kInvalidTabId;
      Flex* container = nullptr;
      Flex* activeBar = nullptr;
      Flex* adminBadge = nullptr;
      Glyph* adminShield = nullptr;
      Button* closeButton = nullptr;
      float closeButtonOpacity = 0.0F;
      bool closeButtonTargetVisible = false;
      AnimationManager::Id closeButtonAnimId = 0;
      std::unique_ptr<FileListHeaderController> listHeader;
      Node* listHeaderNode = nullptr;
      Node* listHeaderSeparator = nullptr;
      Flex* listingRow = nullptr;
      Node* horizontalScrollbar = nullptr;
      VirtualGridView* grid = nullptr;
      std::unique_ptr<PaneViewAdapter> adapter;
      std::unique_ptr<FolderColumns> folderColumns;
      network::NetworkExplorerView* networkExplorer = nullptr;
    };

    static void configureGrid(PaneSlot& slot);
    struct SplitDividerSlot {
      SplitNode* node = nullptr;
      InputArea* area = nullptr;
      Box* line = nullptr;
      LayoutRect bounds{};
    };

    struct ActiveSplitResize {
      std::size_t dividerIndex = 0;
      SplitNode* node = nullptr;
      LayoutRect bounds{};
    };

    struct SplitDividerClick {
      std::size_t dividerIndex = 0;
      std::uint32_t timeMs = 0;
      float x = 0.0F;
      float y = 0.0F;
    };

    [[nodiscard]] FileListHeaderController::Callbacks
    makeListHeaderCallbacks(std::size_t slotIndex);
    [[nodiscard]] std::unique_ptr<FileListHeaderController>
    makeListHeaderController(std::size_t slotIndex);
    void syncPaneNetworkMode(std::size_t slotIndex);
    void setPaneCloseButtonVisible(std::size_t slotIndex, bool show, bool animate);
    void applyPaneViewState(std::size_t slotIndex);
    [[nodiscard]] std::size_t activePaneSlotIndex() const noexcept;
    [[nodiscard]] std::optional<std::size_t> slotIndexFor(TabId id) const noexcept;
    [[nodiscard]] const PaneSlot* findPaneSlot(TabId paneId) const noexcept;
    Flex* m_splitContainer = nullptr;
    std::array<PaneSlot, kMaxPanesPerTab> m_paneSlots{};
    std::array<SplitDividerSlot, kMaxPanesPerTab - 1> m_splitDividers{};
    std::optional<ActiveSplitResize> m_activeSplitResize;
    std::optional<SplitDividerClick> m_lastSplitDividerClick;
    TabId m_hoveredSplitPaneId = kInvalidTabId;
  };
} // namespace filemanager

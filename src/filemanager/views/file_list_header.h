#pragma once

#include "core/files/directory_scanner.h"
#include "filemanager/views/view_columns.h"
#include "filemanager/workspace/tab_presentation.h"
#include "wayland/wayland_seat.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

class Button;
class FileManagerTestAccess;
class Flex;
class InputDispatcher;
class Renderer;
class Separator;
class Scrollbar;
class VirtualGridView;
class WaylandConnection;

namespace filemanager {
  inline constexpr float kFileListHeaderHeight = 36.0F;

  std::unique_ptr<Separator> makeColumnMarker(ColorSpec color);

  class FileManagerSettings;

  class FileListHeaderController {
  public:
    struct Callbacks {
      std::function<void()> onViewStateChanged;
      std::function<void()> onResizePreviewChanged;
      std::function<void()> onSortChanged;
      std::function<void()> onViewModeOrScaleChanged;
      std::function<void()> onRequestLayout;
      std::function<void()> onRequestRedraw;
      std::function<void(std::string)> onStatus;
      std::function<bool()> canHandlePointer;
      std::function<bool()> canAdjustScale;
      std::function<std::uint32_t()> pointerSerial;
      std::function<float(Renderer&, ViewColumn)> measureColumn;
      std::function<void(std::optional<ViewColumn>, float, float)> openHeaderMenu;
    };

    FileListHeaderController(
        FileManagerSettings& settings,
        WaylandConnection& wayland,
        InputDispatcher& dispatcher,
        Callbacks callbacks
    );

    void loadInitialState();
    [[nodiscard]] std::unique_ptr<Flex> buildHeader();
    [[nodiscard]] std::unique_ptr<Flex> buildHorizontalScrollbar();
    void attachGrid(VirtualGridView* grid);
    void detachUi();

    void setSortField(FileDialogSortField field);
    void toggleSortOrder();
    void syncSortControls();
    void setViewMode(BrowseViewMode mode);
    void adjustViewScale(float value);
    void ensureViewScaleLoaded();
    void reloadColumnPreferences();
    void applyTabViewState(const TabViewState& state, bool search = false);

    void updateColumnHeaders();
    void persistColumnLayout();
    bool applyColumnWidths();
    void arrangeAfterWidthChange(Renderer& renderer);
    void positionColumnMarkers();
    void layoutVisibleMarkers(Renderer& renderer);
    void cancelGesture();
    void requestFit(std::optional<ViewColumn> column);
    void applyPendingFit(Renderer& renderer);
    [[nodiscard]] std::optional<ViewColumn> columnAt(float x) const;
    [[nodiscard]] float scrollOffset() const { return m_scrollOffset; }
    [[nodiscard]] float contentWidth() const;
    [[nodiscard]] float sidePadding() const { return m_sidePadding; }
    [[nodiscard]] const ViewColumns& preferredColumns() const { return m_preferredColumns; }
    [[nodiscard]] ViewColumns previewColumnWidths() const;
    void setDirectoryScales(float list, float grid);
    [[nodiscard]] float columnTextInset(ViewColumn column) const;
    bool scrollHorizontally(float delta);
    void revealColumn(ViewColumn column);
    [[nodiscard]] bool headerAt(float x, float y) const;
    bool handlePointer(const PointerEvent& event, float x, float y);

    [[nodiscard]] bool gridMode() const noexcept { return m_mode == BrowseViewMode::Grid; }
    [[nodiscard]] bool columnMode() const noexcept { return m_mode == BrowseViewMode::Column; }
    [[nodiscard]] BrowseViewMode mode() const noexcept { return m_mode; }
    [[nodiscard]] float viewScale() const noexcept { return m_viewScale; }
    [[nodiscard]] FileDialogSortField sortField() const noexcept { return m_sortField; }
    [[nodiscard]] FileDialogSortOrder sortOrder() const noexcept { return m_sortOrder; }
    [[nodiscard]] const ViewColumns& listColumns() const noexcept { return m_listColumns; }
    [[nodiscard]] const std::vector<ViewColumn>& visibleColumns() const noexcept {
      return m_visibleColumns;
    }
    [[nodiscard]] bool searchView() const noexcept { return m_searchView; }
    [[nodiscard]] std::string_view columnLabel(ViewColumn column) const;
    [[nodiscard]] FileDialogSortField columnSortField(ViewColumn column) const;
    [[nodiscard]] ViewColumnLayout& columnLayout() noexcept { return m_columnLayout; }
    [[nodiscard]] const ViewColumnLayout& columnLayout() const noexcept { return m_columnLayout; }
    [[nodiscard]] bool gestureActive() const noexcept {
      return m_resizingColumn.has_value() || m_columnDrag.has_value();
    }

  private:
    friend class ::FileManagerTestAccess;

    struct ColumnDrag {
      ViewColumn column;
      float x;
      float y;
      std::optional<std::size_t> destination;
    };

    void saveWidths();
    [[nodiscard]] float availableWidth() const;
    [[nodiscard]] float stripOrigin() const;
    void setScrollOffset(float offset);
    struct DividerClick {
      ViewColumn column;
      std::uint32_t time;
      float x;
    };

    FileManagerSettings& m_settings;
    WaylandConnection& m_wayland;
    InputDispatcher& m_dispatcher;
    Callbacks m_callbacks;

    Flex* m_header = nullptr;
    Flex* m_viewport = nullptr;
    Flex* m_strip = nullptr;
    Flex* m_horizontalTrack = nullptr;
    Scrollbar* m_horizontalScrollbar = nullptr;
    VirtualGridView* m_grid = nullptr;
    std::array<Button*, kViewColumns.size()> m_headers{};
    std::array<Separator*, kViewColumns.size()> m_markers{};
    Separator* m_dropMarker = nullptr;

    std::optional<ViewColumn> m_resizingColumn;
    std::optional<ViewColumn> m_hoverBoundary;
    std::optional<DividerClick> m_dividerClick;
    std::optional<DividerClick> m_dividerPress;
    std::vector<ViewColumn> m_pendingFit;
    float m_scrollOffset = 0.0F;
    std::array<float, 2> m_savedViewOffsets{};
    float m_dragX = 0.0F;
    ViewColumns m_columnStart;
    ViewColumns m_listColumns;
    ViewColumns m_preferredColumns;
    bool m_searchView = false;
    ViewColumnLayout m_columnLayout;
    std::vector<ViewColumn> m_visibleColumns;
    float m_leftGutter = -1.0F;
    float m_viewportWidth = 0.0F;
    std::optional<ColumnDrag> m_columnDrag;

    FileDialogSortField m_sortField = FileDialogSortField::Name;
    FileDialogSortOrder m_sortOrder = FileDialogSortOrder::Ascending;
    BrowseViewMode m_mode = BrowseViewMode::List;
    float m_viewScale = 1.0F;
    float m_directoryListScale = 1.0F;
    float m_directoryGridScale = 1.0F;
    float m_sidePadding = Style::spaceSm;
    bool m_viewScaleLoaded = false;
  };

} // namespace filemanager

#pragma once

#include "core/files/directory_scanner.h"
#include "filemanager/views/view_columns.h"
#include "filemanager/workspace/tab_presentation.h"
#include "ui/views/table_header.h"
#include "wayland/wayland_seat.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class FileManagerTestAccess;
class Flex;
class InputDispatcher;
class Renderer;
class Separator;
class VirtualGridView;
class WaylandConnection;

namespace filemanager {
  inline constexpr float kFileListHeaderHeight = ui::kTableHeaderHeight;

  using ui::makeColumnMarker;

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
    bool syncLayout(Renderer& renderer, const std::function<void()>& onRelayout = {});
    void cancelGesture();
    void requestFit(std::optional<ViewColumn> column);
    void applyPendingFit(Renderer& renderer);
    [[nodiscard]] std::optional<ViewColumn> columnAt(float x) const;
    [[nodiscard]] float scrollOffset() const { return m_tableHeader.scrollOffset(); }
    [[nodiscard]] float contentWidth() const { return m_tableHeader.contentWidth(); }
    [[nodiscard]] float viewportWidth() const noexcept { return m_tableHeader.viewportWidth(); }
    [[nodiscard]] float sidePadding() const { return m_sidePadding; }
    [[nodiscard]] const ViewColumns& preferredColumns() const { return m_preferredColumns; }
    [[nodiscard]] ViewColumns previewColumnWidths() const;
    void setDirectoryScales(float list, float grid);
    [[nodiscard]] float columnTextInset(ViewColumn column) const;
    bool scrollHorizontally(float delta);
    void revealColumn(ViewColumn column);
    [[nodiscard]] bool headerAt(float x, float y) const;
    bool handlePointer(const PointerEvent& event, float x, float y, std::uint32_t modifiers = 0);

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
    [[nodiscard]] bool gestureActive() const noexcept { return m_tableHeader.gestureActive(); }

  private:
    friend class ::FileManagerTestAccess;

    void saveWidths();
    void syncTableHeaderColumns();
    void syncDisplayWidthsFromTable();
    [[nodiscard]] std::vector<ui::TableColumnSpec> buildColumnSpecs() const;
    [[nodiscard]] ui::TableColumnLayout buildTableLayout() const;
    [[nodiscard]] std::unordered_map<ui::TableColumnId, float> buildPreferredWidthsMap() const;

    FileManagerSettings& m_settings;
    WaylandConnection& m_wayland;
    InputDispatcher& m_dispatcher;
    Callbacks m_callbacks;

    ui::TableHeader m_tableHeader;
    VirtualGridView* m_grid = nullptr;
    Renderer* m_activeRenderer = nullptr;

    std::array<float, 2> m_savedViewOffsets{};
    ViewColumns m_listColumns;
    ViewColumns m_preferredColumns;
    bool m_searchView = false;
    ViewColumnLayout m_columnLayout;
    std::vector<ViewColumn> m_visibleColumns;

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

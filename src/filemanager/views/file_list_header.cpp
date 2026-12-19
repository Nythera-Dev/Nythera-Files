#include "filemanager/views/file_list_header.h"

#include "filemanager/config/file_manager_settings.h"
#include "filemanager/views/file_list_columns.h"
#include "filemanager/views/file_view_zoom.h"
#include "render/core/renderer.h"
#include "render/scene/input_area.h"
#include "render/scene/input_dispatcher.h"
#include "ui/controls/flex.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/dialogs/file_entry_row.h"
#include "ui/style.h"
#include "wayland/wayland_connection.h"

#include <algorithm>

namespace filemanager {

  FileListHeaderController::FileListHeaderController(
      FileManagerSettings& settings,
      WaylandConnection& wayland,
      InputDispatcher& dispatcher,
      Callbacks callbacks
  )
      : m_settings(settings),
        m_wayland(wayland),
        m_dispatcher(dispatcher),
        m_callbacks(std::move(callbacks)),
        m_tableHeader(
            ui::TableHeader::Callbacks{
                .onSortRequested =
                    [this](ui::TableColumnId id) {
                      setSortField(columnSortField(static_cast<ViewColumn>(id)));
                    },
                .onPreferredWidthsChanged =
                    [this](const std::unordered_map<ui::TableColumnId, float>& widths) {
                      for (auto column : kViewColumns) {
                        const auto it =
                            widths.find(static_cast<ui::TableColumnId>(viewColumnIndex(column)));
                        if (it != widths.end())
                          m_preferredColumns[column] = it->second;
                      }
                      saveWidths();
                    },
                .onDisplayWidthsChanged =
                    [this](const std::unordered_map<ui::TableColumnId, float>&) {
                      const bool wasResizing = m_tableHeader.resizing();
                      const auto before = m_listColumns;
                      syncDisplayWidthsFromTable();
                      if (wasResizing
                          && m_callbacks.onResizePreviewChanged
                          && !sameViewField(before, m_listColumns)) {
                        m_callbacks.onResizePreviewChanged();
                      }
                      if (m_grid)
                        m_grid->notifyDataChanged();
                    },
                .onLayoutChanged =
                    [this](const ui::TableColumnLayout& layout) {
                      for (std::size_t i = 0;
                           i < layout.order.size() && i < m_columnLayout.order.size();
                           ++i) {
                        m_columnLayout.order[i] = static_cast<ViewColumn>(layout.order[i]);
                      }
                      m_columnLayout.visible.fill(false);
                      for (ui::TableColumnId id : layout.visible) {
                        if (id < m_columnLayout.visible.size())
                          m_columnLayout.visible[id] = true;
                      }
                      m_visibleColumns = m_columnLayout.displayed();
                      applyColumnWidths();
                      if (m_grid)
                        m_grid->notifyDataChanged();
                      persistColumnLayout();
                      if (m_callbacks.onRequestLayout)
                        m_callbacks.onRequestLayout();
                    },
                .onHeaderContextMenu =
                    [this](std::optional<ui::TableColumnId> col, float sceneX, float sceneY) {
                      if (m_callbacks.openHeaderMenu) {
                        m_callbacks.openHeaderMenu(
                            col ? std::optional<ViewColumn>(static_cast<ViewColumn>(*col))
                                : std::nullopt,
                            sceneX,
                            sceneY
                        );
                      }
                    },
                .onMeasureColumn =
                    [this](Renderer& renderer, ui::TableColumnId id) {
                      return m_callbacks.measureColumn
                          ? m_callbacks.measureColumn(renderer, static_cast<ViewColumn>(id))
                          : 0.0F;
                    },
                .onViewportScrollChanged =
                    [this](float width, float scrollOffset) {
                      if (m_grid && m_activeRenderer) {
                        m_grid->visitVisibleTiles([&](Node& tile, std::size_t) {
                          if (auto* row = dynamic_cast<FileEntryRow*>(&tile))
                            row->setColumnViewport(*m_activeRenderer, width, scrollOffset);
                        });
                      }
                    },
                .onRequestLayout =
                    [this] {
                      if (m_callbacks.onRequestLayout)
                        m_callbacks.onRequestLayout();
                    },
                .onRequestRedraw =
                    [this] {
                      if (m_callbacks.onRequestRedraw)
                        m_callbacks.onRequestRedraw();
                    },
                .canHandlePointer =
                    [this] {
                      return !m_callbacks.canHandlePointer || m_callbacks.canHandlePointer();
                    },
                .onSetCursorShape =
                    [this](std::uint32_t shape) {
                      if (m_callbacks.pointerSerial) {
                        if (const auto serial = m_callbacks.pointerSerial(); serial != 0U)
                          m_wayland.setCursorShape(serial, shape);
                      }
                    },
                .onCancelPointerCapture = [this] { m_dispatcher.cancelPointerCapture(); },
                .onPointerLeave = [this] { m_dispatcher.pointerLeave(); },
                .containsBodyPoint =
                    [this](float x, float y) {
                      return m_grid != nullptr && m_grid->containsScenePoint(x, y);
                    },
            }
        ) {}

  std::vector<ui::TableColumnSpec> FileListHeaderController::buildColumnSpecs() const {
    std::vector<ui::TableColumnSpec> specs;
    specs.reserve(kViewColumns.size());
    for (auto column : kViewColumns) {
      specs.push_back(
          ui::TableColumnSpec{
              .id = static_cast<ui::TableColumnId>(viewColumnIndex(column)),
              .label = std::string(columnLabel(column)),
              .minWidth = listColumnWidth(column, 0.0F),
              .defaultWidth = m_preferredColumns[column],
              .flexWeight = 0.0F,
              .autoFill = (column == ViewColumn::Name),
              .sortable = true,
              .resizable = true,
              .reorderable = true,
              .textInset = columnTextInset(column),
          }
      );
    }
    return specs;
  }

  ui::TableColumnLayout FileListHeaderController::buildTableLayout() const {
    ui::TableColumnLayout layout;
    layout.order.reserve(m_columnLayout.order.size());
    for (auto column : m_columnLayout.order)
      layout.order.push_back(static_cast<ui::TableColumnId>(viewColumnIndex(column)));
    const auto displayed = m_mode != BrowseViewMode::List
        ? std::vector<ViewColumn>(kDefaultViewColumns.begin(), kDefaultViewColumns.end())
        : m_columnLayout.displayed();
    layout.visible.reserve(displayed.size());
    for (auto column : displayed)
      layout.visible.push_back(static_cast<ui::TableColumnId>(viewColumnIndex(column)));
    return layout;
  }

  std::unordered_map<ui::TableColumnId, float>
  FileListHeaderController::buildPreferredWidthsMap() const {
    std::unordered_map<ui::TableColumnId, float> map;
    map.reserve(kViewColumns.size());
    for (auto column : kViewColumns) {
      map.emplace(
          static_cast<ui::TableColumnId>(viewColumnIndex(column)),
          m_preferredColumns[column]
      );
    }
    return map;
  }

  void FileListHeaderController::syncDisplayWidthsFromTable() {
    const auto& display = m_tableHeader.displayWidths();
    for (auto column : kViewColumns) {
      if (const auto it = display.find(static_cast<ui::TableColumnId>(viewColumnIndex(column)));
          it != display.end()) {
        m_listColumns[column] = it->second;
      }
    }
  }

  void FileListHeaderController::syncTableHeaderColumns() {
    m_visibleColumns = m_mode != BrowseViewMode::List
        ? std::vector<ViewColumn>(kDefaultViewColumns.begin(), kDefaultViewColumns.end())
        : m_columnLayout.displayed();
    m_tableHeader.setSidePadding(m_sidePadding);
    m_tableHeader.setGap(Style::spaceSm);
    m_tableHeader.setColumns(buildColumnSpecs(), buildTableLayout(), buildPreferredWidthsMap());
    syncDisplayWidthsFromTable();
  }

  void FileListHeaderController::loadInitialState() {
    const auto viewSettings = m_settings.loadDirectoryView();
    m_mode = viewSettings.mode();
    m_sortField = viewSettings.sortField;
    m_sortOrder = viewSettings.sortOrder;
    m_settings.loadListColumnWidths(m_preferredColumns, m_searchView);
    m_settings.loadListColumnLayout(m_columnLayout, m_searchView);
    m_listColumns = m_preferredColumns;
    syncTableHeaderColumns();
    syncSortControls();
  }

  std::unique_ptr<Flex> FileListHeaderController::buildHeader() {
    m_tableHeader.setVisible(m_mode == BrowseViewMode::List);
    auto header = m_tableHeader.buildHeader();
    syncTableHeaderColumns();
    syncSortControls();
    return header;
  }

  std::unique_ptr<Flex> FileListHeaderController::buildHorizontalScrollbar() {
    return m_tableHeader.buildHorizontalScrollbar();
  }

  void FileListHeaderController::attachGrid(VirtualGridView* grid) { m_grid = grid; }

  void FileListHeaderController::detachUi() {
    m_tableHeader.detachUi();
    m_grid = nullptr;
    m_activeRenderer = nullptr;
  }

  void FileListHeaderController::ensureViewScaleLoaded() {
    if (!m_viewScaleLoaded) {
      m_viewScaleLoaded = true;
      m_viewScale = m_settings.loadViewScale(m_viewScale);
    }
  }

  void FileListHeaderController::reloadColumnPreferences() {
    m_preferredColumns = ViewColumns{};
    m_columnLayout = m_searchView ? kDefaultSearchViewColumnLayout : ViewColumnLayout{};
    m_settings.loadListColumnWidths(m_preferredColumns, m_searchView);
    m_settings.loadListColumnLayout(m_columnLayout, m_searchView);
    m_listColumns = m_preferredColumns;
    m_tableHeader.setScrollOffset(0.0F);
    updateColumnHeaders();
  }

  void FileListHeaderController::applyTabViewState(const TabViewState& state, bool search) {
    cancelGesture();
    m_mode = state.mode();
    m_sortField = state.sortField;
    m_sortOrder = state.sortOrder;
    m_viewScale = state.scale();
    m_viewScaleLoaded = true;
    const bool switched = m_searchView != search;
    if (switched) {
      m_savedViewOffsets[static_cast<std::size_t>(m_searchView)] = m_tableHeader.scrollOffset();
      m_searchView = search;
    }
    setDirectoryScales(state.viewScale, state.gridScale);
    if (!sameViewField(m_columnLayout, state.columns)
        || !sameViewField(m_preferredColumns, state.widths)) {
      m_columnLayout = state.columns;
      m_preferredColumns = state.widths;
      m_tableHeader.setScrollOffset(0.0F);
    }
    m_sidePadding = state.sidePadding;
    m_tableHeader.setSidePadding(m_sidePadding);
    if (switched) {
      if (search)
        reloadColumnPreferences();
      m_tableHeader.setScrollOffset(m_savedViewOffsets[static_cast<std::size_t>(search)]);
    }
    updateColumnHeaders();
    syncSortControls();
  }

  void FileListHeaderController::setSortField(FileDialogSortField field) {
    if (m_sortField == field) {
      toggleSortOrder();
      return;
    }
    m_sortField = field;
    if (m_callbacks.onViewStateChanged)
      m_callbacks.onViewStateChanged();
    if (m_callbacks.onSortChanged)
      m_callbacks.onSortChanged();
    syncSortControls();
  }

  void FileListHeaderController::toggleSortOrder() {
    m_sortOrder = m_sortOrder == FileDialogSortOrder::Ascending ? FileDialogSortOrder::Descending
                                                                : FileDialogSortOrder::Ascending;
    if (m_callbacks.onViewStateChanged)
      m_callbacks.onViewStateChanged();
    if (m_callbacks.onSortChanged)
      m_callbacks.onSortChanged();
    syncSortControls();
  }

  std::string_view FileListHeaderController::columnLabel(ViewColumn column) const {
    return (m_searchView ? kSearchViewColumnLabels : kViewColumnLabels)[viewColumnIndex(column)];
  }

  FileDialogSortField FileListHeaderController::columnSortField(ViewColumn column) const {
    return m_searchView && column == kSearchViewLocationSlot ? FileDialogSortField::Location
                                                             : viewSortField(column);
  }

  void FileListHeaderController::syncSortControls() {
    std::optional<ui::TableColumnId> active;
    for (auto column : kViewColumns) {
      if (m_sortField == columnSortField(column)) {
        active = static_cast<ui::TableColumnId>(viewColumnIndex(column));
        break;
      }
    }
    m_tableHeader.setSort(
        active,
        m_sortOrder == FileDialogSortOrder::Ascending ? ui::TableSortOrder::Ascending
                                                      : ui::TableSortOrder::Descending
    );
  }

  void FileListHeaderController::setDirectoryScales(float list, float grid) {
    m_directoryListScale = list;
    m_directoryGridScale = grid;
  }

  void FileListHeaderController::setViewMode(BrowseViewMode mode) {
    if (m_mode == mode)
      return;
    cancelGesture();
    m_mode = mode;
    m_viewScale = gridMode() ? m_directoryGridScale : m_directoryListScale;
    if (m_callbacks.onViewStateChanged)
      m_callbacks.onViewStateChanged();
    updateColumnHeaders();
    if (m_callbacks.onViewModeOrScaleChanged)
      m_callbacks.onViewModeOrScaleChanged();
  }

  void FileListHeaderController::adjustViewScale(float value) {
    if (!m_grid || gestureActive() || (m_callbacks.canAdjustScale && !m_callbacks.canAdjustScale()))
      return;
    const float scale = view_zoom::clamp(value);
    if (scale == m_viewScale)
      return;
    m_viewScale = scale;
    if (gridMode()) {
      m_directoryGridScale = scale;
    } else {
      m_directoryListScale = scale;
    }
    if (m_callbacks.onViewStateChanged)
      m_callbacks.onViewStateChanged();
    if (m_callbacks.onViewModeOrScaleChanged)
      m_callbacks.onViewModeOrScaleChanged();
  }

  void FileListHeaderController::updateColumnHeaders() {
    const bool showHeader = m_mode == BrowseViewMode::List;
    m_tableHeader.setVisible(showHeader);
    if (!showHeader) {
      if (auto* track = m_tableHeader.horizontalTrack()) {
        track->setVisible(false);
        track->setParticipatesInLayout(false);
      }
    }
    syncTableHeaderColumns();
    syncSortControls();
    if (!m_tableHeader.headerNode())
      return;
    if (showHeader) {
      applyColumnWidths();
      if (m_grid)
        m_grid->notifyDataChanged();
    }
    if (m_callbacks.onRequestLayout)
      m_callbacks.onRequestLayout();
  }

  void FileListHeaderController::persistColumnLayout() {
    if (m_searchView) {
      if (!m_settings.saveListColumnLayout(m_columnLayout, true) && m_callbacks.onStatus)
        m_callbacks.onStatus("Unable to save file column layout");
    } else if (m_callbacks.onViewStateChanged) {
      m_callbacks.onViewStateChanged();
    }
  }

  float FileListHeaderController::columnTextInset(ViewColumn column) const {
    if (column == ViewColumn::Name)
      return view_zoom::metrics(m_viewScale).listIcon + Style::spaceSm;
    if (m_visibleColumns.empty())
      return fileColumnTextInset(false, Style::spaceSm);
    return fileColumnTextInset(column == m_visibleColumns.back(), Style::spaceSm);
  }

  std::optional<ViewColumn> FileListHeaderController::columnAt(float x) const {
    const auto id = m_tableHeader.columnAt(x);
    if (!id || *id >= kViewColumns.size())
      return std::nullopt;
    return static_cast<ViewColumn>(*id);
  }

  bool FileListHeaderController::scrollHorizontally(float delta) {
    return m_tableHeader.scrollHorizontally(delta);
  }

  bool FileListHeaderController::headerAt(float x, float y) const {
    return m_tableHeader.headerAt(x, y);
  }

  void FileListHeaderController::revealColumn(ViewColumn column) {
    m_tableHeader.revealColumn(static_cast<ui::TableColumnId>(viewColumnIndex(column)));
  }

  bool FileListHeaderController::applyColumnWidths() {
    auto* headerNode = m_tableHeader.headerNode();
    if (!headerNode || m_mode != BrowseViewMode::List || m_visibleColumns.empty())
      return false;
    float leftGutter = 0.0F;
    float viewportWidth = headerNode->width();
    if (m_grid && m_grid->focusArea()->width() > 0.0F) {
      float headerX = 0.0F, headerY = 0.0F, rowX = 0.0F, rowY = 0.0F;
      Node::absolutePosition(headerNode, headerX, headerY);
      Node::absolutePosition(m_grid->focusArea(), rowX, rowY);
      leftGutter = std::max(0.0F, rowX - headerX);
      viewportWidth = m_grid->focusArea()->width();
    }
    for (auto column : m_visibleColumns) {
      m_tableHeader.setColumnTextInset(
          static_cast<ui::TableColumnId>(viewColumnIndex(column)),
          columnTextInset(column)
      );
    }
    const bool changed = m_tableHeader.applyColumnWidths(viewportWidth, leftGutter);
    syncDisplayWidthsFromTable();
    return changed;
  }

  void FileListHeaderController::arrangeAfterWidthChange(Renderer& renderer) {
    if (!m_tableHeader.headerNode() || m_mode != BrowseViewMode::List)
      return;
    m_activeRenderer = &renderer;
    m_tableHeader.arrangeAfterWidthChange(renderer);
    m_activeRenderer = nullptr;
  }

  void FileListHeaderController::positionColumnMarkers() { m_tableHeader.positionColumnMarkers(); }

  ViewColumns FileListHeaderController::previewColumnWidths() const {
    auto widths = m_preferredColumns;
    const auto preview = m_tableHeader.previewWidths();
    for (auto column : kViewColumns) {
      if (const auto it = preview.find(static_cast<ui::TableColumnId>(viewColumnIndex(column)));
          it != preview.end()) {
        widths[column] = it->second;
      }
    }
    return widths;
  }

  void FileListHeaderController::saveWidths() {
    if (m_searchView) {
      if (!m_settings.saveListColumnWidths(m_preferredColumns, true) && m_callbacks.onStatus)
        m_callbacks.onStatus("Unable to save file column widths");
    } else if (m_callbacks.onViewStateChanged) {
      m_callbacks.onViewStateChanged();
    }
  }

  void FileListHeaderController::requestFit(std::optional<ViewColumn> column) {
    m_tableHeader.requestFit(
        column ? std::optional<ui::TableColumnId>(viewColumnIndex(*column)) : std::nullopt
    );
  }

  void FileListHeaderController::applyPendingFit(Renderer& renderer) {
    m_tableHeader.applyPendingFit(renderer);
  }

  void FileListHeaderController::layoutVisibleMarkers(Renderer& renderer) {
    m_tableHeader.layoutVisibleMarkers(renderer);
  }

  bool FileListHeaderController::syncLayout(
      Renderer& renderer,
      const std::function<void()>& onRelayout
  ) {
    auto* headerNode = m_tableHeader.headerNode();
    if (!headerNode || m_mode != BrowseViewMode::List || m_visibleColumns.empty())
      return false;
    float leftGutter = 0.0F;
    float viewportWidth = headerNode->width();
    if (m_grid && m_grid->focusArea()->width() > 0.0F) {
      float headerX = 0.0F, headerY = 0.0F, rowX = 0.0F, rowY = 0.0F;
      Node::absolutePosition(headerNode, headerX, headerY);
      Node::absolutePosition(m_grid->focusArea(), rowX, rowY);
      leftGutter = std::max(0.0F, rowX - headerX);
      viewportWidth = m_grid->focusArea()->width();
    }
    for (auto column : m_visibleColumns) {
      m_tableHeader.setColumnTextInset(
          static_cast<ui::TableColumnId>(viewColumnIndex(column)),
          columnTextInset(column)
      );
    }
    m_activeRenderer = &renderer;
    const bool changed = m_tableHeader.syncLayout(renderer, viewportWidth, leftGutter, onRelayout);
    m_activeRenderer = nullptr;
    syncDisplayWidthsFromTable();
    return changed;
  }

  void FileListHeaderController::cancelGesture() {
    const bool wasResizing = m_tableHeader.resizing();
    m_tableHeader.cancelGesture();
    syncDisplayWidthsFromTable();
    if (wasResizing && m_callbacks.onResizePreviewChanged)
      m_callbacks.onResizePreviewChanged();
  }

  bool FileListHeaderController::handlePointer(
      const PointerEvent& event,
      float x,
      float y,
      std::uint32_t modifiers
  ) {
    return m_tableHeader.handlePointer(event, x, y, modifiers);
  }

} // namespace filemanager

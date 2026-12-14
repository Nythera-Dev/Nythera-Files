#include "filemanager/workspace/workspace_controller.h"

#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/network/network_explorer_view.h"
#include "filemanager/views/file_list_columns.h"
#include "filemanager/views/file_view_zoom.h"
#include "filemanager/window/files_window_chrome.h"
#include "ui/builders.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/glyph.h"
#include "ui/controls/label.h"
#include "ui/controls/separator.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <cmath>
#include <linux/input-event-codes.h>
#include <utility>
#include <wayland-client-protocol.h>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace {

  constexpr float kSplitDividerGap = 6.0F;
  constexpr float kSplitDividerHitThickness = 8.0F;
  constexpr float kSplitDividerLineThickness = 1.0F;
  constexpr float kMinSplitPaneWidth = 180.0F;
  constexpr float kMinSplitPaneHeight = 140.0F;
  constexpr std::uint32_t kSplitDividerDoubleClickMs = 400;
  constexpr float kPaneOverlaySize = 22.0F;
  constexpr float kPaneOverlayGap = 4.0F;
  constexpr float kPaneOverlayRightInset = 14.0F;
  constexpr float kPaneOverlayTopInset = 6.0F;
  constexpr float kPaneCloseFadeMs = 140.0F;

  auto makePaneCloseButtonPalette() {
    auto palette = Button::defaultPalette(ButtonVariant::Ghost);
    palette.normal = {
        .bg = colorSpecFromRole(ColorRole::SurfaceContainerHigh, 0.85F),
        .border = colorSpecFromRole(ColorRole::Primary, 0.50F),
        .label = colorSpecFromRole(ColorRole::Primary),
    };
    palette.hover = {
        .bg = colorSpecFromRole(ColorRole::PrimaryContainer, 0.94F),
        .border = colorSpecFromRole(ColorRole::Primary, 0.85F),
        .label = colorSpecFromRole(ColorRole::OnPrimaryContainer),
    };
    palette.pressed = {
        .bg = colorSpecFromRole(ColorRole::Primary),
        .border = colorSpecFromRole(ColorRole::Primary),
        .label = colorSpecFromRole(ColorRole::OnPrimary),
    };
    return palette;
  }

} // namespace

using filemanager::WorkspaceController;

WorkspaceController::WorkspaceController(
    TabManager& tabs,
    FileManagerSettings& settings,
    WaylandConnection& wayland,
    InputDispatcher& dispatcher,
    AnimationManager& animations,
    ThumbnailService& thumbnails,
    Callbacks callbacks
)
    : m_tabs(tabs),
      m_settings(settings),
      m_wayland(wayland),
      m_dispatcher(dispatcher),
      m_menuAnimations(animations),
      m_callbacks(std::move(callbacks)) {
  for (std::size_t i = 0; i < m_paneSlots.size(); ++i) {
    auto& slot = m_paneSlots[i];
    slot.listHeader = makeListHeaderController(i);
    slot.adapter = std::make_unique<PaneViewAdapter>(
        m_tabs,
        m_settings,
        thumbnails,
        *slot.listHeader,
        slot.grid,
        [this, i] { return paneForSlot(i); },
        m_callbacks.adapter
    );
  }
}

void WorkspaceController::setPaneAdapterRenderers(Renderer* renderer) {
  for (auto& slot : m_paneSlots)
    slot.adapter->setRenderer(renderer);
}

VirtualGridView* WorkspaceController::activeGrid() const noexcept {
  return m_paneSlots[activePaneSlotIndex()].grid;
}

VirtualGridView* WorkspaceController::gridForPane(TabId id) const noexcept {
  if (id == kInvalidTabId)
    return nullptr;
  if (const auto* slot = findPaneSlot(id))
    return slot->grid;
  return id == m_tabs.activeTabId() ? activeGrid() : nullptr;
}

bool WorkspaceController::headerGestureActive() const {
  return std::ranges::any_of(m_paneSlots, [](const PaneSlot& slot) {
    return slot.listHeader->gestureActive();
  });
}

void WorkspaceController::cancelAllListHeaderGestures() {
  for (auto& slot : m_paneSlots)
    slot.listHeader->cancelGesture();
}

void WorkspaceController::reloadColumnPreferences() {
  for (auto& slot : m_paneSlots)
    slot.listHeader->reloadColumnPreferences();
}

void WorkspaceController::resetFolderColumns() {
  for (auto& slot : m_paneSlots)
    slot.folderColumns.reset();
}

void WorkspaceController::syncNetworkExplorerViews() {
  for (auto& slot : m_paneSlots) {
    if (!slot.networkExplorer)
      continue;
    const auto* pane = m_tabs.findTab(slot.paneId);
    if (pane && pane->session.browsingNetwork())
      m_callbacks.syncExplorer(*slot.networkExplorer);
  }
}

void WorkspaceController::selectNetworkDevice(const std::string& id) {
  for (const auto& slot : m_paneSlots) {
    if (!slot.networkExplorer)
      continue;
    const auto* pane = m_tabs.findTab(slot.paneId);
    if (pane && pane->session.browsingNetwork())
      slot.networkExplorer->setSelectedDeviceId(id);
  }
}

void WorkspaceController::syncActiveNetworkMode() { syncPaneNetworkMode(activePaneSlotIndex()); }

void WorkspaceController::resetActiveGridGeometry() {
  auto& slot = m_paneSlots[activePaneSlotIndex()];
  if (!slot.grid)
    return;
  slot.grid->setAdapter(nullptr);
  slot.grid->setAdapter(slot.adapter.get());
  configureGrid(slot);
}

void WorkspaceController::configureGrid(PaneSlot& slot) {
  const auto metrics = filemanager::view_zoom::metrics(slot.listHeader->viewScale());
  slot.grid->setColumns(slot.listHeader->gridMode() ? 0 : 1);
  slot.grid->setMinCellWidth(metrics.gridCellWidth);
  slot.grid->setCellHeight(
      slot.listHeader->gridMode() ? metrics.gridHeight(slot.listHeader->searchView())
                                  : metrics.listRowHeight
  );
  slot.grid->setRowGap(slot.listHeader->gridMode() ? 3.0F : 1.0F);
}

void WorkspaceController::applyBoundView(TabId id) {
  if (const auto index = slotIndexFor(id))
    applyPaneViewState(*index);
}

bool WorkspaceController::handlePanePointer(
    const PointerEvent& event,
    float x,
    float y,
    std::uint32_t modifiers
) {
  for (const auto& slot : m_paneSlots) {
    auto* explorer = slot.networkExplorer;
    if (!explorer || !explorer->visible() || !slot.container || !slot.container->visible())
      continue;
    const bool overDivider = explorer->overListDivider(x, y);
    if (explorer->handlePointer(event, (modifiers & KeyMod::Ctrl) != 0, m_dispatcher)) {
      if (overDivider && m_callbacks.pointerSerial())
        m_wayland.setCursorShape(
            m_callbacks.pointerSerial(),
            WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE
        );
      return true;
    }
  }
  for (const auto& slot : m_paneSlots) {
    if (slot.paneId != filemanager::kInvalidTabId
        && slot.listHeaderNode != nullptr
        && slot.listHeaderNode->visible()
        && slot.listHeader->handlePointer(event, x, y))
      return true;
  }
  if (event.type == PointerEvent::Type::Axis
      && (event.axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL
          || (event.axis == WL_POINTER_AXIS_VERTICAL_SCROLL && (modifiers & KeyMod::Shift)))) {
    const InputArea::PointerData scroll{
        .axis = event.axis,
        .axisSource = event.axisSource,
        .axisValue = event.axisValue,
        .axisDiscrete = event.axisDiscrete,
        .axisValue120 = event.axisValue120,
        .axisLines = event.axisLines,
    };
    for (const auto& slot : m_paneSlots) {
      if (slot.paneId == filemanager::kInvalidTabId
          || slot.grid == nullptr
          || slot.listingRow == nullptr
          || !slot.listingRow->visible())
        continue;
      if ((slot.grid->containsScenePoint(x, y) || slot.listHeader->headerAt(x, y))
          && slot.listHeader->scrollHorizontally(scroll.scrollDelta(32.0F)))
        return true;
    }
  }

  return false;
}

filemanager::FileListHeaderController::Callbacks
WorkspaceController::makeListHeaderCallbacks(std::size_t slotIndex) {
  return filemanager::FileListHeaderController::Callbacks{
      .onViewStateChanged =
          [this, slotIndex] {
            if (auto* pane = paneForSlot(slotIndex))
              m_callbacks.persistView(*pane, *m_paneSlots[slotIndex].listHeader);
          },
      .onSortChanged =
          [this, slotIndex] {
            if (auto* pane = paneForSlot(slotIndex)) {
              pane->session.sortEntries();
              if (auto* grid = m_paneSlots[slotIndex].grid)
                grid->notifyDataChanged();
              if (pane->id == m_tabs.activeTab().id) {
                m_callbacks.restoreSelection();
                m_callbacks.updateNavigation();
              }
            }
          },
      .onViewModeOrScaleChanged =
          [this, slotIndex] {
            auto* pane = paneForSlot(slotIndex);
            if (pane == nullptr)
              return;
            const auto& header = *m_paneSlots[slotIndex].listHeader;
            if (header.gridMode() || header.columnMode()) {
              if (pane->session.search().active())
                pane->session.updateVisibleSearchFolders({});
              else
                pane->session.clearFolderCounts();
            }
            if (pane->id == m_tabs.activeTab().id)
              m_callbacks.applyViewScale();
            else
              applyPaneViewState(slotIndex);
          },
      .onRequestLayout = m_callbacks.requestLayout,
      .onRequestRedraw = m_callbacks.requestRedraw,
      .onStatus = [this](std::string text) { m_callbacks.status(std::move(text)); },
      .canHandlePointer = [this] { return !m_callbacks.headerBlocked(); },
      .canAdjustScale = [this] { return !m_callbacks.renaming(); },
      .pointerSerial = [this] { return m_callbacks.pointerSerial(); },
      .measureColumn =
          [this, slotIndex](Renderer& renderer, filemanager::ViewColumn column) {
            auto* pane = paneForSlot(slotIndex);
            const auto& session = pane ? pane->session : m_tabs.activeTab().session;
            return filemanager::measureFileColumn(
                renderer,
                session,
                column,
                m_settings.displayFormat(),
                m_settings.showFolderItemCount()
            );
          },
      .openHeaderMenu =
          [this, slotIndex](std::optional<filemanager::ViewColumn> column, float x, float y) {
            if (auto* pane = paneForSlot(slotIndex);
                pane != nullptr && pane->id != m_tabs.activeTab().id)
              (void)m_tabs.focusPane(pane->id);
            m_callbacks.headerMenu(column, x, y);
          },
  };
}

std::unique_ptr<filemanager::FileListHeaderController>
WorkspaceController::makeListHeaderController(std::size_t slotIndex) {
  return std::make_unique<filemanager::FileListHeaderController>(
      m_settings,
      m_wayland,
      m_dispatcher,
      makeListHeaderCallbacks(slotIndex)
  );
}

void WorkspaceController::buildSplitWorkspace(Flex& fileViewRow) {
  auto splitContainer = std::make_unique<Flex>();
  splitContainer->setFlexGrow(1.0F);
  splitContainer->setClipChildren(true);
  m_splitContainer = static_cast<Flex*>(fileViewRow.addChild(std::move(splitContainer)));

  for (std::size_t i = 0; i < filemanager::kMaxPanesPerTab; ++i) {
    auto& slot = m_paneSlots[i];
    if (i != 0)
      slot.listHeader->loadInitialState();
    auto container = std::make_unique<Flex>();
    container->setDirection(FlexDirection::Vertical);
    container->setAlign(FlexAlign::Stretch);
    container->setGap(2.0F);
    container->setParticipatesInLayout(false);

    auto activeBar = std::make_unique<Flex>();
    activeBar->setMinHeight(2.0F);
    activeBar->setMaxHeight(2.0F);
    activeBar->setFill(colorSpecFromRole(ColorRole::Primary));
    activeBar->setHitTestVisible(false);
    activeBar->setVisible(false);
    activeBar->setParticipatesInLayout(false);
    activeBar->setZIndex(20);
    slot.activeBar = static_cast<Flex*>(container->addChild(std::move(activeBar)));

    auto adminBadge = std::make_unique<Flex>();
    adminBadge->setAlign(FlexAlign::Center);
    adminBadge->setJustify(FlexJustify::Center);
    adminBadge->setRadius(Style::scaledRadiusSm(1.0F));
    adminBadge->setFill(colorSpecFromRole(ColorRole::ErrorContainer, 0.88F));
    adminBadge->setBorder(
        colorSpecFromRole(filemanager::kAdminWarningColorRole),
        Style::borderWidth
    );
    adminBadge->setHitTestVisible(false);
    adminBadge->setVisible(false);
    adminBadge->setParticipatesInLayout(false);
    adminBadge->setZIndex(25);

    auto shield = std::make_unique<Glyph>();
    shield->setGlyph("shield");
    shield->setGlyphSize(13.0F);
    shield->setColor(colorSpecFromRole(filemanager::kAdminWarningColorRole));
    shield->setHitTestVisible(false);
    slot.adminShield = static_cast<Glyph*>(adminBadge->addChild(std::move(shield)));
    slot.adminBadge = static_cast<Flex*>(container->addChild(std::move(adminBadge)));

    auto closeBtn = std::make_unique<Button>();
    closeBtn->setVariant(ButtonVariant::Ghost);
    closeBtn->useForegroundHover();
    closeBtn->setCustomPalette(makePaneCloseButtonPalette());
    closeBtn->setText("\xC3\x97");
    closeBtn->setFontSize(Style::fontSizeBody);
    if (closeBtn->label() != nullptr)
      closeBtn->label()->setFontWeight(FontWeight::SemiBold);
    closeBtn->setControlHeight(kPaneOverlaySize);
    closeBtn->setMinWidth(kPaneOverlaySize);
    closeBtn->setMaxWidth(kPaneOverlaySize);
    closeBtn->setPadding(0.0F);
    closeBtn->setRadius(Style::scaledRadiusSm(1.0F));
    closeBtn->setTabStop(false);
    closeBtn->setFocusHighlightEnabled(false);
    closeBtn->setTooltip("Close Pane");
    closeBtn->setParticipatesInLayout(false);
    closeBtn->setZIndex(30);
    closeBtn->setVisible(false);
    closeBtn->setHitTestVisible(false);
    closeBtn->setOpacity(0.0F);
    closeBtn->setOnClick([this, i] {
      if (const auto* pane = paneForSlot(i))
        closeSplitPane(pane->id);
    });
    slot.closeButton = static_cast<Button*>(container->addChild(std::move(closeBtn)));

    slot.listHeaderNode = container->addChild(slot.listHeader->buildHeader());
    slot.listHeaderSeparator = container->addChild(
        ui::separator({
            .color = colorSpecFromRole(
                ColorRole::OutlineVariant,
                filemanager::chrome::kHeaderDividerOpacity /* palette-alpha-exception: The list
                                                              divider is deliberately softer than
                                                              the opaque palette outline. */
            ),
            .gradientEdges = false,
        })
    );

    auto grid = std::make_unique<VirtualGridView>();
    slot.grid = grid.get();
    slot.listHeader->attachGrid(slot.grid);
    filemanager::chrome::styleFileGrid(*slot.grid);
    slot.grid->setAdapter(slot.adapter.get());
    slot.grid->setSquareCells(false);
    slot.listHeader->ensureViewScaleLoaded();
    configureGrid(slot);
    slot.grid->setOnRubberBandSelection(
        [this, i](const std::vector<std::size_t>& hits, bool finished, bool cancelled) {
          if (auto* pane = paneForSlot(i); pane != nullptr
              && pane->id != m_tabs.activeTab().id
              && m_tabs.logicalTabIdFor(pane->id) == m_tabs.activeLogicalTabId()) {
            (void)m_tabs.focusPane(pane->id);
          }
          m_callbacks.rubberBand(hits, finished, cancelled);
        }
    );
    slot.grid->setOnSelectionChanged([this, i](std::optional<std::size_t> index) {
      if (m_callbacks.restoringSelection())
        return;
      if (auto* pane = paneForSlot(i); pane != nullptr
          && pane->id != m_tabs.activeTab().id
          && m_tabs.logicalTabIdFor(pane->id) == m_tabs.activeLogicalTabId()) {
        (void)m_tabs.focusPane(pane->id);
      }
      m_callbacks.selectionChanged(index);
    });
    auto listingRow = std::make_unique<Flex>();
    listingRow->setAlign(FlexAlign::Stretch);
    listingRow->setGap(2.0F);
    listingRow->setFlexGrow(1.0F);
    slot.folderColumns = std::make_unique<filemanager::FolderColumns>(
        *listingRow,
        [this, i](const auto& directory, const auto& entry) {
          m_callbacks.selectColumnEntry(i, directory, entry);
        },
        [this] { m_callbacks.requestLayout(); }
    );
    listingRow->addChild(std::move(grid));
    slot.folderColumns->attachPreview(*listingRow);
    slot.listingRow = static_cast<Flex*>(container->addChild(std::move(listingRow)));
    slot.horizontalScrollbar = container->addChild(slot.listHeader->buildHorizontalScrollbar());

    auto explorer =
        std::make_unique<filemanager::network::NetworkExplorerView>(m_callbacks.network);
    explorer->setAnimationManager(&m_menuAnimations);
    explorer->setNetworkVisible(false);
    slot.networkExplorer = static_cast<filemanager::network::NetworkExplorerView*>(
        container->addChild(std::move(explorer))
    );

    slot.container = static_cast<Flex*>(m_splitContainer->addChild(std::move(container)));
  }

  for (std::size_t d = 0; d < m_splitDividers.size(); ++d) {
    auto& div = m_splitDividers[d];
    auto area = std::make_unique<InputArea>();
    area->setParticipatesInLayout(false);
    area->setZIndex(40);
    area->setFocusable(true);
    area->setAcceptedButtons(InputArea::buttonMask(BTN_LEFT));
    area->setVisible(false);
    area->setOnEnter([this](const InputArea::PointerData&) { m_callbacks.requestLayout(); });
    area->setOnLeave([this] { m_callbacks.requestLayout(); });
    area->setOnKeyDown([this, d](const InputArea::KeyData& key) {
      auto& slot = m_splitDividers[d];
      if (slot.node == nullptr || slot.node->isLeaf())
        return;
      const bool horizontal = slot.node->orientation == filemanager::SplitOrientation::Horizontal;
      const bool dec = horizontal ? (key.sym == XKB_KEY_Left) : (key.sym == XKB_KEY_Up);
      const bool inc = horizontal ? (key.sym == XKB_KEY_Right) : (key.sym == XKB_KEY_Down);
      if (!dec && !inc)
        return;
      if (m_tabs.resizeSplit(slot.node, slot.node->fraction + (dec ? -0.025F : 0.025F)))
        m_callbacks.requestLayout();
    });
    area->setOnPress([this, d](const InputArea::PointerData& data) {
      if (data.button != BTN_LEFT || !data.pressed)
        return;
      auto& divSlot = m_splitDividers[d];
      if (divSlot.node == nullptr || divSlot.node->isLeaf())
        return;
      const bool isDoubleClick = m_lastSplitDividerClick
          && m_lastSplitDividerClick->dividerIndex == d
          && (data.time - m_lastSplitDividerClick->timeMs) <= kSplitDividerDoubleClickMs
          && std::hypot(
                 data.sceneX - m_lastSplitDividerClick->x,
                 data.sceneY - m_lastSplitDividerClick->y
             ) < Style::dragStartThreshold;
      if (isDoubleClick) {
        m_lastSplitDividerClick.reset();
        m_activeSplitResize.reset();
        (void)m_tabs.resetSplitFraction(divSlot.node);
        m_callbacks.requestLayout();
        return;
      }
      m_lastSplitDividerClick = SplitDividerClick{
          .dividerIndex = d,
          .timeMs = data.time,
          .x = data.sceneX,
          .y = data.sceneY,
      };
      if (m_callbacks.renaming())
        m_callbacks.cancelRename();
      m_activeSplitResize = ActiveSplitResize{
          .dividerIndex = d,
          .node = divSlot.node,
          .bounds = divSlot.bounds,
      };
      m_callbacks.requestLayout();
    });

    auto line = std::make_unique<Box>();
    line->setHitTestVisible(false);
    div.line = static_cast<Box*>(area->addChild(std::move(line)));
    div.area = static_cast<InputArea*>(m_splitContainer->addChild(std::move(area)));
  }

  syncPaneBindings();
}

void WorkspaceController::detachSplitWorkspace() {
  setPaneAdapterRenderers(nullptr);
  m_activeSplitResize.reset();
  m_lastSplitDividerClick.reset();
  m_hoveredSplitPaneId = filemanager::kInvalidTabId;
  m_splitContainer = nullptr;

  for (auto& slot : m_paneSlots) {
    m_menuAnimations.cancel(slot.closeButtonAnimId);
    slot.closeButtonAnimId = 0;
    slot.closeButtonOpacity = 0.0F;
    slot.closeButtonTargetVisible = false;
    slot.closeButton = nullptr;
    slot.paneId = filemanager::kInvalidTabId;
    slot.container = nullptr;
    slot.activeBar = nullptr;
    slot.adminBadge = nullptr;
    slot.adminShield = nullptr;
    slot.folderColumns.reset();
    slot.grid = nullptr;
    slot.listHeaderNode = nullptr;
    slot.listHeaderSeparator = nullptr;
    slot.listingRow = nullptr;
    slot.horizontalScrollbar = nullptr;
    slot.networkExplorer = nullptr;
    slot.listHeader->detachUi();
  }
  for (auto& div : m_splitDividers) {
    div.node = nullptr;
    div.area = nullptr;
    div.line = nullptr;
  }
}

void WorkspaceController::notifyPaneGrids(PaneGridScope scope) {
  bool notified = false;
  for (std::size_t i = 0; i < m_paneSlots.size(); ++i) {
    const auto& slot = m_paneSlots[i];
    if (!slot.grid)
      continue;
    if (scope == PaneGridScope::Administrator) {
      const auto* pane = paneForSlot(i);
      if (!pane || !pane->hasActiveAdminSession())
        continue;
    } else if (slot.paneId == filemanager::kInvalidTabId) {
      continue;
    }
    slot.grid->notifyDataChanged();
    notified = true;
  }
  if (!notified
      && activeGrid()
      && (scope == PaneGridScope::Bound || m_tabs.activeTab().hasActiveAdminSession()))
    activeGrid()->notifyDataChanged();
}

filemanager::BrowserTab* WorkspaceController::paneForSlot(std::size_t slotIndex) const noexcept {
  if (slotIndex >= m_paneSlots.size())
    return nullptr;
  if (m_paneSlots[slotIndex].paneId != filemanager::kInvalidTabId)
    return m_tabs.findTab(m_paneSlots[slotIndex].paneId);
  if (slotIndex == 0 && m_splitContainer == nullptr)
    return &m_tabs.activeTab();
  return nullptr;
}

std::optional<std::size_t> WorkspaceController::slotIndexFor(TabId id) const noexcept {
  if (id != kInvalidTabId) {
    for (std::size_t i = 0; i < m_paneSlots.size(); ++i)
      if (m_paneSlots[i].paneId == id)
        return i;
  }
  return std::nullopt;
}

const WorkspaceController::PaneSlot* WorkspaceController::findPaneSlot(TabId id) const noexcept {
  const auto index = slotIndexFor(id);
  return index ? &m_paneSlots[*index] : nullptr;
}

std::size_t WorkspaceController::activePaneSlotIndex() const noexcept {
  // Before the scene is attached, slot zero holds the active tab's initial header.
  return slotIndexFor(m_tabs.activeTabId()).value_or(0);
}

filemanager::FileListHeaderController& WorkspaceController::activeListHeader() noexcept {
  return *m_paneSlots[activePaneSlotIndex()].listHeader;
}

const filemanager::FileListHeaderController&
WorkspaceController::activeListHeader() const noexcept {
  return *m_paneSlots[activePaneSlotIndex()].listHeader;
}

void WorkspaceController::syncPaneNetworkMode(std::size_t slotIndex) {
  auto* pane = paneForSlot(slotIndex);
  if (pane == nullptr || slotIndex >= m_paneSlots.size())
    return;
  auto& slot = m_paneSlots[slotIndex];
  const bool isNetwork = pane->session.browsingNetwork();
  auto setVis = [](Node* node, bool vis) {
    if (node != nullptr) {
      node->setVisible(vis);
      node->setParticipatesInLayout(vis);
    }
  };
  setVis(slot.listHeaderNode, !isNetwork);
  setVis(slot.listHeaderSeparator, !isNetwork);
  setVis(slot.listingRow, !isNetwork);
  setVis(slot.horizontalScrollbar, !isNetwork);
  if (slot.networkExplorer != nullptr)
    slot.networkExplorer->setNetworkVisible(isNetwork);
  if (isNetwork && slot.networkExplorer != nullptr) {
    m_callbacks.syncExplorer(*slot.networkExplorer);
  }
}

void WorkspaceController::applyPaneViewState(std::size_t slotIndex) {
  auto* pane = paneForSlot(slotIndex);
  auto& slot = m_paneSlots[slotIndex];
  if (pane == nullptr || slot.grid == nullptr)
    return;
  syncPaneNetworkMode(slotIndex);
  if (pane->session.browsingNetwork())
    return;
  const bool search = pane->session.search().active();
  const auto& state = pane->displayedViewState();
  const auto oldMode = slot.listHeader->mode();
  const float oldScale = slot.listHeader->viewScale();
  const bool oldSearch = slot.listHeader->searchView();
  slot.listHeader->applyTabViewState(state, search);
  if (oldMode != state.mode() || oldScale != state.scale() || oldSearch != search) {
    slot.grid->setAdapter(nullptr);
    slot.grid->setAdapter(slot.adapter.get());
  }
  configureGrid(slot);
  slot.grid->bindScrollState(&pane->displayedScrollState());
  slot.grid->notifyDataChanged();
}

void WorkspaceController::setPaneCloseButtonVisible(
    std::size_t slotIndex,
    bool show,
    bool animate
) {
  if (slotIndex >= m_paneSlots.size())
    return;
  auto& slot = m_paneSlots[slotIndex];
  if (slot.closeButton == nullptr)
    return;
  const float target = show ? 1.0F : 0.0F;
  if (slot.closeButtonTargetVisible == show
      && (animate || slot.closeButtonAnimId == 0)
      && std::abs(slot.closeButtonOpacity - target) <= 1e-3F)
    return;

  slot.closeButtonTargetVisible = show;
  m_menuAnimations.cancel(slot.closeButtonAnimId);
  slot.closeButtonAnimId = 0;

  if (!animate || !m_callbacks.hasSurface()) {
    slot.closeButtonOpacity = target;
    slot.closeButton->setOpacity(target);
    slot.closeButton->setVisible(show);
    slot.closeButton->setHitTestVisible(show);
    if (m_callbacks.hasSurface()) {
      m_callbacks.requestLayout();
      m_callbacks.requestRedraw();
    }
    return;
  }

  if (show) {
    slot.closeButton->setVisible(true);
    slot.closeButton->setHitTestVisible(true);
    m_callbacks.requestLayout();
  } else {
    slot.closeButton->setHitTestVisible(false);
  }

  slot.closeButtonAnimId = m_menuAnimations.animate(
      slot.closeButtonOpacity,
      target,
      kPaneCloseFadeMs,
      Easing::EaseOutCubic,
      [this, slotIndex](float value) {
        auto& s = m_paneSlots[slotIndex];
        s.closeButtonOpacity = value;
        if (s.closeButton != nullptr)
          s.closeButton->setOpacity(value);
        m_callbacks.requestRedraw();
      },
      [this, slotIndex, show, target] {
        auto& s = m_paneSlots[slotIndex];
        s.closeButtonAnimId = 0;
        s.closeButtonOpacity = target;
        if (s.closeButton != nullptr) {
          s.closeButton->setOpacity(target);
          if (!show)
            s.closeButton->setVisible(false);
        }
        m_callbacks.requestRedraw();
      },
      slot.closeButton
  );
}

void WorkspaceController::updateSplitPaneHover(filemanager::TabId hoveredPaneId) {
  if (!m_tabs.isSplit(m_tabs.activeTabId()))
    hoveredPaneId = filemanager::kInvalidTabId;
  if (hoveredPaneId == m_hoveredSplitPaneId)
    return;
  m_hoveredSplitPaneId = hoveredPaneId;
  for (std::size_t i = 0; i < m_paneSlots.size(); ++i) {
    const bool show = m_paneSlots[i].paneId != filemanager::kInvalidTabId
        && m_paneSlots[i].paneId == m_hoveredSplitPaneId;
    setPaneCloseButtonVisible(i, show, true);
  }
}

bool WorkspaceController::isPointOverSplitCloseButton(float x, float y) const {
  if (m_splitContainer == nullptr)
    return false;
  return std::ranges::any_of(m_paneSlots, [x, y](const auto& slot) {
    return slot.paneId != filemanager::kInvalidTabId
        && slot.closeButton != nullptr
        && slot.closeButton->visible()
        && slot.closeButton->hitTestVisible()
        && slot.closeButton->containsScenePoint(x, y);
  });
}

void WorkspaceController::updateSplitPaneHeaderStyles() {
  if (m_splitContainer == nullptr)
    return;
  const auto panes = m_tabs.panesInTab(m_tabs.activeTabId());
  const bool split = panes.size() > 1;
  const auto activeId = m_tabs.activeTabId();
  if (!split || !std::ranges::contains(panes, m_hoveredSplitPaneId))
    m_hoveredSplitPaneId = filemanager::kInvalidTabId;

  for (std::size_t i = 0; i < m_paneSlots.size(); ++i) {
    auto& slot = m_paneSlots[i];
    if (slot.container == nullptr)
      continue;
    auto* pane = paneForSlot(i);
    const bool used = pane != nullptr;
    slot.container->setVisible(used);
    if (!used || !split)
      setPaneCloseButtonVisible(i, false, false);
    if (!used)
      continue;

    const bool focused = pane->id == activeId;
    const bool admin = pane->hasActiveAdminSession();
    if (slot.closeButton != nullptr) {
      slot.closeButton->setCustomPalette(makePaneCloseButtonPalette());
      if (split && pane->id != m_hoveredSplitPaneId && !slot.closeButtonTargetVisible)
        setPaneCloseButtonVisible(i, false, false);
    }
    if (slot.activeBar != nullptr) {
      slot.activeBar->setVisible(split && focused);
      slot.activeBar->setFill(
          colorSpecFromRole(admin ? filemanager::kAdminWarningColorRole : ColorRole::Primary)
      );
    }
    if (slot.adminBadge != nullptr) {
      slot.adminBadge->setVisible(admin);
      slot.adminBadge->setFill(colorSpecFromRole(ColorRole::ErrorContainer, 0.88F));
      slot.adminBadge->setBorder(
          colorSpecFromRole(filemanager::kAdminWarningColorRole),
          Style::borderWidth
      );
    }
    if (slot.adminShield != nullptr) {
      slot.adminShield->setColor(colorSpecFromRole(filemanager::kAdminWarningColorRole));
    }
    if (slot.grid != nullptr) {
      if (split && admin) {
        slot.grid->setBorder(
            colorSpecFromRole(filemanager::kAdminWarningColorRole, 0.65F),
            Style::borderWidth
        );
      } else if (split && focused) {
        slot.grid->setBorder(colorSpecFromRole(ColorRole::Primary, 0.55F), Style::borderWidth);
      } else {
        slot.grid->setBorder(
            colorSpecFromRole(
                ColorRole::OutlineVariant,
                0.26F /* palette-alpha-exception: The grid rim is layered over a translucent
                         pane. An opaque outline changes the bevel. */
            ),
            Style::borderWidth
        );
      }
    }
  }
}

void WorkspaceController::syncPaneBindings() {
  if (m_splitContainer == nullptr)
    return;
  const auto panes = m_tabs.panesInTab(m_tabs.activeTabId());

  for (std::size_t i = 0; i < m_paneSlots.size(); ++i) {
    auto& slot = m_paneSlots[i];
    const filemanager::TabId nextId = i < panes.size() ? panes[i] : filemanager::kInvalidTabId;
    const bool changed = slot.paneId != nextId;
    slot.paneId = nextId;
    if (nextId != filemanager::kInvalidTabId && changed)
      applyPaneViewState(i);
    else if (nextId == filemanager::kInvalidTabId && changed && slot.grid != nullptr) {
      if (slot.networkExplorer)
        slot.networkExplorer->setNetworkVisible(false);
      if (slot.folderColumns)
        slot.folderColumns->clear();
      slot.grid->notifyDataChanged();
    } else if (nextId != filemanager::kInvalidTabId && slot.grid != nullptr) {
      syncPaneNetworkMode(i);
      if (auto* pane = m_tabs.findTab(nextId))
        slot.grid->bindScrollState(&pane->displayedScrollState());
    }
  }
  updateSplitPaneHeaderStyles();
}

void WorkspaceController::syncSplitLayout(Renderer& renderer) {
  if (m_splitContainer == nullptr)
    return;
  const auto* logical = m_tabs.activeLogicalTab();
  if (logical == nullptr || !logical->root)
    return;

  syncPaneBindings();

  const auto lineRole = [](bool strong, bool hovered) {
    return colorSpecFromRole(
        strong        ? ColorRole::Primary
            : hovered ? ColorRole::OnSurfaceVariant
                      : ColorRole::OutlineVariant
    );
  };

  std::size_t nextDivider = 0;
  auto arrangeNode = [&](auto& self, filemanager::SplitNode* node, LayoutRect rect) -> void {
    if (node == nullptr)
      return;
    if (node->isLeaf()) {
      if (const auto* slot = findPaneSlot(node->paneId);
          slot != nullptr && slot->container != nullptr) {
        auto* pane = m_tabs.findTab(node->paneId);
        const bool isNetwork = pane != nullptr && pane->session.browsingNetwork();
        if (!isNetwork && pane != nullptr && slot->folderColumns != nullptr)
          slot->folderColumns->synchronize(renderer, *pane, rect.width, rect.height - 4.0F);
        slot->container->arrange(renderer, rect);
        if (!isNetwork) {
          slot->listHeader->applyPendingFit(renderer);
          if (slot->listHeader->applyColumnWidths()) {
            slot->container->arrange(renderer, rect);
            m_callbacks.requestLayout();
          }
          slot->listHeader->arrangeAfterWidthChange(renderer);
          slot->listHeader->positionColumnMarkers();
          slot->listHeader->layoutVisibleMarkers(renderer);
        }
        if (slot->activeBar != nullptr && slot->activeBar->visible())
          slot->activeBar->arrange(renderer, {0.0F, 0.0F, rect.width, 2.0F});
        const float listingTop =
            slot->grid != nullptr ? slot->grid->parent()->y() + slot->grid->y() : 0.0F;
        const float overlayY = listingTop + kPaneOverlayTopInset;
        const float closeX = std::max(4.0F, rect.width - kPaneOverlaySize - kPaneOverlayRightInset);
        if (slot->closeButton != nullptr && slot->closeButton->visible())
          slot->closeButton->arrange(
              renderer,
              {closeX, overlayY, kPaneOverlaySize, kPaneOverlaySize}
          );
        if (slot->adminBadge != nullptr && slot->adminBadge->visible()) {
          const bool split = m_tabs.isSplit(m_tabs.activeTabId());
          const float adminX =
              split ? std::max(4.0F, closeX - kPaneOverlaySize - kPaneOverlayGap) : closeX;
          slot->adminBadge->arrange(
              renderer,
              {adminX, overlayY, kPaneOverlaySize, kPaneOverlaySize}
          );
        }
      }
      return;
    }

    const std::size_t d = nextDivider++;
    auto& div = m_splitDividers[d];
    div.node = node;
    div.bounds = rect;

    const bool horizontal = node->orientation == filemanager::SplitOrientation::Horizontal;
    LayoutRect firstRect{};
    LayoutRect secondRect{};
    LayoutRect hitRect{};
    LayoutRect lineRect{};

    if (horizontal) {
      const float minPane = std::min(kMinSplitPaneWidth, rect.width * 0.45F);
      const float maxFirst = std::max(minPane, rect.width - minPane - kSplitDividerGap);
      const float firstW =
          std::clamp(rect.width * node->fraction - kSplitDividerGap * 0.5F, minPane, maxFirst);
      const float secondW = std::max(1.0F, rect.width - firstW - kSplitDividerGap);
      firstRect = {rect.x, rect.y, firstW, rect.height};
      secondRect = {rect.x + firstW + kSplitDividerGap, rect.y, secondW, rect.height};
      const float centerX = rect.x + firstW + kSplitDividerGap * 0.5F;
      hitRect = {
          centerX - kSplitDividerHitThickness * 0.5F,
          rect.y,
          kSplitDividerHitThickness,
          rect.height
      };
      lineRect = {
          (kSplitDividerHitThickness - kSplitDividerLineThickness) * 0.5F,
          0.0F,
          kSplitDividerLineThickness,
          rect.height
      };
    } else {
      const float minPane = std::min(kMinSplitPaneHeight, rect.height * 0.45F);
      const float maxFirst = std::max(minPane, rect.height - minPane - kSplitDividerGap);
      const float firstH =
          std::clamp(rect.height * node->fraction - kSplitDividerGap * 0.5F, minPane, maxFirst);
      const float secondH = std::max(1.0F, rect.height - firstH - kSplitDividerGap);
      firstRect = {rect.x, rect.y, rect.width, firstH};
      secondRect = {rect.x, rect.y + firstH + kSplitDividerGap, rect.width, secondH};
      const float centerY = rect.y + firstH + kSplitDividerGap * 0.5F;
      hitRect = {
          rect.x,
          centerY - kSplitDividerHitThickness * 0.5F,
          rect.width,
          kSplitDividerHitThickness
      };
      lineRect = {
          0.0F,
          (kSplitDividerHitThickness - kSplitDividerLineThickness) * 0.5F,
          rect.width,
          kSplitDividerLineThickness
      };
    }

    if (div.area != nullptr) {
      div.area->setVisible(true);
      div.area->setCursorShape(
          horizontal ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_COL_RESIZE
                     : WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_ROW_RESIZE
      );
      div.area->arrange(renderer, hitRect);
      if (div.line != nullptr) {
        const bool resizingThis = m_activeSplitResize && m_activeSplitResize->dividerIndex == d;
        div.line->setFill(lineRole(resizingThis || div.area->focused(), div.area->hovered()));
        div.line->arrange(renderer, lineRect);
      }
    }

    self(self, node->first.get(), firstRect);
    self(self, node->second.get(), secondRect);
  };

  arrangeNode(
      arrangeNode,
      logical->root.get(),
      {0.0F, 0.0F, m_splitContainer->width(), m_splitContainer->height()}
  );

  for (std::size_t d = nextDivider; d < m_splitDividers.size(); ++d) {
    m_splitDividers[d].node = nullptr;
    if (m_splitDividers[d].area != nullptr)
      m_splitDividers[d].area->setVisible(false);
  }
}

filemanager::PaneHit WorkspaceController::paneAt(float x, float y) const {
  if (m_splitContainer == nullptr)
    return {m_tabs.activeTabId(), activeGrid()};
  for (const auto& slot : m_paneSlots) {
    if (slot.paneId == filemanager::kInvalidTabId
        || slot.container == nullptr
        || !slot.container->visible())
      continue;
    if (slot.container->containsScenePoint(x, y))
      return {slot.paneId, slot.grid};
  }
  return {filemanager::kInvalidTabId, nullptr};
}

bool WorkspaceController::handleSplitPointer(const PointerEvent& event, float x, float y) {
  if (m_activeSplitResize) {
    if (event.type == PointerEvent::Type::Motion) {
      const auto* logical = m_tabs.activeLogicalTab();
      if (logical != nullptr
          && filemanager::splitTreeContainsNode(logical->root.get(), m_activeSplitResize->node)) {
        const auto& bounds = m_activeSplitResize->bounds;
        float originX = 0.0F;
        float originY = 0.0F;
        if (m_splitContainer != nullptr)
          Node::absolutePosition(m_splitContainer, originX, originY);
        const float localX = x - originX;
        const float localY = y - originY;
        const float fraction =
            m_activeSplitResize->node->orientation == filemanager::SplitOrientation::Horizontal
            ? (bounds.width > 0.0F ? (localX - bounds.x) / bounds.width : 0.5F)
            : (bounds.height > 0.0F ? (localY - bounds.y) / bounds.height : 0.5F);
        if (m_tabs.resizeSplit(m_activeSplitResize->node, fraction))
          m_callbacks.requestLayout();
      }
      return true;
    }
    if (event.type == PointerEvent::Type::Button && !event.pressed && event.button == BTN_LEFT) {
      m_activeSplitResize.reset();
      m_callbacks.requestLayout();
      return true;
    }
  }

  if (event.type == PointerEvent::Type::Leave) {
    updateSplitPaneHover(filemanager::kInvalidTabId);
    return false;
  }

  if (event.type == PointerEvent::Type::Enter || event.type == PointerEvent::Type::Motion) {
    if (m_callbacks.paneFocusBlocked()) {
      updateSplitPaneHover(filemanager::kInvalidTabId);
    } else {
      bool overDivider = false;
      for (const auto& div : m_splitDividers) {
        if (div.node != nullptr
            && div.area != nullptr
            && div.area->visible()
            && div.area->containsScenePoint(x, y)) {
          overDivider = true;
          break;
        }
      }
      if (overDivider) {
        updateSplitPaneHover(filemanager::kInvalidTabId);
      } else {
        const auto [hitPaneId, hitGrid] = paneAt(x, y);
        (void)hitGrid;
        updateSplitPaneHover(hitPaneId);
      }
    }
  }

  if (event.type == PointerEvent::Type::Button
      && event.pressed
      && event.button != BTN_MIDDLE
      && !m_callbacks.paneFocusBlocked()
      && !isPointOverSplitCloseButton(x, y)) {
    const auto [hitPaneId, hitGrid] = paneAt(x, y);
    (void)hitGrid;
    if (hitPaneId != filemanager::kInvalidTabId && hitPaneId != m_tabs.activeTabId()) {
      if (m_callbacks.renaming())
        m_callbacks.cancelRename();
      (void)m_tabs.focusPane(hitPaneId);
    }
  }
  return false;
}

void WorkspaceController::splitActivePane(filemanager::SplitDirection direction) {
  if (!m_tabs.canSplit(m_tabs.activeTabId())) {
    m_callbacks.status("Maximum of 4 panes per tab reached");
    return;
  }
  if (m_callbacks.renaming())
    m_callbacks.cancelRename();
  const auto newPaneId =
      m_tabs.splitPane(m_tabs.activeTabId(), direction, std::nullopt, std::nullopt, true);
  if (newPaneId != filemanager::kInvalidTabId) {
    syncPaneBindings();
    m_callbacks.requestLayout();
  }
}

void WorkspaceController::openLocationInSplit(
    const filemanager::BrowserLocation& location,
    filemanager::SplitDirection direction
) {
  if (!m_tabs.canSplit(m_tabs.activeTabId())) {
    m_callbacks.status("Maximum of 4 panes per tab reached");
    return;
  }
  if (m_callbacks.renaming())
    m_callbacks.cancelRename();
  const auto viewState = m_callbacks.directoryView(
      location.archiveDirectory ? std::filesystem::path{} : location.path
  );
  const auto newPaneId =
      m_tabs.splitPane(m_tabs.activeTabId(), direction, location, viewState, true);
  if (newPaneId != filemanager::kInvalidTabId) {
    syncPaneBindings();
    m_callbacks.requestLayout();
  }
}

void WorkspaceController::moveTabToActiveSplit(
    filemanager::TabId sourceTabId,
    filemanager::SplitDirection direction
) {
  if (!m_tabs.canMoveTabToSplit(sourceTabId, m_tabs.activeTabId())) {
    if (m_tabs.logicalTabIdFor(sourceTabId) != m_tabs.activeLogicalTabId())
      m_callbacks.status("Maximum of 4 panes per tab reached");
    return;
  }
  if (m_callbacks.renaming())
    m_callbacks.cancelRename();
  if (m_tabs.moveTabToSplit(sourceTabId, m_tabs.activeTabId(), direction)) {
    syncPaneBindings();
    m_callbacks.requestLayout();
  }
}

void WorkspaceController::closeSplitPane(filemanager::TabId paneId) {
  if (!m_tabs.isSplit(paneId))
    return;
  if (m_callbacks.renaming())
    m_callbacks.cancelRename();
  if (m_tabs.closePane(paneId)) {
    syncPaneBindings();
    m_callbacks.requestLayout();
  }
}

void WorkspaceController::focusNextSplitPane() {
  if (!m_tabs.isSplit(m_tabs.activeTabId()))
    return;
  if (m_callbacks.renaming())
    m_callbacks.cancelRename();
  if (m_tabs.focusRelativePane(1)) {
    syncPaneBindings();
    m_callbacks.requestLayout();
  }
}

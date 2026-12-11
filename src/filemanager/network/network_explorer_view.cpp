#include "filemanager/network/network_explorer_view.h"

#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/file_sort.h"
#include "filemanager/file_view_zoom.h"
#include "filemanager/network/network_device_interaction.h"
#include "filemanager/network/network_radial_canvas.h"
#include "filemanager/network/network_radial_layout.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <linux/input-event-codes.h>
#include <memory>
#include <numeric>
#include <render/scene/input_area.h>
#include <render/scene/input_dispatcher.h>
#include <ui/controls/button.h>
#include <ui/controls/glyph.h>
#include <ui/controls/label.h>
#include <ui/controls/scroll_view.h>
#include <ui/controls/separator.h>
#include <ui/controls/spinner.h>
#include <ui/palette.h>
#include <ui/style.h>
#include <wayland-client-protocol.h>
#include <wayland/wayland_seat.h>

namespace filemanager::network {

  namespace {

    constexpr auto kDoubleClickWindow = std::chrono::milliseconds(420);
    constexpr float kGridMinCardWidth = 218.0F;
    constexpr float kGridCardHeight = 96.0F;
    constexpr float kGridCardHeightWithMac = 112.0F;
    constexpr float kGridCardPadding = 12.0F;
    constexpr float kGridGap = Style::spaceSm;
    constexpr float kListRowHeight = Style::controlHeightSm;
    constexpr float kListInset = Style::spaceSm;
    constexpr float kListIconWidth = 18.0F;
    constexpr float kListGap = Style::spaceSm + Style::spaceXs;
    constexpr std::array<std::string_view, 6> kListColumns{"Device", "Address", "MAC Address",
                                                           "Type",   "Status",  "Adapter"};

    class NetworkGridCards final : public Flex {
    public:
      void setZoom(float scale) { m_zoom = scale; }

    private:
      float m_zoom{view_zoom::kDefaultScale};
      struct Tracks {
        std::size_t columns;
        float cardWidth;
        float rowHeight;
      };

      Tracks tracks(Renderer& renderer, float width) const {
        const auto fitting = static_cast<std::size_t>(
            std::max(1.0F, std::floor((width + kGridGap) / (kGridMinCardWidth * m_zoom + kGridGap)))
        );
        const auto columns = std::min(fitting, children().size());
        const auto gaps = static_cast<float>(columns - 1) * kGridGap;
        const float cardWidth = (width - gaps) / static_cast<float>(columns);
        LayoutConstraints cardConstraints;
        cardConstraints.setExactWidth(cardWidth);
        return {columns, cardWidth, children().front()->measure(renderer, cardConstraints).height};
      }

      LayoutSize doMeasure(Renderer& renderer, const LayoutConstraints& constraints) override {
        const float width = constraints.hasMaxWidth ? constraints.maxWidth : kGridMinCardWidth;
        if (children().empty())
          return constraints.constrain({width, 0.0F});
        const auto [columns, cardWidth, rowHeight] = tracks(renderer, width);
        const auto rows = (children().size() + columns - 1) / columns;
        return constraints.constrain(
            {width, rowHeight * static_cast<float>(rows) + kGridGap * static_cast<float>(rows - 1)}
        );
      }

      void doArrange(Renderer& renderer, const LayoutRect& rect) override {
        setPosition(rect.x, rect.y);
        setSizeFromLayout(rect.width, rect.height);
        if (children().empty())
          return;

        const auto [columns, cardWidth, rowHeight] = tracks(renderer, rect.width);
        for (std::size_t i = 0; i < children().size(); ++i) {
          const auto col = i % columns;
          const auto visualCol = Style::rtl() ? columns - 1 - col : col;
          const float x = static_cast<float>(visualCol) * (cardWidth + kGridGap);
          const float y = static_cast<float>(i / columns) * (rowHeight + kGridGap);
          const auto constraints = LayoutConstraints::exact(cardWidth, rowHeight);
          (void)children()[i]->measure(renderer, constraints);
          children()[i]->arrange(renderer, {x, y, cardWidth, rowHeight});
        }
      }
    };

  } // namespace

  class NetworkMapViewport final : public Flex {
  public:
    explicit NetworkMapViewport(std::unique_ptr<NetworkRadialCanvas> canvas) : m_canvas(*canvas) {
      setFlexGrow(1.0F);
      setClipChildren(true);
      addChild(std::move(canvas));
    }

    void setOffset(float x, float y) {
      m_offsetX = x;
      m_offsetY = y;
      m_canvas.setPosition(canvasX(), canvasY());
    }

    [[nodiscard]] float zoom() const { return m_zoom; }
    [[nodiscard]] float offsetX() const { return m_offsetX; }
    [[nodiscard]] float offsetY() const { return m_offsetY; }

    void zoomAround(float zoom, float x, float y) {
      const float ratio = zoom / m_zoom;
      const float dx = x - width() * 0.5F;
      const float dy = y - height() * 0.5F;
      m_offsetX = dx - (dx - m_offsetX) * ratio;
      m_offsetY = dy - (dy - m_offsetY) * ratio;
      m_zoom = zoom;
      m_canvas.setMapZoom(zoom);
      markLayoutDirty();
    }

  private:
    [[nodiscard]] float canvasX() const { return m_offsetX + width() * (1.0F - m_zoom) * 0.5F; }
    [[nodiscard]] float canvasY() const { return m_offsetY + height() * (1.0F - m_zoom) * 0.5F; }

    LayoutSize doMeasure(Renderer& renderer, const LayoutConstraints& constraints) override {
      return m_canvas.measure(renderer, constraints);
    }

    void doArrange(Renderer& renderer, const LayoutRect& rect) override {
      setPosition(rect.x, rect.y);
      setSizeFromLayout(rect.width, rect.height);
      m_canvas.arrange(renderer, {canvasX(), canvasY(), rect.width * m_zoom, rect.height * m_zoom});
    }

    NetworkRadialCanvas& m_canvas;
    float m_zoom{view_zoom::kDefaultScale};
    float m_offsetX{0.0F};
    float m_offsetY{0.0F};
  };

  class NetworkListColumns final : public Flex {
  public:
    using Widths = std::array<float, kListColumns.size()>;

    NetworkListColumns(float zoom, const std::optional<Widths>& fractions) : m_zoom(zoom), m_fractions(fractions) {
      setFillWidth(true);
      setFlexGrow(1.0F);
    }

    void addDividers() {
      for (auto& divider : m_dividers) {
        auto grip = std::make_unique<InputArea>();
        grip->setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE);
        grip->setAcceptedButtons(InputArea::buttonMask(BTN_LEFT));
        grip->setZIndex(1);
        auto line = std::make_unique<Separator>();
        line->setOrientation(SeparatorOrientation::VerticalRule);
        line->setThickness(1.0F);
        line->setGradientEdges(true);
        line->setColor(colorSpecFromRole(ColorRole::Primary, 0.40F));
        line->setHitTestVisible(false);
        divider.rule = static_cast<Separator*>(grip->addChild(std::move(line)));
        divider.area = static_cast<InputArea*>(addChild(std::move(grip)));
      }
    }

    [[nodiscard]] Widths columnWidths() const {
      const float available = std::max(0.0F, width() - kListIconWidth * m_zoom - kListGap * kListColumns.size());
      const float mac = std::min(124.0F * m_zoom, available * 0.27F);
      const float remaining = available - mac;
      Widths result{remaining * 0.34F, remaining * 0.22F, mac, remaining * 0.16F, remaining * 0.15F, remaining * 0.13F};
      if (m_fractions) {
        for (std::size_t i = 0; i < result.size(); ++i)
          result[i] = available * (*m_fractions)[i];
      }
      return result;
    }

    [[nodiscard]] std::optional<std::size_t> dividerAt(float sceneX, float sceneY) const {
      if (!containsScenePoint(sceneX, sceneY))
        return std::nullopt;
      for (std::size_t i = 0; i < m_dividers.size(); ++i) {
        if (m_dividers[i].area && m_dividers[i].area->containsScenePoint(sceneX, sceneY))
          return i;
      }
      return std::nullopt;
    }

  private:
    LayoutSize doMeasure(Renderer&, const LayoutConstraints& constraints) override {
      return constraints.constrain({constraints.hasMaxWidth ? constraints.maxWidth : 0.0F, kListRowHeight * m_zoom});
    }

    void doArrange(Renderer& renderer, const LayoutRect& rect) override {
      setPosition(rect.x, rect.y);
      setSizeFromLayout(rect.width, rect.height);

      const auto widths = columnWidths();
      float x = 0.0F;
      for (std::size_t i = 0; i <= widths.size(); ++i) {
        const float w = i == 0 ? kListIconWidth * m_zoom : widths[i - 1];
        LayoutConstraints constraints;
        constraints.setExactWidth(w);
        const auto size = children()[i]->measure(renderer, constraints);
        const float left = Style::rtl() ? rect.width - x - w : x;
        children()[i]->arrange(renderer, {left, (rect.height - size.height) * 0.5F, w, size.height});
        x += w + kListGap;
        if (i > 0 && i <= m_dividers.size() && m_dividers[i - 1].area) {
          auto& divider = m_dividers[i - 1];
          constexpr float gripWidth = 10.0F;
          const float edge = x - kListGap + 3.0F;
          const float dividerX = Style::rtl() ? rect.width - edge : edge;
          divider.area->arrange(renderer, {dividerX - gripWidth * 0.5F, 0.0F, gripWidth, rect.height});
          divider.rule->arrange(renderer, {gripWidth * 0.5F, rect.height * 0.20F, 1.0F, rect.height * 0.60F});
        }
      }
    }

    float m_zoom;
    const std::optional<Widths>& m_fractions;
    struct Divider {
      InputArea* area{};
      Separator* rule{};
    };
    std::array<Divider, kListColumns.size() - 1> m_dividers{};
  };

  namespace {

    [[nodiscard]] std::string primaryAddress(const net::discovery::DiscoveredDevice& device) {
      if (!device.ipv4Addresses.empty())
        return device.ipv4Addresses.front();
      if (!device.ipv6Addresses.empty())
        return device.ipv6Addresses.front();
      if (!device.hostnames.empty())
        return device.hostnames.front();
      return {};
    }

    [[nodiscard]] std::string destinationSummary(const net::discovery::DiscoveredDevice& device) {
      if (!device.destinations.empty()) {
        const std::size_t n = device.destinations.size();
        return n == 1 ? "1 share" : (std::to_string(n) + " shares");
      }
      if (device.managementUrl.has_value() && !device.managementUrl->empty())
        return "Management UI";
      return {};
    }

    [[nodiscard]] std::string
    computeExplorerSignature(const net::discovery::NetworkDiscoverySnapshot& snapshot, const DeviceLabels& labels) {
      std::string sig;
      for (const auto& d : snapshot.devices) {
        sig += d.id;
        sig.push_back('|');
        sig += presentedDeviceName(d, labels);
        sig.push_back('|');
        sig.push_back(deviceLabelKey(d).empty() ? '0' : '1');
        sig.push_back('|');
        sig += std::to_string(static_cast<int>(d.kind));
        sig.push_back('|');
        sig += d.isGateway ? '1' : '0';
        sig.push_back('|');
        sig += primaryAddress(d);
        sig.push_back('|');
        sig += primaryMacAddress(d);
        sig.push_back('|');
        sig += destinationSummary(d);
        sig.push_back('|');
        sig += adapterBadgeText(d, snapshot.adapters);
        sig.push_back('\n');
      }
      return sig;
    }

    void applySwitcherButtonPalette(Button* btn) {
      if (btn == nullptr)
        return;
      auto palette = Button::defaultPalette(ButtonVariant::Ghost);
      palette.borderWidth = 1.0F;
      palette.normal = {clearColorSpec(), clearColorSpec(), colorSpecFromRole(ColorRole::OnSurfaceVariant)};
      palette.hover = {
          colorSpecFromRole(ColorRole::Hover, 0.45F), clearColorSpec(), colorSpecFromRole(ColorRole::OnSurface)
      };
      palette.selected = Button::ButtonStateColors{
          .bg = colorSpecFromRole(ColorRole::PrimaryContainer, 0.72F),
          .border = colorSpecFromRole(ColorRole::Primary, 0.65F),
          .label = colorSpecFromRole(ColorRole::OnPrimaryContainer),
      };
      btn->setCustomPalette(palette);
    }

    void applyDeviceCardPalette(Button* btn) {
      if (btn == nullptr)
        return;
      auto palette = Button::defaultPalette(ButtonVariant::Ghost);
      palette.borderWidth = 1.0F;
      palette.normal = {
          .bg = colorSpecFromRole(ColorRole::SurfaceContainer, 0.72F),
          .border = colorSpecFromRole(ColorRole::OutlineVariant, 0.32F),
          .label = colorSpecFromRole(ColorRole::OnSurface),
      };
      palette.hover = {
          .bg = colorSpecFromRole(ColorRole::SurfaceContainerHigh, 0.88F),
          .border = colorSpecFromRole(ColorRole::OutlineVariant, 0.55F),
          .label = colorSpecFromRole(ColorRole::OnSurface),
      };
      palette.selected = Button::ButtonStateColors{
          .bg = colorSpecFromRole(ColorRole::SurfaceContainerHigh, 0.94F),
          .border = colorSpecFromRole(ColorRole::Primary, 0.90F),
          .label = colorSpecFromRole(ColorRole::OnSurface),
      };
      btn->setCustomPalette(palette);
    }

    std::unique_ptr<Label> makeSingleLineLabel(
        std::string_view text, float fontSize, ColorRole color, FontWeight weight = FontWeight::Normal
    ) {
      auto label = std::make_unique<Label>();
      label->setText(text);
      label->setFontSize(fontSize);
      label->setFontWeight(weight);
      label->setUseMarkup(false);
      label->setMaxLines(1);
      label->setEllipsize(TextEllipsize::End);
      label->setTextAlign(Style::rtl() ? TextAlign::End : TextAlign::Start);
      label->setColor(colorSpecFromRole(color));
      return label;
    }

  } // namespace

  NetworkExplorerView::NetworkExplorerView(Callbacks callbacks) : m_callbacks(std::move(callbacks)) {
    setDirection(FlexDirection::Vertical);
    setAlign(FlexAlign::Stretch);
    setFillWidth(true);
    setFillHeight(true);
    setFlexGrow(1.0F);
    setPadding(8.0F, 12.0F, 8.0F, 12.0F);
    setGap(8.0F);

    // Top toolbar
    auto toolbar = std::make_unique<Flex>();
    toolbar->setDirection(FlexDirection::Horizontal);
    toolbar->setAlign(FlexAlign::Center);
    toolbar->setGap(8.0F);
    toolbar->setMinHeight(32.0F);

    auto netIcon = std::make_unique<Glyph>();
    netIcon->setGlyph("world");
    netIcon->setGlyphSize(16.0F);
    netIcon->setColor(colorSpecFromRole(ColorRole::Primary));
    toolbar->addChild(std::move(netIcon));

    auto title = std::make_unique<Label>();
    title->setText("Network");
    title->setFontSize(13.5F);
    title->setFontWeight(FontWeight::SemiBold);
    title->setUseMarkup(false);
    title->setColor(colorSpecFromRole(ColorRole::OnSurface));
    toolbar->addChild(std::move(title));

    auto spinner = std::make_unique<Spinner>();
    spinner->setSpinnerSize(14.0F);
    spinner->setVisible(false);
    spinner->setParticipatesInLayout(false);
    m_spinner = static_cast<Spinner*>(toolbar->addChild(std::move(spinner)));

    auto status = std::make_unique<Label>();
    status->setFontSize(11.5F);
    status->setUseMarkup(false);
    status->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
    status->setFlexGrow(1.0F);
    m_statusLabel = static_cast<Label*>(toolbar->addChild(std::move(status)));

    auto switcher = std::make_unique<Flex>();
    switcher->setDirection(FlexDirection::Horizontal);
    switcher->setAlign(FlexAlign::Center);
    switcher->setGap(2.0F);
    switcher->setPadding(2.0F);
    switcher->setStyleRadius(8.0F);
    switcher->setFill(colorSpecFromRole(ColorRole::SurfaceContainer, 0.80F));
    switcher->setBorder(colorSpecFromRole(ColorRole::OutlineVariant, 0.35F), 1.0F);

    auto makeModeBtn = [this](const char* glyph, const char* label, ViewMode mode) {
      auto btn = std::make_unique<Button>();
      btn->setVariant(ButtonVariant::Ghost);
      btn->setGlyph(glyph);
      btn->setText(label);
      btn->setControlHeight(Style::controlHeightSm);
      btn->setStyleRadius(6.0F);
      applySwitcherButtonPalette(btn.get());
      btn->setOnClick([this, mode] { setViewMode(mode); });
      return btn;
    };

    m_mapButton = static_cast<Button*>(switcher->addChild(makeModeBtn("topology-star-3", "Map", ViewMode::Map)));
    m_gridButton = static_cast<Button*>(switcher->addChild(makeModeBtn("layout-grid", "Grid", ViewMode::Grid)));
    m_listButton = static_cast<Button*>(switcher->addChild(makeModeBtn("list", "List", ViewMode::List)));
    toolbar->addChild(std::move(switcher));

    auto refreshBtn = std::make_unique<Button>();
    refreshBtn->setVariant(ButtonVariant::Ghost);
    refreshBtn->setGlyph("refresh");
    refreshBtn->setControlHeight(Style::controlHeightSm);
    refreshBtn->setTooltip("Refresh Network Discovery (F5)");
    refreshBtn->setOnClick([this] {
      if (m_callbacks.onRefresh)
        m_callbacks.onRefresh();
    });
    m_refreshButton = static_cast<Button*>(toolbar->addChild(std::move(refreshBtn)));

    addChild(std::move(toolbar));

    // Map view
    auto mapCanvas = std::make_unique<NetworkRadialCanvas>();
    mapCanvas->setOnDeviceSelected([this](const std::string& id) {
      setSelectedDeviceId(id);
      if (m_callbacks.onDeviceSelected)
        m_callbacks.onDeviceSelected(id);
    });
    mapCanvas->setOnDeviceActivated([this](const std::string& id) {
      if (m_callbacks.onDeviceActivated)
        m_callbacks.onDeviceActivated(id);
    });
    mapCanvas->setOnDeviceContextMenu(m_callbacks.onDeviceContextMenu);
    m_mapCanvas = mapCanvas.get();
    m_mapViewport =
        static_cast<NetworkMapViewport*>(addChild(std::make_unique<NetworkMapViewport>(std::move(mapCanvas))));

    // Grid view
    auto gridScroll = std::make_unique<ScrollView>();
    gridScroll->setFlexGrow(1.0F);
    gridScroll->setViewportPaddingH(4.0F);
    gridScroll->setViewportPaddingV(4.0F);
    gridScroll->setVisible(false);
    gridScroll->setParticipatesInLayout(false);
    gridScroll->content()->setAlign(FlexAlign::Stretch);
    m_gridContent = static_cast<Flex*>(gridScroll->content()->addChild(std::make_unique<NetworkGridCards>()));
    m_gridScroll = static_cast<ScrollView*>(addChild(std::move(gridScroll)));

    // List view
    auto listScroll = std::make_unique<ScrollView>();
    listScroll->setFlexGrow(1.0F);
    listScroll->setViewportPaddingH(4.0F);
    listScroll->setViewportPaddingV(4.0F);
    listScroll->setVisible(false);
    listScroll->setParticipatesInLayout(false);
    m_listContent = listScroll->content();
    m_listContent->setDirection(FlexDirection::Vertical);
    m_listContent->setAlign(FlexAlign::Stretch);
    m_listContent->setGap(1.0F);
    m_listScroll = static_cast<ScrollView*>(addChild(std::move(listScroll)));

    updateToolbarState();
  }

  void NetworkExplorerView::setAnimationManager(AnimationManager* mgr) {
    Flex::setAnimationManager(mgr);
    if (m_spinner != nullptr) {
      m_spinner->setAnimationManager(mgr);
    }
  }

  void NetworkExplorerView::setSnapshot(
      const net::discovery::NetworkDiscoverySnapshot& snapshot, const DeviceLabels& labels
  ) {
    m_snapshot = snapshot;
    m_labels = labels;
    if (!m_selectedDeviceId.empty()) {
      const bool stillPresent =
          std::ranges::any_of(m_snapshot.devices, [this](const auto& d) { return d.id == m_selectedDeviceId; });
      if (!stillPresent) {
        m_selectedDeviceId.clear();
      }
    }

    if (m_mapCanvas != nullptr) {
      m_mapCanvas->setSnapshot(m_snapshot, labels);
      m_mapCanvas->setSelectedDeviceId(m_selectedDeviceId);
    }

    const std::string nextSignature = computeExplorerSignature(m_snapshot, labels);
    if (nextSignature != m_lastStructureSignature
        || (m_gridItems.empty()
            && m_snapshot.devices.empty()
            && m_gridContent != nullptr
            && m_gridContent->children().empty())) {
      m_lastStructureSignature = nextSignature;
      rebuildGridAndList(labels);
    }
    updateToolbarState();
  }

  void NetworkExplorerView::setViewMode(ViewMode mode) {
    if (m_viewMode == mode)
      return;
    m_viewMode = mode;

    const bool isMap = (m_viewMode == ViewMode::Map);
    const bool isGrid = (m_viewMode == ViewMode::Grid);
    const bool isList = (m_viewMode == ViewMode::List);

    m_mapDrag.reset();
    m_listResize.reset();
    m_mapViewport->setVisible(isMap);
    m_mapViewport->setParticipatesInLayout(isMap);
    if (m_gridScroll != nullptr) {
      m_gridScroll->setVisible(isGrid);
      m_gridScroll->setParticipatesInLayout(isGrid);
    }
    if (m_listScroll != nullptr) {
      m_listScroll->setVisible(isList);
      m_listScroll->setParticipatesInLayout(isList);
    }

    updateToolbarState();
    markLayoutDirty();
    markPaintDirty();
  }

  void NetworkExplorerView::setNetworkVisible(bool show) {
    if (!show) {
      m_mapDrag.reset();
      m_listResize.reset();
    }
    setVisible(show);
    setParticipatesInLayout(show);
  }

  void NetworkExplorerView::setZoomLevels(float gridScale, float listScale) {
    gridScale = view_zoom::clamp(gridScale);
    listScale = view_zoom::clamp(listScale);
    if (gridScale == m_gridScale && listScale == m_listScale)
      return;
    m_gridScale = gridScale;
    m_listScale = listScale;
    m_listResize.reset();
    rebuildGridAndList(m_labels);
  }

  bool NetworkExplorerView::handlePointer(const PointerEvent& event, bool control, InputDispatcher& dispatcher) {
    if (!visible())
      return false;
    if (m_viewMode == ViewMode::Map)
      return handleMapPointer(event, dispatcher);
    if (m_viewMode == ViewMode::List && handleListResize(event))
      return true;

    const auto* scroll = m_viewMode == ViewMode::Grid ? m_gridScroll : m_listScroll;
    if (!control
        || event.type != PointerEvent::Type::Axis
        || event.axis != WL_POINTER_AXIS_VERTICAL_SCROLL
        || !scroll->containsScenePoint(static_cast<float>(event.sx), static_cast<float>(event.sy))) {
      return false;
    }
    const double delta = event.axisValue120 != 0 ? event.axisValue120
        : event.axisDiscrete != 0                ? event.axisDiscrete
                                                 : event.axisValue;
    if (delta != 0.0) {
      const bool grid = m_viewMode == ViewMode::Grid;
      const float scale = grid ? m_gridScale : m_listScale;
      const float next = view_zoom::clamp(scale + (delta < 0.0 ? view_zoom::kStep : -view_zoom::kStep));
      if (next != scale) {
        setZoomLevels(grid ? next : m_gridScale, grid ? m_listScale : next);
        if (m_callbacks.onZoomChanged)
          m_callbacks.onZoomChanged(m_viewMode, next);
      }
    }
    return true;
  }

  bool NetworkExplorerView::handleMapPointer(const PointerEvent& event, InputDispatcher& dispatcher) {
    const auto x = static_cast<float>(event.sx);
    const auto y = static_cast<float>(event.sy);
    const bool inMap = m_mapViewport->containsScenePoint(x, y);
    if (event.type == PointerEvent::Type::Axis && inMap && event.axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
      const double delta = event.axisValue120 != 0 ? event.axisValue120
          : event.axisDiscrete != 0                ? event.axisDiscrete
                                                   : event.axisValue;
      if (delta != 0.0) {
        const float oldScale = m_mapViewport->zoom();
        const float newScale = view_zoom::clamp(oldScale + (delta < 0.0 ? view_zoom::kStep : -view_zoom::kStep));
        float localX = 0.0F, localY = 0.0F;
        if (newScale != oldScale && Node::mapFromScene(m_mapViewport, x, y, localX, localY))
          m_mapViewport->zoomAround(newScale, localX, localY);
      }
      return true;
    }

    if (event.type == PointerEvent::Type::Leave) {
      m_mapDrag.reset();
      return false;
    }
    if (event.type == PointerEvent::Type::Button && event.button == BTN_LEFT) {
      if (event.pressed && inMap && !event.touch) {
        m_mapDrag = MapDrag{x, y, m_mapViewport->offsetX(), m_mapViewport->offsetY()};
      } else if (!event.pressed && m_mapDrag) {
        const bool dragged = m_mapDrag->dragging;
        m_mapDrag.reset();
        return dragged;
      }
    }
    if (event.type == PointerEvent::Type::Motion && m_mapDrag) {
      auto& drag = *m_mapDrag;
      const float dx = x - drag.x;
      const float dy = y - drag.y;
      if (!drag.dragging && std::hypot(dx, dy) > 5.0F) {
        drag.dragging = true;
        dispatcher.cancelPointerCapture();
        dispatcher.pointerLeave();
      }
      if (drag.dragging) {
        m_mapViewport->setOffset(drag.offsetX + dx, drag.offsetY + dy);
        return true;
      }
    }
    return false;
  }

  bool NetworkExplorerView::overListDivider(float x, float y) const {
    return m_viewMode == ViewMode::List
        && m_listHeaderColumns
        && (m_listResize.has_value()
            || (m_listScroll->containsScenePoint(x, y) && m_listHeaderColumns->dividerAt(x, y).has_value()));
  }

  bool NetworkExplorerView::handleListResize(const PointerEvent& event) {
    if (!m_listHeaderColumns)
      return false;
    const auto x = static_cast<float>(event.sx);
    const auto y = static_cast<float>(event.sy);
    const bool leftButton = event.type == PointerEvent::Type::Button && event.button == BTN_LEFT;
    if (m_listResize) {
      if (leftButton && !event.pressed) {
        m_listResize.reset();
        return true;
      }
      if (event.type == PointerEvent::Type::Leave) {
        m_listResize.reset();
        return false;
      }
      if (event.type == PointerEvent::Type::Motion) {
        auto widths = m_listResize->startWidths;
        const auto i = m_listResize->column;
        const float pairWidth = widths[i] + widths[i + 1];
        const float minWidth = std::min(pairWidth * 0.5F, 36.0F * m_listScale);
        const float delta = (x - m_listResize->startX) * (Style::rtl() ? -1.0F : 1.0F);
        widths[i] = std::clamp(widths[i] + delta, minWidth, pairWidth - minWidth);
        widths[i + 1] = pairWidth - widths[i];
        const float total = std::accumulate(widths.begin(), widths.end(), 0.0F);
        if (total > 0.0F) {
          for (auto& width : widths)
            width /= total;
          m_listColumnFractions = widths;
          markLayoutDirty();
        }
        return true;
      }
    }
    if (leftButton && event.pressed && m_listScroll->containsScenePoint(x, y)) {
      if (const auto column = m_listHeaderColumns->dividerAt(x, y)) {
        m_listResize = ListResize{*column, x, m_listHeaderColumns->columnWidths()};
        return true;
      }
    }
    return false;
  }

  void NetworkExplorerView::sortList(std::size_t column) {
    m_sortAscending = m_sortColumn != column || !m_sortAscending;
    m_sortColumn = column;
    applyListSort();
    markLayoutDirty();
  }

  void NetworkExplorerView::applyListSort() {
    if (!m_sortColumn)
      return;
    const auto column = *m_sortColumn;
    for (std::size_t i = 0; i < m_listHeaders.size(); ++i) {
      auto* header = m_listHeaders[i];
      auto label = std::string(kListColumns[i]);
      if (i == column)
        label += m_sortAscending ? "  ↑" : "  ↓";
      header->setText(label);
      header->setSelected(i == column);
    }
    std::ranges::stable_sort(m_listItems, [&](const auto& a, const auto& b) {
      const auto& lhs = a.sortKeys[column];
      const auto& rhs = b.sortKeys[column];
      if (lhs.empty() != rhs.empty())
        return !lhs.empty();
      return m_sortAscending ? lhs < rhs : rhs < lhs;
    });
    for (const auto& row : m_listItems)
      m_listContent->addChild(m_listContent->removeChild(row.button));
  }

  void NetworkExplorerView::setSelectedDeviceId(const std::string& deviceId) {
    if (m_selectedDeviceId == deviceId)
      return;
    m_selectedDeviceId = deviceId;
    if (m_mapCanvas != nullptr) {
      m_mapCanvas->setSelectedDeviceId(deviceId);
    }
    updateGridAndListSelectionStyles();
    markPaintDirty();
  }

  void NetworkExplorerView::updateToolbarState() {
    if (m_spinner != nullptr) {
      m_spinner->setVisible(m_snapshot.scanning);
      m_spinner->setParticipatesInLayout(m_snapshot.scanning);
      if (m_snapshot.scanning) {
        m_spinner->start();
      } else {
        m_spinner->stop();
      }
    }

    if (m_statusLabel != nullptr) {
      const std::size_t count = m_snapshot.devices.size();
      std::string text = (count == 1) ? "1 device" : (std::to_string(count) + " devices");
      if (m_snapshot.scanning) {
        text += " • Scanning...";
      }
      m_statusLabel->setText(text);
    }

    if (m_mapButton != nullptr)
      m_mapButton->setSelected(m_viewMode == ViewMode::Map);
    if (m_gridButton != nullptr)
      m_gridButton->setSelected(m_viewMode == ViewMode::Grid);
    if (m_listButton != nullptr)
      m_listButton->setSelected(m_viewMode == ViewMode::List);
  }

  void NetworkExplorerView::handleDeviceClick(const std::string& deviceId) {
    const auto now = std::chrono::steady_clock::now();
    const bool isDoubleClick = (m_lastClickedDeviceId == deviceId) && ((now - m_lastClickTime) <= kDoubleClickWindow);
    m_lastClickedDeviceId = deviceId;
    m_lastClickTime = now;

    setSelectedDeviceId(deviceId);
    if (m_callbacks.onDeviceSelected) {
      m_callbacks.onDeviceSelected(deviceId);
    }
    if (isDoubleClick && m_callbacks.onDeviceActivated) {
      m_callbacks.onDeviceActivated(deviceId);
    }
  }

  void NetworkExplorerView::rebuildGridAndList(const DeviceLabels& labels) {
    if (m_gridContent != nullptr) {
      while (!m_gridContent->children().empty()) {
        m_gridContent->removeChild(m_gridContent->children().back().get());
      }
    }
    if (m_listContent != nullptr) {
      while (!m_listContent->children().empty()) {
        m_listContent->removeChild(m_listContent->children().back().get());
      }
    }
    m_gridItems.clear();
    m_listItems.clear();
    m_listHeaders.fill(nullptr);
    m_listHeaderColumns = nullptr;
    static_cast<NetworkGridCards*>(m_gridContent)->setZoom(m_gridScale);

    if (m_snapshot.devices.empty()) {
      m_listResize.reset();
      auto makeEmpty = [this](Flex* container) {
        if (container == nullptr)
          return;
        auto label = std::make_unique<Label>();
        label->setText(m_snapshot.scanning ? "Scanning local network..." : "No network devices discovered yet");
        label->setFontSize(12.5F);
        label->setUseMarkup(false);
        label->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
        container->addChild(std::move(label));
      };
      makeEmpty(m_gridContent);
      makeEmpty(m_listContent);
      return;
    }

    auto header = std::make_unique<Flex>();
    header->setPadding(0.0F, kListInset, 0.0F, kListInset);
    header->setFill(colorSpecFromRole(ColorRole::SurfaceContainer, 0.72F));
    header->setStyleRadius(Style::radiusSm);
    auto headerColumns = std::make_unique<NetworkListColumns>(m_listScale, m_listColumnFractions);
    m_listHeaderColumns = headerColumns.get();
    headerColumns->addChild(std::make_unique<Flex>());
    for (std::size_t i = 0; i < kListColumns.size(); ++i) {
      auto button = std::make_unique<Button>();
      button->setText(kListColumns[i]);
      button->setVariant(ButtonVariant::Ghost);
      button->setContentAlign(ButtonContentAlign::Start);
      button->setPadding(0.0F);
      button->setControlHeight(kListRowHeight * m_listScale);
      button->setFontSize(Style::fontSizeMini * m_listScale);
      button->setClipChildren(true);
      button->label()->setFlexGrow(1.0F);
      button->label()->setMaxLines(1);
      button->label()->setFontWeight(FontWeight::SemiBold);
      button->label()->setTextAlign(Style::rtl() ? TextAlign::End : TextAlign::Start);
      auto palette = Button::defaultPalette(ButtonVariant::Ghost);
      palette.normal.label = colorSpecFromRole(ColorRole::OnSurfaceVariant);
      palette.selected = Button::ButtonStateColors{
          clearColorSpec(),
          clearColorSpec(),
          colorSpecFromRole(ColorRole::Primary),
      };
      button->setCustomPalette(palette);
      button->useForegroundHover();
      button->setOnClick([this, i] { sortList(i); });
      m_listHeaders[i] = static_cast<Button*>(headerColumns->addChild(std::move(button)));
    }
    headerColumns->addDividers();
    header->addChild(std::move(headerColumns));
    m_listContent->addChild(std::move(header));

    const float gridHeight =
        std::ranges::any_of(m_snapshot.devices, [](const auto& device) { return !primaryMacAddress(device).empty(); })
        ? kGridCardHeightWithMac
        : kGridCardHeight;
    for (const auto& device : m_snapshot.devices) {
      const std::string id = device.id;
      const auto name = presentedDeviceName(device, labels);
      const std::string addr = primaryAddress(device);
      const auto mac = primaryMacAddress(device);
      const std::string badge = adapterBadgeText(device, m_snapshot.adapters);
      const std::string destNote = destinationSummary(device);

      // Grid card
      if (m_gridContent != nullptr) {
        auto cardBtn = std::make_unique<Button>();
        cardBtn->setVariant(ButtonVariant::Ghost);
        cardBtn->setContentAlign(ButtonContentAlign::Start);
        cardBtn->setTooltip(name);
        cardBtn->setPadding(kGridCardPadding * m_gridScale);
        cardBtn->setStyleRadius(10.0F);
        cardBtn->setMinHeight(gridHeight * m_gridScale);
        cardBtn->setMaxHeight(gridHeight * m_gridScale);
        cardBtn->setClipChildren(true);

        auto col = std::make_unique<Flex>();
        col->setDirection(FlexDirection::Vertical);
        col->setAlign(FlexAlign::Stretch);
        col->setJustify(FlexJustify::Center);
        col->setFillWidth(true);
        col->setFlexGrow(1.0F);
        col->setGap(4.0F);

        auto top = std::make_unique<Flex>();
        top->setDirection(FlexDirection::Horizontal);
        top->setAlign(FlexAlign::Center);
        top->setFillWidth(true);
        top->setMinWidth(0.0F);
        top->setGap(8.0F);

        auto icon = std::make_unique<Glyph>();
        icon->setGlyph(deviceKindIcon(device.kind, device.isGateway));
        icon->setGlyphSize(20.0F * m_gridScale);
        icon->setColor(colorSpecFromRole(ColorRole::Primary));
        top->addChild(std::move(icon));

        auto spacer = std::make_unique<Flex>();
        spacer->setFlexGrow(1.0F);
        top->addChild(std::move(spacer));

        auto badgeBox = std::make_unique<Flex>();
        badgeBox->setPadding(2.0F * m_gridScale, 6.0F * m_gridScale);
        badgeBox->setStyleRadius(5.0F);
        badgeBox->setMaxWidth(96.0F * m_gridScale);
        badgeBox->setFill(colorSpecFromRole(ColorRole::SurfaceContainerHighest, 0.72F));
        auto badgeLabel = std::make_unique<Label>();
        badgeLabel->setText(badge);
        badgeLabel->setFontSize(9.5F * m_gridScale);
        badgeLabel->setFontWeight(FontWeight::SemiBold);
        badgeLabel->setUseMarkup(false);
        badgeLabel->setMaxLines(1);
        badgeLabel->setEllipsize(TextEllipsize::End);
        badgeLabel->setMaxWidth(84.0F * m_gridScale);
        badgeLabel->setColor(colorSpecFromRole(ColorRole::OnSurface));
        badgeBox->addChild(std::move(badgeLabel));
        top->addChild(std::move(badgeBox));

        col->addChild(std::move(top));

        auto nameLabel = std::make_unique<Label>();
        nameLabel->setText(name);
        nameLabel->setFontSize(Style::fontSizeCaption * m_gridScale);
        nameLabel->setFontWeight(FontWeight::SemiBold);
        nameLabel->setUseMarkup(false);
        nameLabel->setMaxLines(1);
        nameLabel->setEllipsize(TextEllipsize::End);
        nameLabel->setColor(colorSpecFromRole(ColorRole::OnSurface));
        col->addChild(std::move(nameLabel));

        std::string sub = addr;
        if (!destNote.empty()) {
          if (!sub.empty())
            sub += " • ";
          sub += destNote;
        }
        if (sub.empty())
          sub = deviceKindLabel(device.kind);
        auto subLabel = std::make_unique<Label>();
        subLabel->setText(sub);
        subLabel->setFontSize(11.0F * m_gridScale);
        subLabel->setUseMarkup(false);
        subLabel->setMaxLines(1);
        subLabel->setEllipsize(TextEllipsize::End);
        subLabel->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
        col->addChild(std::move(subLabel));
        if (!mac.empty())
          col->addChild(makeSingleLineLabel(mac, Style::fontSizeMini * m_gridScale, ColorRole::OnSurfaceVariant));

        cardBtn->addChild(std::move(col));
        applyDeviceCardPalette(cardBtn.get());
        cardBtn->setOnClick([this, id] { handleDeviceClick(id); });
        if (m_callbacks.onDeviceContextMenu && !deviceLabelKey(device).empty()) {
          cardBtn->setOnRightClickWithPointer([this, id](float x, float y, std::uint32_t, std::uint32_t) {
            m_callbacks.onDeviceContextMenu(id, x, y);
          });
        }
        auto* raw = static_cast<Button*>(m_gridContent->addChild(std::move(cardBtn)));
        m_gridItems.push_back(DeviceRowItem{.deviceId = id, .button = raw});
      }

      // List row
      if (m_listContent != nullptr) {
        auto rowBtn = std::make_unique<Button>();
        rowBtn->setVariant(ButtonVariant::Ghost);
        rowBtn->setFillWidth(true);
        rowBtn->setContentAlign(ButtonContentAlign::Start);
        rowBtn->setTooltip(name);
        rowBtn->setPadding(0.0F, kListInset, 0.0F, kListInset);
        rowBtn->setStyleRadius(Style::radiusSm);
        rowBtn->setMinHeight(kListRowHeight * m_listScale);
        rowBtn->setMaxHeight(kListRowHeight * m_listScale);
        rowBtn->setClipChildren(true);

        auto row = std::make_unique<NetworkListColumns>(m_listScale, m_listColumnFractions);
        auto icon = std::make_unique<Glyph>();
        icon->setGlyph(deviceKindIcon(device.kind, device.isGateway));
        icon->setGlyphSize(16.0F * m_listScale);
        icon->setColor(colorSpecFromRole(ColorRole::Primary));
        row->addChild(std::move(icon));

        const std::array<std::string_view, 6> values{name, addr, mac, deviceKindLabel(device.kind), destNote, badge};
        std::array<std::string, 6> sortKeys;
        for (std::size_t i = 0; i < values.size(); ++i) {
          const auto value = values[i];
          const float fontSize = i == 0 ? Style::fontSizeCaption : Style::fontSizeMini;
          const auto color = i == 0 ? ColorRole::OnSurface : ColorRole::OnSurfaceVariant;
          row->addChild(makeSingleLineLabel(value.empty() ? "—" : value, fontSize * m_listScale, color));
          if (!value.empty())
            sortKeys[i] = fileSortKey(std::string(value));
        }

        rowBtn->addChild(std::move(row));
        auto palette = Button::defaultPalette(ButtonVariant::Ghost);
        palette.hover.bg = colorSpecFromRole(ColorRole::Hover);
        palette.selected = Button::ButtonStateColors{
            .bg = colorSpecFromRole(ColorRole::PrimaryContainer, 0.65F),
            .border = clearColorSpec(),
            .label = colorSpecFromRole(ColorRole::OnSurface),
        };
        rowBtn->setCustomPalette(palette);
        rowBtn->setOnClick([this, id] { handleDeviceClick(id); });
        if (m_callbacks.onDeviceContextMenu && !deviceLabelKey(device).empty()) {
          rowBtn->setOnRightClickWithPointer([this, id](float x, float y, std::uint32_t, std::uint32_t) {
            m_callbacks.onDeviceContextMenu(id, x, y);
          });
        }
        auto* raw = static_cast<Button*>(m_listContent->addChild(std::move(rowBtn)));
        m_listItems.push_back(DeviceRowItem{.deviceId = id, .button = raw, .sortKeys = std::move(sortKeys)});
      }
    }

    applyListSort();
    updateGridAndListSelectionStyles();
  }

  void NetworkExplorerView::updateGridAndListSelectionStyles() {
    auto applyStyles = [this](const std::vector<DeviceRowItem>& items) {
      for (const auto& item : items) {
        if (item.button == nullptr)
          continue;
        item.button->setSelected(item.deviceId == m_selectedDeviceId);
      }
    };
    applyStyles(m_gridItems);
    applyStyles(m_listItems);
  }

} // namespace filemanager::network

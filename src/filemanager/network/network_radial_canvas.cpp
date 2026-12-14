#include "filemanager/network/network_radial_canvas.h"

#include "filemanager/network/network_device_interaction.h"

#include <algorithm>
#include <cairo/cairo.h>
#include <cmath>
#include <memory>
#include <render/core/renderer.h>
#include <render/scene/image_node.h>
#include <ui/controls/button.h>
#include <ui/controls/glyph.h>
#include <ui/controls/label.h>
#include <ui/palette.h>
#include <ui/style.h>

namespace filemanager::network {

  namespace {

    constexpr float kCanvasMinWidth = 420.0F;
    constexpr float kCanvasMinHeight = 360.0F;
    constexpr float kHubWidth = 108.0F;
    constexpr float kHubHeight = 64.0F;
    constexpr float kDeviceNodeMaxWidth = 300.0F;
    constexpr float kDeviceNodeMaxHeight = 68.0F;
    constexpr float kDeviceNodeMaxHeightWithMac = 84.0F;
    constexpr float kCardPaddingX = 10.0F;
    constexpr float kTitleGap = 6.0F;
    constexpr float kMetadataGap = 5.0F;
    constexpr float kBadgePaddingX = 5.0F;
    constexpr float kCardInset = 8.0F;
    constexpr auto kDoubleClickWindow = std::chrono::milliseconds(420);

    [[nodiscard]] ColorSpec spokeColorForStyle(ConnectionStyle style) {
      switch (style) {
      case ConnectionStyle::Ethernet:
        return colorSpecFromRole(ColorRole::Primary, 0.56F);
      case ConnectionStyle::Wireless:
        return colorSpecFromRole(ColorRole::Secondary, 0.58F);
      case ConnectionStyle::Virtual:
        return colorSpecFromRole(ColorRole::OnSurfaceVariant, 0.36F);
      case ConnectionStyle::Mixed:
        return colorSpecFromRole(ColorRole::Primary, 0.72F);
      case ConnectionStyle::Unknown:
        break;
      }
      return colorSpecFromRole(ColorRole::OnSurfaceVariant, 0.40F);
    }

    [[nodiscard]] ColorSpec badgeColorForStyle(ConnectionStyle style) {
      switch (style) {
      case ConnectionStyle::Ethernet:
        return colorSpecFromRole(ColorRole::PrimaryContainer, 0.55F);
      case ConnectionStyle::Wireless:
        return colorSpecFromRole(ColorRole::SecondaryContainer, 0.55F);
      case ConnectionStyle::Virtual:
        return colorSpecFromRole(ColorRole::SurfaceContainerHighest, 0.72F);
      case ConnectionStyle::Mixed:
        return colorSpecFromRole(ColorRole::PrimaryContainer, 0.68F);
      case ConnectionStyle::Unknown:
        break;
      }
      return colorSpecFromRole(ColorRole::SurfaceContainerHigh, 0.65F);
    }

    void applyMapCardPalette(Button& button, ConnectionStyle connStyle, float zoom) {
      auto palette = Button::defaultPalette(ButtonVariant::Ghost);
      palette.borderWidth = zoom;
      palette.normal = {
          .bg = colorSpecFromRole(ColorRole::SurfaceContainer, 0.90F),
          .border = spokeColorForStyle(connStyle),
          .label = colorSpecFromRole(ColorRole::OnSurface),
      };
      palette.hover = {
          .bg = colorSpecFromRole(ColorRole::SurfaceContainerHigh, 0.95F),
          .border = spokeColorForStyle(connStyle),
          .label = colorSpecFromRole(ColorRole::OnSurface),
      };
      palette.selected = Button::ButtonStateColors{
          .bg = colorSpecFromRole(ColorRole::SurfaceContainerHigh, 0.97F),
          .border = colorSpecFromRole(ColorRole::Primary, 0.95F),
          .label = colorSpecFromRole(ColorRole::OnSurface),
      };
      button.setCustomPalette(palette);
    }

    [[nodiscard]] LayoutRect scaledRect(const LayoutRect& rect, float zoom) {
      return {rect.x * zoom, rect.y * zoom, rect.width * zoom, rect.height * zoom};
    }

    [[nodiscard]] std::string primaryAddressLabel(const net::discovery::DiscoveredDevice& device) {
      if (!device.ipv4Addresses.empty())
        return device.ipv4Addresses.front();
      if (!device.ipv6Addresses.empty())
        return device.ipv6Addresses.front();
      if (!device.hostnames.empty())
        return device.hostnames.front();
      return {};
    }

    [[nodiscard]] std::string computeCanvasSignature(
        const net::discovery::NetworkDiscoverySnapshot& snapshot,
        const DeviceLabels& labels
    ) {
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
        sig += primaryAddressLabel(d);
        sig.push_back('|');
        sig += primaryMacAddress(d);
        sig.push_back('|');
        sig += adapterBadgeText(d, snapshot.adapters);
        sig.push_back('\n');
      }
      return sig;
    }

  } // namespace

  NetworkRadialCanvas::NetworkRadialCanvas() {
    setFillWidth(true);
    setFillHeight(true);
    setFlexGrow(1.0F);
    setClipChildren(true);

    auto backdrop = std::make_unique<ImageNode>();
    backdrop->setFitMode(ImageFitMode::Stretch);
    backdrop->setHitTestVisible(false);
    m_backdrop = static_cast<ImageNode*>(addChild(std::move(backdrop)));

    auto hub = std::make_unique<Flex>();
    hub->setDirection(FlexDirection::Vertical);
    hub->setAlign(FlexAlign::Center);
    hub->setJustify(FlexJustify::Center);
    hub->setFill(colorSpecFromRole(ColorRole::SurfaceContainerHigh, 0.96F));
    hub->setClipChildren(true);

    auto hubIcon = std::make_unique<Glyph>();
    hubIcon->setGlyph("device-desktop");
    hubIcon->setColor(colorSpecFromRole(ColorRole::Primary));
    m_hubIcon = static_cast<Glyph*>(hub->addChild(std::move(hubIcon)));

    auto hubLabel = std::make_unique<Label>();
    hubLabel->setText(localHostDisplayName());
    hubLabel->setFontWeight(FontWeight::SemiBold);
    hubLabel->setUseMarkup(false);
    hubLabel->setMaxLines(1);
    hubLabel->setEllipsize(TextEllipsize::End);
    hubLabel->setColor(colorSpecFromRole(ColorRole::OnSurface));
    m_hubLabel = static_cast<Label*>(hub->addChild(std::move(hubLabel)));

    m_hubCard = static_cast<Flex*>(addChild(std::move(hub)));
    updateZoomMetrics();
  }

  NetworkRadialCanvas::~NetworkRadialCanvas() {
    if (m_textures != nullptr && m_backdropTexture.id != 0) {
      m_textures->unload(m_backdropTexture);
      m_textures = nullptr;
    }
  }

  void NetworkRadialCanvas::setOnDeviceSelected(DeviceCallback cb) {
    m_onDeviceSelected = std::move(cb);
  }

  void NetworkRadialCanvas::setOnDeviceActivated(DeviceCallback cb) {
    m_onDeviceActivated = std::move(cb);
  }

  void NetworkRadialCanvas::setOnDeviceContextMenu(DeviceContextCallback cb) {
    m_onDeviceContextMenu = std::move(cb);
  }

  void NetworkRadialCanvas::setSnapshot(
      const net::discovery::NetworkDiscoverySnapshot& snapshot,
      const DeviceLabels& labels
  ) {
    const std::string nextSignature = computeCanvasSignature(snapshot, labels);
    if (nextSignature == m_lastStructureSignature) {
      m_devices = snapshot.devices;
      m_adapters = snapshot.adapters;
      return;
    }

    m_lastStructureSignature = nextSignature;
    m_devices = snapshot.devices;
    m_adapters = snapshot.adapters;
    m_backdropDirty = true;

    if (!m_selectedDeviceId.empty()) {
      const bool stillPresent = std::ranges::any_of(m_devices, [this](const auto& d) {
        return d.id == m_selectedDeviceId;
      });
      if (!stillPresent) {
        m_selectedDeviceId.clear();
      }
    }

    rebuildDeviceNodes(labels);
    markLayoutDirty();
    markPaintDirty();
  }

  void NetworkRadialCanvas::setSelectedDeviceId(const std::string& deviceId) {
    if (m_selectedDeviceId == deviceId)
      return;
    m_selectedDeviceId = deviceId;
    updateNodeSelectionStyles();
    markPaintDirty();
  }

  void NetworkRadialCanvas::rebuildDeviceNodes(const DeviceLabels& labels) {
    for (const auto& item : m_deviceNodes) {
      if (item.button != nullptr) {
        removeChild(item.button);
      }
    }
    m_deviceNodes.clear();
    m_deviceNodes.reserve(m_devices.size());

    for (const auto& device : m_devices) {
      auto btn = std::make_unique<Button>();
      btn->setVariant(ButtonVariant::Ghost);
      btn->setClipChildren(true);

      auto col = std::make_unique<Flex>();
      col->setDirection(FlexDirection::Vertical);
      col->setAlign(FlexAlign::Start);

      auto topRow = std::make_unique<Flex>();
      topRow->setDirection(FlexDirection::Horizontal);
      topRow->setAlign(FlexAlign::Center);

      auto icon = std::make_unique<Glyph>();
      icon->setGlyph(deviceKindIcon(device.kind, device.isGateway));
      icon->setColor(colorSpecFromRole(ColorRole::Primary));
      auto* cardIcon = static_cast<Glyph*>(topRow->addChild(std::move(icon)));

      auto nameLabel = std::make_unique<Label>();
      const auto name = presentedDeviceName(device, labels);
      nameLabel->setText(name);
      nameLabel->setFontWeight(FontWeight::SemiBold);
      nameLabel->setUseMarkup(false);
      nameLabel->setMaxLines(1);
      nameLabel->setEllipsize(TextEllipsize::End);
      nameLabel->setColor(colorSpecFromRole(ColorRole::OnSurface));
      btn->setTooltip(nameLabel->text());
      auto* cardName = static_cast<Label*>(topRow->addChild(std::move(nameLabel)));

      auto* cardTitleRow = static_cast<Flex*>(col->addChild(std::move(topRow)));

      auto metaRow = std::make_unique<Flex>();
      metaRow->setDirection(FlexDirection::Horizontal);
      metaRow->setAlign(FlexAlign::Center);

      const std::string addr = primaryAddressLabel(device);
      Label* cardAddress = nullptr;
      if (!addr.empty() && addr != name) {
        auto addrLabel = std::make_unique<Label>();
        addrLabel->setText(addr);
        addrLabel->setUseMarkup(false);
        addrLabel->setMaxLines(1);
        addrLabel->setEllipsize(TextEllipsize::End);
        addrLabel->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
        cardAddress = static_cast<Label*>(metaRow->addChild(std::move(addrLabel)));
      }

      const ConnectionStyle connStyle = connectionStyleForDevice(device, m_adapters);
      auto badge = std::make_unique<Flex>();
      badge->setFill(badgeColorForStyle(connStyle));
      auto badgeText = std::make_unique<Label>();
      badgeText->setText(adapterBadgeText(device, m_adapters));
      badgeText->setFontWeight(FontWeight::SemiBold);
      badgeText->setUseMarkup(false);
      badgeText->setMaxLines(1);
      badgeText->setEllipsize(TextEllipsize::End);
      badgeText->setColor(colorSpecFromRole(ColorRole::OnSurface));
      auto* cardBadgeText = static_cast<Label*>(badge->addChild(std::move(badgeText)));
      auto* cardBadge = static_cast<Flex*>(metaRow->addChild(std::move(badge)));

      auto* cardMetadataRow = static_cast<Flex*>(col->addChild(std::move(metaRow)));
      Label* cardMac = nullptr;
      if (const auto mac = primaryMacAddress(device); !mac.empty()) {
        auto macLabel = std::make_unique<Label>();
        macLabel->setText(mac);
        macLabel->setUseMarkup(false);
        macLabel->setMaxLines(1);
        macLabel->setEllipsize(TextEllipsize::End);
        macLabel->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
        cardMac = static_cast<Label*>(col->addChild(std::move(macLabel)));
      }
      auto* cardContent = static_cast<Flex*>(btn->addChild(std::move(col)));

      const std::string deviceId = device.id;
      btn->setOnClick([this, deviceId] {
        const auto now = std::chrono::steady_clock::now();
        const bool isDoubleClick =
            (m_lastClickedDeviceId == deviceId) && ((now - m_lastClickTime) <= kDoubleClickWindow);
        m_lastClickedDeviceId = deviceId;
        m_lastClickTime = now;

        setSelectedDeviceId(deviceId);
        if (m_onDeviceSelected) {
          m_onDeviceSelected(deviceId);
        }
        if (isDoubleClick && m_onDeviceActivated) {
          m_onDeviceActivated(deviceId);
        }
      });

      if (m_onDeviceContextMenu && !deviceLabelKey(device).empty()) {
        btn->setOnRightClickWithPointer([this,
                                         deviceId](float x, float y, std::uint32_t, std::uint32_t) {
          m_onDeviceContextMenu(deviceId, x, y);
        });
      }

      auto* rawBtn = static_cast<Button*>(addChild(std::move(btn)));
      m_deviceNodes.push_back(
          DeviceNodeItem{
              .deviceId = deviceId,
              .button = rawBtn,
              .content = cardContent,
              .titleRow = cardTitleRow,
              .metadataRow = cardMetadataRow,
              .icon = cardIcon,
              .name = cardName,
              .address = cardAddress,
              .mac = cardMac,
              .badge = cardBadge,
              .badgeText = cardBadgeText,
              .connectionStyle = connStyle,
          }
      );
    }

    updateZoomMetrics();
    updateNodeSelectionStyles();
  }

  void NetworkRadialCanvas::setMapZoom(float zoom) {
    if (m_zoom == zoom)
      return;
    m_zoom = zoom;
    updateZoomMetrics();
    m_backdropDirty = true;
    markLayoutDirty();
  }

  void NetworkRadialCanvas::updateZoomMetrics() {
    // Font sizes change in layout units, so the renderer rasterizes text and
    // glyphs at their displayed size instead of resampling their original textures.
    const float z = m_zoom;
    m_hubCard->setGap(2.0F * z);
    m_hubCard->setPadding(8.0F * z, 12.0F * z, 8.0F * z, 12.0F * z);
    m_hubCard->setStyleRadius(14.0F * z);
    m_hubCard->setBorder(colorSpecFromRole(ColorRole::Primary, 0.72F), 1.5F * z);
    m_hubCard->setMinWidth(kHubWidth * z);
    m_hubCard->setMinHeight(kHubHeight * z);
    m_hubIcon->setGlyphSize(18.0F * z);
    m_hubLabel->setFontSize(12.0F * z);
    m_hubLabel->setMaxWidth((kHubWidth - 24.0F) * z);

    for (const auto& card : m_deviceNodes) {
      card.button->setPadding(6.0F * z, kCardPaddingX * z, 6.0F * z, kCardPaddingX * z);
      card.button->setStyleRadius(10.0F * z);
      card.button->setMaxWidth(kDeviceNodeMaxWidth * z);
      applyMapCardPalette(*card.button, card.connectionStyle, z);
      card.content->setGap(2.0F * z);
      card.titleRow->setGap(kTitleGap * z);
      card.metadataRow->setGap(kMetadataGap * z);
      card.icon->setGlyphSize(14.0F * z);
      card.name->setFontSize(12.0F * z);
      if (card.address)
        card.address->setFontSize(10.5F * z);
      if (card.mac)
        card.mac->setFontSize(10.5F * z);
      card.badge->setPadding(1.0F * z, kBadgePaddingX * z, 1.0F * z, kBadgePaddingX * z);
      card.badge->setStyleRadius(5.0F * z);
      card.badgeText->setFontSize(9.5F * z);
    }
  }

  void NetworkRadialCanvas::updateNodeSelectionStyles() {
    for (std::size_t i = 0; i < m_deviceNodes.size() && i < m_devices.size(); ++i) {
      auto* btn = m_deviceNodes[i].button;
      if (btn == nullptr)
        continue;
      btn->setSelected(m_deviceNodes[i].deviceId == m_selectedDeviceId);
    }
  }

  LayoutSize
  NetworkRadialCanvas::doMeasure(Renderer& /*renderer*/, const LayoutConstraints& constraints) {
    const float w =
        constraints.hasMaxWidth ? std::max(constraints.maxWidth, kCanvasMinWidth) : kCanvasMinWidth;
    const float h = constraints.hasMaxHeight ? std::max(constraints.maxHeight, kCanvasMinHeight)
                                             : kCanvasMinHeight;
    return constraints.constrain({w, h});
  }

  void NetworkRadialCanvas::doArrange(Renderer& renderer, const LayoutRect& rect) {
    setPosition(rect.x, rect.y);
    setSizeFromLayout(rect.width, rect.height);
    const float w = std::max(rect.width, 1.0F);
    const float h = std::max(rect.height, 1.0F);

    // Keep the original radial positions and collision rules in map coordinates.
    const float z = m_zoom;
    const float mapWidth = w / z;
    const float mapHeight = h / z;
    auto layout = computeRadialLayout(m_devices, m_adapters, mapWidth, mapHeight);

    const LayoutSize hubSize = m_hubCard->measure(renderer, LayoutConstraints::available(w, h));
    const float hubWidth = hubSize.width / z;
    const float hubHeight = hubSize.height / z;
    const float hx = std::clamp(
        layout.centerX - hubWidth * 0.5F,
        4.0F,
        std::max(4.0F, mapWidth - hubWidth - 4.0F)
    );
    const float hy = std::clamp(
        layout.centerY - hubHeight * 0.5F,
        4.0F,
        std::max(4.0F, mapHeight - hubHeight - 4.0F)
    );
    const LayoutRect hubBounds{hx, hy, hubWidth, hubHeight};
    m_hubCard->arrange(renderer, scaledRect(hubBounds, z));

    const float preferredMaxWidth = std::clamp(mapWidth * 0.48F, 176.0F, kDeviceNodeMaxWidth);
    const float cardMaxWidth =
        std::max(1.0F, std::min(mapWidth - 2.0F * kCardInset, preferredMaxWidth)) * z;
    const float contentMaxWidth = std::max(z, cardMaxWidth - 2.0F * kCardPaddingX * z);
    std::vector<LayoutRect> cardBounds;
    cardBounds.reserve(layout.nodes.size());
    for (std::size_t i = 0; i < m_deviceNodes.size() && i < layout.nodes.size(); ++i) {
      const auto& card = m_deviceNodes[i];
      const auto& placement = layout.nodes[i];

      card.icon->measure(renderer);
      card.name->setMaxWidth(std::max(z, contentMaxWidth - card.icon->width() - kTitleGap * z));
      const float badgeBudget = card.address ? contentMaxWidth * 0.5F : contentMaxWidth;
      card.badgeText->setMaxWidth(std::max(z, badgeBudget - 2.0F * kBadgePaddingX * z));
      if (card.address) {
        const auto badgeSize = card.badge->measure(renderer, {});
        card.address->setMaxWidth(
            std::max(z, contentMaxWidth - badgeSize.width - kMetadataGap * z)
        );
      }
      if (card.mac)
        card.mac->setMaxWidth(contentMaxWidth);
      const float maxHeight = card.mac ? kDeviceNodeMaxHeightWithMac : kDeviceNodeMaxHeight;
      const auto nodeSize =
          card.button->measure(renderer, LayoutConstraints::available(cardMaxWidth, maxHeight * z));
      const float nodeWidth = nodeSize.width / z;
      const float nodeHeight = nodeSize.height / z;
      const float nx = std::clamp(
          placement.x - nodeWidth * 0.5F,
          kCardInset,
          std::max(kCardInset, mapWidth - nodeWidth - kCardInset)
      );
      const float ny = std::clamp(
          placement.y - nodeHeight * 0.5F,
          kCardInset,
          std::max(kCardInset, mapHeight - nodeHeight - kCardInset)
      );
      cardBounds.push_back({nx, ny, nodeWidth, nodeHeight});
    }

    avoidRadialCardCollisions(cardBounds, hubBounds, mapWidth, mapHeight);
    for (std::size_t i = 0; i < cardBounds.size(); ++i) {
      const auto bounds = scaledRect(cardBounds[i], z);
      layout.nodes[i].x = bounds.x + bounds.width * 0.5F;
      layout.nodes[i].y = bounds.y + bounds.height * 0.5F;
      m_deviceNodes[i].button->arrange(renderer, bounds);
    }
    layout.centerX *= z;
    layout.centerY *= z;
    for (auto& radius : layout.ringRadii)
      radius *= z;

    ensureBackdropTexture(renderer, w, h, layout);
    if (m_backdrop != nullptr) {
      (void)m_backdrop->measure(renderer, LayoutConstraints::exact(w, h));
      m_backdrop->arrange(renderer, LayoutRect{0.0F, 0.0F, w, h});
    }
  }

  void NetworkRadialCanvas::doInvalidateGpuResources(Renderer& renderer) {
    if (m_textures != nullptr && m_backdropTexture.id != 0) {
      m_textures->unload(m_backdropTexture);
    }
    m_textures = &renderer.textureManager();
    m_backdropTexture = {};
    m_backdropDirty = true;
    if (m_backdrop != nullptr) {
      m_backdrop->setTextureId({});
    }
  }

  void NetworkRadialCanvas::ensureBackdropTexture(
      Renderer& renderer,
      float width,
      float height,
      const RadialLayoutResult& layout
  ) {
    auto& textures = renderer.textureManager();
    if (m_textures != &textures) {
      if (m_textures != nullptr && m_backdropTexture.id != 0) {
        m_textures->unload(m_backdropTexture);
      }
      m_textures = &textures;
      m_backdropTexture = {};
      m_backdropDirty = true;
    }

    const float scale = std::max(renderer.renderScale(), 1.0F);
    const int pixelWidth = static_cast<int>(std::clamp(std::ceil(width * scale), 1.0F, 4096.0F));
    const int pixelHeight = static_cast<int>(std::clamp(std::ceil(height * scale), 1.0F, 4096.0F));

    const bool sizeChanged = std::abs(width - m_lastBackdropWidth) > 0.5F
        || std::abs(height - m_lastBackdropHeight) > 0.5F
        || pixelWidth != m_backdropTexture.width
        || pixelHeight != m_backdropTexture.height;
    if (!m_backdropDirty && !sizeChanged)
      return;

    if (!rasterizeBackdrop(pixelWidth, pixelHeight, width, height, layout))
      return;

    if (!textures.replace(
            m_backdropTexture,
            m_pixels.data(),
            pixelWidth,
            pixelHeight,
            TextureDataFormat::Rgba
        ))
      return;

    if (m_backdrop != nullptr) {
      m_backdrop->setTextureId(m_backdropTexture.id);
      m_backdrop->setTextureSize(pixelWidth, pixelHeight);
    }
    m_lastBackdropWidth = width;
    m_lastBackdropHeight = height;
    m_backdropDirty = false;
  }

  bool NetworkRadialCanvas::rasterizeBackdrop(
      int pixelWidth,
      int pixelHeight,
      float logicalWidth,
      float logicalHeight,
      const RadialLayoutResult& layout
  ) {
    const auto surface = std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)>(
        cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pixelWidth, pixelHeight),
        cairo_surface_destroy
    );
    const auto context = std::unique_ptr<cairo_t, decltype(&cairo_destroy)>(
        cairo_create(surface.get()),
        cairo_destroy
    );
    auto* cr = context.get();

    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.0);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    const double scaleX = static_cast<double>(pixelWidth) / static_cast<double>(logicalWidth);
    const double scaleY = static_cast<double>(pixelHeight) / static_cast<double>(logicalHeight);
    cairo_scale(cr, scaleX, scaleY);

    const Color ringColor = colorForRole(ColorRole::OnSurfaceVariant, 0.14F);
    cairo_set_line_width(cr, m_zoom);
    for (std::size_t i = 0; i < layout.ringRadii.size(); ++i) {
      const double alphaScale = (i == 0) ? 1.0 : 0.75;
      cairo_set_source_rgba(
          cr,
          static_cast<double>(ringColor.r),
          static_cast<double>(ringColor.g),
          static_cast<double>(ringColor.b),
          static_cast<double>(ringColor.a) * alphaScale
      );
      const double dashes[2] = {4.0 * m_zoom, 5.0 * m_zoom};
      cairo_set_dash(cr, dashes, 2, 0.0);
      cairo_arc(
          cr,
          static_cast<double>(layout.centerX),
          static_cast<double>(layout.centerY),
          static_cast<double>(layout.ringRadii[i]),
          0.0,
          2.0 * M_PI
      );
      cairo_stroke(cr);
    }
    cairo_set_dash(cr, nullptr, 0, 0.0);

    // Draw connection spokes styled by adapter kind.
    for (const auto& node : layout.nodes) {
      const Color spoke = resolveColorSpec(spokeColorForStyle(node.connectionStyle));
      cairo_set_source_rgba(
          cr,
          static_cast<double>(spoke.r),
          static_cast<double>(spoke.g),
          static_cast<double>(spoke.b),
          static_cast<double>(spoke.a)
      );
      cairo_set_line_width(
          cr,
          (node.connectionStyle == ConnectionStyle::Mixed ? 1.8 : 1.3) * m_zoom
      );

      if (node.connectionStyle == ConnectionStyle::Wireless) {
        const double dashes[2] = {6.0 * m_zoom, 4.0 * m_zoom};
        cairo_set_dash(cr, dashes, 2, 0.0);
      } else if (node.connectionStyle == ConnectionStyle::Virtual) {
        const double dashes[2] = {2.5 * m_zoom, 4.0 * m_zoom};
        cairo_set_dash(cr, dashes, 2, 0.0);
      } else {
        cairo_set_dash(cr, nullptr, 0, 0.0);
      }

      cairo_move_to(cr, static_cast<double>(layout.centerX), static_cast<double>(layout.centerY));
      cairo_line_to(cr, static_cast<double>(node.x), static_cast<double>(node.y));
      cairo_stroke(cr);
    }
    cairo_set_dash(cr, nullptr, 0, 0.0);

    if (cairo_status(cr) != CAIRO_STATUS_SUCCESS)
      return false;

    cairo_surface_flush(surface.get());
    const auto* data = cairo_image_surface_get_data(surface.get());
    const int stride = cairo_image_surface_get_stride(surface.get());
    m_pixels.resize(
        static_cast<std::size_t>(pixelWidth) * static_cast<std::size_t>(pixelHeight) * 4
    );

    std::size_t idx = 0;
    for (int y = 0; y < pixelHeight; ++y) {
      const auto* row = reinterpret_cast<const std::uint32_t*>(data + y * stride);
      for (int x = 0; x < pixelWidth; ++x) {
        const std::uint32_t pixel = row[x];
        m_pixels[idx++] = static_cast<std::uint8_t>(pixel >> 16);
        m_pixels[idx++] = static_cast<std::uint8_t>(pixel >> 8);
        m_pixels[idx++] = static_cast<std::uint8_t>(pixel);
        m_pixels[idx++] = static_cast<std::uint8_t>(pixel >> 24);
      }
    }
    return true;
  }

} // namespace filemanager::network

#include "filemanager/network/network_device_interaction.h"
#include "filemanager/network/network_device_presentation.h"
#include "filemanager/network/network_explorer_view.h"
#include "filemanager/network/network_radial_canvas.h"
#include "filemanager/network/network_radial_layout.h"
#include "render/core/renderer.h"
#include "render/core/texture_manager.h"
#include "render/scene/input_area.h"
#include "render/scene/input_dispatcher.h"
#include "ui/controls/button.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"
#include "wayland/wayland_seat.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <linux/input-event-codes.h>
#include <vector>
#include <wayland-client-protocol.h>

using filemanager::network::adapterBadgeText;
using filemanager::network::canBrowseSmbShares;
using filemanager::network::classifyDeviceForPresentation;
using filemanager::network::computeRadialLayout;
using filemanager::network::ConnectionStyle;
using filemanager::network::connectionStyleForDevice;
using filemanager::network::decideDeviceActivation;
using filemanager::network::DeviceActivationAction;
using filemanager::network::isLocalHostDevice;
using filemanager::network::localHostDisplayName;
using filemanager::network::looksLikeUuidOrHexIdentifier;
using filemanager::network::prepareSnapshotForPresentation;
using filemanager::network::resolveDisplayName;
using filemanager::network::resolveManagementUrlForPresentation;

namespace {

  class StubTextures final : public TextureManager {
  public:
    TextureHandle loadFromFile(const std::string&, int, bool) override { return {}; }
    TextureHandle loadFromEncodedBytes(const std::uint8_t*, std::size_t, bool) override {
      return {};
    }
    TextureHandle loadFromRgba(const std::uint8_t*, int, int, bool) override { return {}; }
    TextureHandle
    loadFromRaw(const std::uint8_t*, std::size_t, int, int, int, PixmapFormat, bool) override {
      return {};
    }
    TextureHandle
    loadFromPixels(const std::uint8_t*, int, int, TextureDataFormat, TextureFilter, bool) override {
      return {};
    }
    TextureHandle createEmpty(int, int, TextureDataFormat, TextureFilter) override { return {}; }
    bool replace(
        TextureHandle&,
        const std::uint8_t*,
        int,
        int,
        TextureDataFormat,
        TextureFilter,
        bool
    ) override {
      return false;
    }
    bool updateSubImage(
        TextureHandle&,
        const std::uint8_t*,
        int,
        int,
        int,
        int,
        TextureDataFormat
    ) override {
      return false;
    }
    void unload(TextureHandle&) override {}
    void cleanup() override {}
    void abandonGpuResources() noexcept override {}
    void probeExtensions() override {}
  };

  class StubRenderer final : public Renderer {
  public:
    TextMetrics measureText(
        std::string_view text,
        float size,
        const TextFont&,
        float maxWidth,
        int,
        TextAlign,
        TextEllipsize,
        bool
    ) override {
      const float natural = static_cast<float>(text.size()) * size * 0.5F;
      const float width = maxWidth > 0.0F ? std::min(natural, maxWidth) : natural;
      return {.width = width, .right = width, .bottom = size, .lineCount = 1};
    }
    TextMetrics measureFont(float size, const TextFont&) override { return {.bottom = size}; }
    void measureTextCursorStops(
        std::string_view,
        float,
        const std::vector<std::size_t>&,
        std::vector<float>&,
        const TextFont&
    ) override {}
    void measureTextCursorStopsWrapped(
        std::string_view,
        float,
        const std::vector<std::size_t>&,
        float,
        std::vector<TextCursorStop>&,
        const TextFont&
    ) override {}
    TextMetrics measureGlyph(char32_t, float size) override {
      return {.width = size, .right = size, .bottom = size};
    }
    TextureManager& textureManager() override { return m_textures; }
    float renderScale() const noexcept override { return 1.0F; }

  private:
    StubTextures m_textures;
  };

  net::discovery::AdapterInfo
  makeAdapter(const char* name, net::discovery::AdapterKind kind, bool virt = false) {
    net::discovery::AdapterInfo info;
    info.name = name;
    info.displayLabel = name;
    info.kind = kind;
    info.isUp = true;
    info.isRunning = true;
    info.isVirtual = virt;
    return info;
  }

  net::discovery::DiscoveredDevice makeDevice(const char* id, std::vector<std::string> adapters) {
    net::discovery::DiscoveredDevice dev;
    dev.id = id;
    dev.displayName = id;
    dev.adapters = std::move(adapters);
    return dev;
  }

  void testConnectionStyleAndBadges() {
    const std::vector<net::discovery::AdapterInfo> adapters = {
        makeAdapter("enp5s0", net::discovery::AdapterKind::Ethernet, false),
        makeAdapter("wlan0", net::discovery::AdapterKind::Wireless, false),
        makeAdapter("virbr0", net::discovery::AdapterKind::Virtual, true),
    };

    const auto eth = makeDevice("nas", {"enp5s0"});
    assert(connectionStyleForDevice(eth, adapters) == ConnectionStyle::Ethernet);
    assert(adapterBadgeText(eth, adapters) == "ETH");

    const auto wifi = makeDevice("printer", {"wlan0"});
    assert(connectionStyleForDevice(wifi, adapters) == ConnectionStyle::Wireless);
    assert(adapterBadgeText(wifi, adapters) == "WI-FI");

    const auto virt = makeDevice("vm", {"virbr0"});
    assert(connectionStyleForDevice(virt, adapters) == ConnectionStyle::Virtual);
    assert(adapterBadgeText(virt, adapters) == "VIRT");

    const auto mixed = makeDevice("router", {"enp5s0", "wlan0"});
    assert(connectionStyleForDevice(mixed, adapters) == ConnectionStyle::Mixed);
    assert(adapterBadgeText(mixed, adapters) == "ETH + WI-FI");

    const auto fallbackEth = makeDevice("eth-fallback", {"eth0"});
    assert(connectionStyleForDevice(fallbackEth, {}) == ConnectionStyle::Ethernet);
    assert(adapterBadgeText(fallbackEth, {}) == "ETH");

    const auto fallbackWifi = makeDevice("wifi-fallback", {"wlp3s0"});
    assert(connectionStyleForDevice(fallbackWifi, {}) == ConnectionStyle::Wireless);
    assert(adapterBadgeText(fallbackWifi, {}) == "WI-FI");
  }

  void testRadialLayoutBalance() {
    const std::vector<net::discovery::AdapterInfo> adapters = {
        makeAdapter("enp5s0", net::discovery::AdapterKind::Ethernet, false),
        makeAdapter("wlan0", net::discovery::AdapterKind::Wireless, false),
    };

    // Empty layout still provides centre + concentric rings
    const auto emptyLayout = computeRadialLayout({}, adapters, 800.0F, 600.0F);
    assert(std::abs(emptyLayout.centerX - 400.0F) < 0.01F);
    assert(std::abs(emptyLayout.centerY - 300.0F) < 0.01F);
    assert(emptyLayout.ringRadii.size() >= 2);
    assert(emptyLayout.nodes.empty());

    // 4 devices (mixed Ethernet + Wi-Fi) placed evenly around the centre
    std::vector<net::discovery::DiscoveredDevice> four = {
        makeDevice("d1", {"enp5s0"}),
        makeDevice("d2", {"wlan0"}),
        makeDevice("d3", {"enp5s0"}),
        makeDevice("d4", {"wlan0"}),
    };
    const auto singleRing = computeRadialLayout(four, adapters, 800.0F, 600.0F);
    assert(singleRing.nodes.size() == 4);
    assert(singleRing.nodes.front().ringRadius < 150.0F);
    for (std::size_t i = 0; i < singleRing.nodes.size(); ++i) {
      assert(singleRing.nodes[i].ringIndex == 0);
      const float dx = singleRing.nodes[i].x - singleRing.centerX;
      const float dy = singleRing.nodes[i].y - singleRing.centerY;
      const float dist = std::hypot(dx, dy);
      assert(std::abs(dist - singleRing.nodes[i].ringRadius) < 0.5F);
    }

    // >8 devices use 2 rings with staggered angles
    std::vector<net::discovery::DiscoveredDevice> twelve;
    twelve.reserve(12);
    for (int i = 0; i < 12; ++i) {
      twelve.push_back(makeDevice("dev", {i % 2 == 0 ? "enp5s0" : "wlan0"}));
    }
    const auto multiRing = computeRadialLayout(twelve, adapters, 900.0F, 700.0F);
    assert(multiRing.nodes.size() == 12);
    assert(multiRing.ringRadii.size() == 2);
    assert(multiRing.ringRadii.back() < 240.0F);
    for (std::size_t i = 0; i < multiRing.nodes.size(); ++i) {
      const auto& node = multiRing.nodes[i];
      assert(node.ringIndex == static_cast<int>(i % 2));
      assert(node.ringRadius == multiRing.ringRadii[i % 2]);
    }
    assert(multiRing.nodes[1].angleRadians > multiRing.nodes[0].angleRadians);

    twelve.resize(21, makeDevice("extra", {"enp5s0"}));
    const auto threeRings = computeRadialLayout(twelve, adapters, 900.0F, 700.0F);
    assert(threeRings.ringRadii.size() == 3);
    assert(threeRings.ringRadii[1] - threeRings.ringRadii[0] >= 36.0F);
    assert(threeRings.ringRadii[2] - threeRings.ringRadii[1] >= 36.0F);
    for (std::size_t i = 0; i < threeRings.nodes.size(); ++i)
      assert(threeRings.nodes[i].ringIndex == static_cast<int>(i % 3));
  }

  void testRadialCardClearance() {
    const LayoutRect hub{240.0F, 190.0F, 100.0F, 64.0F};
    const std::array<LayoutRect, 4> preferred{{
        {222.0F, 90.0F, 160.0F, 50.0F},
        {351.0F, 118.0F, 155.0F, 42.0F},
        {307.0F, 211.0F, 156.0F, 44.0F},
        {42.0F, 330.0F, 100.0F, 42.0F},
    }};
    auto cards = preferred;
    filemanager::network::avoidRadialCardCollisions(cards, hub, 600.0F, 420.0F);

    assert(cards.front().x == preferred.front().x && cards.front().y == preferred.front().y);
    assert(cards.back().x == preferred.back().x && cards.back().y == preferred.back().y);
    assert(cards[1].x == preferred[1].x && cards[1].y == 145.0F);
    const auto separated = [](const LayoutRect& a, const LayoutRect& b) {
      return a.x + a.width < b.x
          || b.x + b.width < a.x
          || a.y + a.height < b.y
          || b.y + b.height < a.y;
    };
    for (std::size_t i = 0; i < cards.size(); ++i) {
      assert(cards[i].width == preferred[i].width && cards[i].height == preferred[i].height);
      assert(separated(cards[i], hub));
      for (std::size_t j = 0; j < i; ++j)
        assert(separated(cards[i], cards[j]));
    }
  }

  void testResponsiveGridAndMacColumn() {
    using filemanager::network::NetworkExplorerView;
    using Mode = NetworkExplorerView::ViewMode;
    StubRenderer renderer;
    std::vector<std::pair<Mode, float>> savedZooms;
    NetworkExplorerView view({.onZoomChanged = [&](Mode mode, float scale) {
      savedZooms.emplace_back(mode, scale);
    }});
    net::discovery::NetworkDiscoverySnapshot snapshot;
    for (std::size_t i = 0; i < 8; ++i) {
      auto device = makeDevice(("device-" + std::to_string(i)).c_str(), {"enp5s0"});
      device.ipv4Addresses.push_back("192.0.2." + std::to_string(10 + i));
      snapshot.devices.push_back(std::move(device));
    }
    constexpr auto mac = "00:11:22:33:44:55";
    snapshot.devices.front().macAddresses = {mac};
    view.setSnapshot(snapshot, {});
    const auto scrollContent = [&view] -> const Flex& {
      for (const auto& child : view.children()) {
        if (const auto* scroll = dynamic_cast<const ScrollView*>(child.get());
            scroll && scroll->visible())
          return *scroll->content();
      }
      std::abort();
    };
    const auto containsText =
        [](const auto& self, const Node& node, std::string_view text) -> bool {
      if (const auto* label = dynamic_cast<const Label*>(&node); label && label->text() == text)
        return true;
      return std::ranges::any_of(node.children(), [&](const auto& child) {
        return self(self, *child, text);
      });
    };

    view.setViewMode(NetworkExplorerView::ViewMode::Grid);
    const auto checkColumns = [&](float width, std::size_t columns) {
      view.arrange(renderer, {0.0F, 0.0F, width, 500.0F});
      const auto& grid = *scrollContent().children().front();
      const auto& cards = grid.children();
      assert(cards.size() == snapshot.devices.size());
      assert(cards[columns - 1]->y() == cards.front()->y());
      assert(cards[columns]->y() > cards.front()->y());
      assert(
          std::abs(cards[columns - 1]->x() + cards[columns - 1]->width() - grid.width()) < 0.01F
      );
      assert(containsText(containsText, *cards.front(), mac));
      assert(!containsText(containsText, *cards[1], "—"));
      return cards.front()->height();
    };
    const float height = checkColumns(1200.0F, 5);
    assert(checkColumns(700.0F, 2) == height);
    assert(checkColumns(1200.0F, 5) == height);

    InputDispatcher dispatcher;
    dispatcher.setSceneRoot(&view);
    float x = 0.0F, y = 0.0F;
    Node::absolutePosition(&scrollContent(), x, y);
    PointerEvent zoom{
        .type = PointerEvent::Type::Axis,
        .sx = x + 30.0F,
        .sy = y + 50.0F,
        .axis = WL_POINTER_AXIS_VERTICAL_SCROLL,
        .axisValue120 = -120
    };
    assert(!view.handlePointer(zoom, false, dispatcher));
    assert(view.handlePointer(zoom, true, dispatcher));
    assert(checkColumns(1200.0F, 4) > height);
    assert(savedZooms.size() == 1 && savedZooms.front().first == Mode::Grid);
    assert(std::abs(savedZooms.front().second - 1.1F) < 0.01F);

    view.setViewMode(NetworkExplorerView::ViewMode::List);
    view.arrange(renderer, {0.0F, 0.0F, 900.0F, 500.0F});
    const auto& rows = scrollContent().children();
    assert(containsText(containsText, *rows.front(), "MAC Address"));
    assert(containsText(containsText, *rows[1], mac));
    assert(containsText(containsText, *rows[2], "—"));

    const float originalHeight = rows[1]->height();
    Node::absolutePosition(&scrollContent(), x, y);
    zoom.sx = x + 30.0F;
    zoom.sy = y + 50.0F;
    assert(view.handlePointer(zoom, true, dispatcher));
    view.arrange(renderer, {0.0F, 0.0F, 900.0F, 500.0F});
    assert(rows[1]->height() > originalHeight);
    assert(savedZooms.size() == 2 && savedZooms.back().first == Mode::List);
    assert(std::abs(savedZooms.back().second - 1.1F) < 0.01F);

    view.setZoomLevels(1.1F, 1.4F);
    view.arrange(renderer, {0.0F, 0.0F, 900.0F, 500.0F});
    assert(std::abs(rows[1]->height() - originalHeight * 1.4F) < 0.05F);
    assert(savedZooms.size() == 2);

    const auto findButton = [](const auto& self, Node& node, std::string_view name) -> Button* {
      if (auto* button = dynamic_cast<Button*>(&node);
          button && button->label() && button->label()->text() == name)
        return button;
      for (const auto& child : node.children()) {
        if (auto* found = self(self, *child, name))
          return found;
      }
      return nullptr;
    };
    auto* header = findButton(findButton, *rows.front(), "Device");
    assert(header);
    Node::absolutePosition(header, x, y);
    const float width = header->width();
    const float divider = x + width + 4.0F;
    const float headerY = y + header->height() * 0.5F;
    assert(view.overListDivider(divider, headerY));
    const auto* grip = dispatcher.inputAreaAt(divider, headerY);
    assert(grip && grip->cursorShape() != 0U);
    assert(grip->children().size() == 1);
    auto* adjacent = findButton(findButton, *rows.front(), "Address");
    assert(adjacent);
    float adjacentX = 0.0F, adjacentY = 0.0F;
    Node::absolutePosition(adjacent, adjacentX, adjacentY);
    assert(adjacentX - divider >= 7.0F);
    PointerEvent drag{
        .type = PointerEvent::Type::Button,
        .sx = divider,
        .sy = headerY,
        .button = BTN_LEFT,
        .pressed = true
    };
    assert(view.handlePointer(drag, false, dispatcher));
    drag.type = PointerEvent::Type::Motion;
    drag.sx += 24.0F;
    assert(view.handlePointer(drag, false, dispatcher));
    drag.type = PointerEvent::Type::Button;
    drag.pressed = false;
    assert(view.handlePointer(drag, false, dispatcher));
    view.arrange(renderer, {0.0F, 0.0F, 900.0F, 500.0F});
    assert(std::abs(header->width() - width - 24.0F) < 0.05F);

    for (const bool ascending : {true, false}) {
      assert(dispatcher.pointerButton(x + 15.0F, headerY, BTN_LEFT, true, 1, 10, false));
      assert(dispatcher.pointerButton(x + 15.0F, headerY, BTN_LEFT, false, 1, 20, false));
      assert(containsText(containsText, *rows.front(), ascending ? "Device  ↑" : "Device  ↓"));
      assert(containsText(containsText, *rows[1], ascending ? "device-0" : "device-7"));
    }
  }

  void testMapZoomAndPan() {
    using filemanager::network::NetworkExplorerView;
    using filemanager::network::NetworkRadialCanvas;
    StubRenderer renderer;
    unsigned selections = 0;
    NetworkExplorerView view({.onDeviceSelected = [&](const auto&) { ++selections; }});
    view.setSnapshot({.devices = {makeDevice("test-device", {"enp5s0"})}}, {});
    view.arrange(renderer, {0.0F, 0.0F, 800.0F, 600.0F});
    NetworkRadialCanvas* canvas = nullptr;
    for (const auto& child : view.children()) {
      if (child->children().size() == 1) {
        if (auto* candidate = dynamic_cast<NetworkRadialCanvas*>(child->children().front().get()))
          canvas = candidate;
      }
    }
    assert(canvas);
    InputDispatcher dispatcher;
    dispatcher.setSceneRoot(&view);
    const auto& card = *canvas->children().back();
    const auto findName = [](const auto& self, const Node& node) -> const Label* {
      if (const auto* label = dynamic_cast<const Label*>(&node);
          label && label->text() == "test-device")
        return label;
      for (const auto& child : node.children()) {
        if (const auto* found = self(self, *child))
          return found;
      }
      return nullptr;
    };
    const auto* name = findName(findName, card);
    assert(name);
    const float originalFontSize = name->fontSize();
    const float originalWidth = canvas->width();
    float x = 0.0F, y = 0.0F;
    Node::mapToScene(&card, card.width() * 0.5F, card.height() * 0.5F, x, y);
    PointerEvent zoom{
        .type = PointerEvent::Type::Axis,
        .sx = x,
        .sy = y,
        .axis = WL_POINTER_AXIS_VERTICAL_SCROLL,
        .axisValue120 = -120
    };
    assert(view.handlePointer(zoom, false, dispatcher));
    view.arrange(renderer, {0.0F, 0.0F, 800.0F, 600.0F});
    assert(canvas->scaleX() == 1.0F && canvas->width() > originalWidth);
    assert(std::abs(name->fontSize() - originalFontSize * 1.1F) < 0.01F);
    float anchoredX = 0.0F, anchoredY = 0.0F;
    Node::mapToScene(&card, card.width() * 0.5F, card.height() * 0.5F, anchoredX, anchoredY);
    assert(std::hypot(anchoredX - x, anchoredY - y) < 0.05F);

    PointerEvent drag{
        .type = PointerEvent::Type::Button,
        .sx = x,
        .sy = y,
        .button = BTN_LEFT,
        .pressed = true
    };
    assert(!view.handlePointer(drag, false, dispatcher));
    assert(dispatcher.pointerButton(x, y, BTN_LEFT, true, 1, 10, false));
    drag.type = PointerEvent::Type::Motion;
    drag.sx += 25.0F;
    drag.sy += 12.0F;
    assert(view.handlePointer(drag, false, dispatcher));
    drag.type = PointerEvent::Type::Button;
    drag.pressed = false;
    assert(view.handlePointer(drag, false, dispatcher));
    assert(selections == 0);
    Node::mapToScene(&card, card.width() * 0.5F, card.height() * 0.5F, anchoredX, anchoredY);
    assert(std::hypot(anchoredX - x - 25.0F, anchoredY - y - 12.0F) < 0.05F);
    assert(canvas->translateX() == 0.0F && canvas->translateY() == 0.0F);

    view.setViewMode(NetworkExplorerView::ViewMode::List);
    view.arrange(renderer, {0.0F, 0.0F, 800.0F, 600.0F});
    view.setViewMode(NetworkExplorerView::ViewMode::Map);
    view.setNetworkVisible(false);
    view.setNetworkVisible(true);
    view.arrange(renderer, {0.0F, 0.0F, 800.0F, 600.0F});
    Node::mapToScene(&card, card.width() * 0.5F, card.height() * 0.5F, anchoredX, anchoredY);
    assert(std::hypot(anchoredX - x - 25.0F, anchoredY - y - 12.0F) < 0.05F);

    const float oldWidth = canvas->width();
    zoom.sx = anchoredX;
    zoom.sy = anchoredY;
    assert(view.handlePointer(zoom, false, dispatcher));
    view.arrange(renderer, {0.0F, 0.0F, 800.0F, 600.0F});
    assert(canvas->width() > oldWidth);

    drag.sx = anchoredX;
    drag.sy = anchoredY;
    drag.pressed = true;
    assert(!view.handlePointer(drag, false, dispatcher));
    assert(dispatcher.pointerButton(anchoredX, anchoredY, BTN_LEFT, true, 1, 30, false));
    drag.pressed = false;
    assert(!view.handlePointer(drag, false, dispatcher));
    assert(dispatcher.pointerButton(anchoredX, anchoredY, BTN_LEFT, false, 1, 40, false));
    assert(selections == 1);
  }

  void testDeviceActivationRouting() {
    net::discovery::DiscoveredDevice singleShare = makeDevice("nas1", {"enp5s0"});
    singleShare.destinations.push_back(
        net::discovery::FilesystemDestination{
            .protocol = net::discovery::FilesystemProtocol::Smb,
            .label = "media",
            .uri = "smb://nas1/media",
            .mountedPath = {},
        }
    );
    assert(decideDeviceActivation(singleShare) == DeviceActivationAction::OpenSingleDestination);

    net::discovery::DiscoveredDevice multiShare = singleShare;
    multiShare.destinations.push_back(
        net::discovery::FilesystemDestination{
            .protocol = net::discovery::FilesystemProtocol::Smb,
            .label = "backups",
            .uri = "smb://nas1/backups",
            .mountedPath = {},
        }
    );
    assert(
        decideDeviceActivation(multiShare)
        == DeviceActivationAction::ShowMultipleDestinationsInPreview
    );

    net::discovery::DiscoveredDevice router = makeDevice("router", {"enp5s0"});
    router.kind = net::discovery::DeviceKind::Router;
    router.isGateway = true;
    router.managementUrl = "http://192.168.1.1/";
    assert(decideDeviceActivation(router) == DeviceActivationAction::ShowInfrastructureInPreview);

    net::discovery::DiscoveredDevice plain = makeDevice("workstation", {"wlan0"});
    assert(decideDeviceActivation(plain) == DeviceActivationAction::ShowInfoInPreview);
  }

  void testPresentationIdentificationAndFiltering() {
    assert(!localHostDisplayName().empty());
    assert(looksLikeUuidOrHexIdentifier("751a5688-dbfc-79cc-e2bd-381f22e72c86"));
    assert(looksLikeUuidOrHexIdentifier("cece6579734642-e34f-8a47-bd5a-e37b23671622"));
    assert(looksLikeUuidOrHexIdentifier("urn:uuid:51eb88d1-9fa4-ec95-cf86-91c2ac5547d7"));
    assert(!looksLikeUuidOrHexIdentifier("Roku Streaming Stick Plus"));
    assert(!looksLikeUuidOrHexIdentifier("KangyNAS"));

    // UUID displayName replaced by fn= metadata or hostname
    net::discovery::DiscoveredDevice spotifyDev = makeDevice("ip4:192.168.50.65", {"enp5s0"});
    spotifyDev.displayName = "751a5688-dbfc-79cc-e2bd-381f22e72c86";
    spotifyDev.ipv4Addresses = {"192.168.50.65"};
    spotifyDev.metadataNotes = {"fn=Living Room Speaker"};
    spotifyDev.avahiServices = {"_spotify-connect._tcp"};
    assert(resolveDisplayName(spotifyDev) == "Living Room Speaker");
    assert(classifyDeviceForPresentation(spotifyDev) == net::discovery::DeviceKind::MediaDevice);
    assert(!canBrowseSmbShares(spotifyDev));

    auto cast = spotifyDev;
    cast.displayName = "Google Inc. Google Nest Hub Max #2F34";
    cast.metadataNotes = {"md=Google Nest Hub Max", "fn=Kitchen Display"};
    assert(resolveDisplayName(cast) == "Kitchen Display");
    cast.metadataNotes = {"md=Google Nest Hub Max", "fn= None "};
    assert(resolveDisplayName(cast) == "Google Nest Hub Max");
    cast.displayName = "Google-Nest-Hub-Max-51eb80d1da9a6c93cbdb9b2ac5547167";
    assert(resolveDisplayName(cast) == "Google Nest Hub Max");
    cast.displayName = "Office Display";
    assert(resolveDisplayName(cast) == "Office Display");

    auto placeholder = spotifyDev;
    placeholder.displayName = "None";
    placeholder.hostnames = {"none.local"};
    placeholder.ipv4Addresses = {"192.168.50.42"};
    placeholder.metadataNotes.clear();
    assert(resolveDisplayName(placeholder) == "192.168.50.42");
    placeholder.displayName = "SpotifyConnect";
    assert(resolveDisplayName(placeholder) == "192.168.50.42");
    assert(classifyDeviceForPresentation(placeholder) == net::discovery::DeviceKind::MediaDevice);
    placeholder.hostnames.emplace_back("MediaRoom.local");
    assert(resolveDisplayName(placeholder) == "MediaRoom");

    // Second ASUS ZenWiFi Pro ET12 (non-gateway) classified as Router with managementUrl
    net::discovery::DiscoveredDevice meshNode = makeDevice("ip4:192.168.50.2", {"enp5s0"});
    meshNode.displayName = "ZenWiFi_Pro_ET12-4790";
    meshNode.hostnames = {"ZenWiFi_Pro_ET12-4790.local"};
    meshNode.ipv4Addresses = {"192.168.50.2"};
    meshNode.isGateway = false;
    meshNode.kind = net::discovery::DeviceKind::Unknown;
    assert(classifyDeviceForPresentation(meshNode) == net::discovery::DeviceKind::Router);
    const auto mgmtUrl =
        resolveManagementUrlForPresentation(meshNode, net::discovery::DeviceKind::Router);
    assert(mgmtUrl.has_value() && *mgmtUrl == "http://192.168.50.2/");
    assert(!canBrowseSmbShares(meshNode));

    // Local host filtering + KangyLabs mounted destination retention
    net::discovery::NetworkDiscoverySnapshot snap;
    auto eth = makeAdapter("enp5s0", net::discovery::AdapterKind::Ethernet, false);
    eth.macAddress = "aa:bb:cc:dd:ee:ff";
    eth.subnets.push_back(
        net::discovery::SubnetPrefix{.address = "192.168.50.10", .prefixLength = 24, .ipv6 = false}
    );
    snap.adapters.push_back(eth);

    net::discovery::DiscoveredDevice localDup = makeDevice("ip4:192.168.50.10", {"enp5s0"});
    localDup.displayName = "Theraxis";
    localDup.hostnames = {"Theraxis.local"};
    localDup.ipv4Addresses = {"192.168.50.10"};
    assert(isLocalHostDevice(localDup, snap.adapters, "Theraxis"));

    net::discovery::DiscoveredDevice kangyNas = makeDevice("ip4:192.168.50.20", {"enp5s0"});
    kangyNas.displayName = "KangyNAS";
    kangyNas.ipv4Addresses = {"192.168.50.20"};
    kangyNas.destinations.push_back(
        net::discovery::FilesystemDestination{
            .protocol = net::discovery::FilesystemProtocol::MountedLocal,
            .label = "KangyLabs",
            .uri = "smb://kangynas.local/KangyLabs",
            .mountedPath = "/mnt/KangyLabs",
        }
    );

    snap.devices = {localDup, meshNode, kangyNas};
    prepareSnapshotForPresentation(snap, "Theraxis");
    assert(snap.devices.size() == 2);
    assert(snap.devices[0].id == "ip4:192.168.50.2");
    assert(snap.devices[0].kind == net::discovery::DeviceKind::Router);
    assert(
        snap.devices[0].managementUrl.has_value()
        && *snap.devices[0].managementUrl == "http://192.168.50.2/"
    );
    assert(snap.devices[1].id == "ip4:192.168.50.20");
    assert(snap.devices[1].kind == net::discovery::DeviceKind::FileServer);
    assert(snap.devices[1].destinations.size() == 1);
    assert(snap.devices[1].destinations[0].mountedPath == "/mnt/KangyLabs");
    assert(canBrowseSmbShares(snap.devices[1]));
  }

} // namespace

int main() {
  testConnectionStyleAndBadges();
  testRadialLayoutBalance();
  testRadialCardClearance();
  testResponsiveGridAndMacColumn();
  testMapZoomAndPan();
  testDeviceActivationRouting();
  testPresentationIdentificationAndFiltering();
  std::cout << "network_explorer_test: all assertions passed\n";
  return 0;
}

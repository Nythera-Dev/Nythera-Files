#pragma once

#include <cstdint>
#include <net/discovery/types.h>
#include <render/scene/node.h>
#include <span>
#include <string>
#include <vector>

namespace filemanager::network {

  /// Connection styling category derived from the adapter(s) that observed a device.
  enum class ConnectionStyle : std::uint8_t {
    Ethernet,
    Wireless,
    Virtual,
    Mixed,
    Unknown,
  };

  /// Computed 2D placement for one device node on the radial network map.
  struct RadialNodePlacement {
    std::string deviceId;
    float x{0.0F};
    float y{0.0F};
    float angleRadians{0.0F};
    float ringRadius{0.0F};
    int ringIndex{0};
    ConnectionStyle connectionStyle{ConnectionStyle::Unknown};
  };

  /// Full radial map layout including centre hub, decorative/structural rings, and device nodes.
  struct RadialLayoutResult {
    float centerX{0.0F};
    float centerY{0.0F};
    std::vector<float> ringRadii;
    std::vector<RadialNodePlacement> nodes;
  };

  /// Determines the connection style for a discovered device based on its observing adapters.
  [[nodiscard]] ConnectionStyle connectionStyleForDevice(
      const net::discovery::DiscoveredDevice& device,
      const std::vector<net::discovery::AdapterInfo>& adapters
  );

  /// Formats a concise adapter badge label (e.g., "ETH", "WI-FI", "VIRT", "ETH + WI-FI").
  [[nodiscard]] std::string adapterBadgeText(
      const net::discovery::DiscoveredDevice& device,
      const std::vector<net::discovery::AdapterInfo>& adapters
  );

  /// Computes a balanced radial layout centred at (width / 2, height / 2) regardless of active
  /// adapter mix.
  [[nodiscard]] RadialLayoutResult computeRadialLayout(
      const std::vector<net::discovery::DiscoveredDevice>& devices,
      const std::vector<net::discovery::AdapterInfo>& adapters,
      float width,
      float height
  );

  /// Keeps the radial positions of clear cards and nudges blocked cards to the nearest free spot.
  void avoidRadialCardCollisions(
      std::span<LayoutRect> cards,
      const LayoutRect& hub,
      float width,
      float height
  );

} // namespace filemanager::network

#include "filemanager/network/network_radial_layout.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <string_view>

namespace filemanager::network {

  namespace {

    struct AdapterKindsSeen {
      bool ethernet{false};
      bool wireless{false};
      bool virtualAdapter{false};

      [[nodiscard]] int count() const {
        return (ethernet ? 1 : 0) + (wireless ? 1 : 0) + (virtualAdapter ? 1 : 0);
      }
    };

    void classifyAdapterName(
        std::string_view adapterName,
        const std::vector<net::discovery::AdapterInfo>& adapters,
        AdapterKindsSeen& seen
    ) {
      for (const auto& info : adapters) {
        if (info.name == adapterName || info.displayLabel == adapterName) {
          switch (info.kind) {
          case net::discovery::AdapterKind::Ethernet:
            seen.ethernet = true;
            return;
          case net::discovery::AdapterKind::Wireless:
            seen.wireless = true;
            return;
          case net::discovery::AdapterKind::Virtual:
          case net::discovery::AdapterKind::Bridge:
          case net::discovery::AdapterKind::Vlan:
            seen.virtualAdapter = true;
            return;
          case net::discovery::AdapterKind::Loopback:
          case net::discovery::AdapterKind::Unknown:
            if (info.isVirtual) {
              seen.virtualAdapter = true;
              return;
            }
            break;
          }
        }
      }

      // Fallback name heuristics when adapter info is unavailable.
      if (adapterName.starts_with("wl") || adapterName.starts_with("wifi")) {
        seen.wireless = true;
      } else if (adapterName.starts_with("en") || adapterName.starts_with("eth")) {
        seen.ethernet = true;
      } else if (
          adapterName.starts_with("veth")
          || adapterName.starts_with("virbr")
          || adapterName.starts_with("vnet")
          || adapterName.starts_with("docker")
          || adapterName.starts_with("br-")
          || adapterName.starts_with("tun")
          || adapterName.starts_with("tap")
          || adapterName.starts_with("wg")
      ) {
        seen.virtualAdapter = true;
      }
    }

    [[nodiscard]] AdapterKindsSeen collectKinds(
        const net::discovery::DiscoveredDevice& device,
        const std::vector<net::discovery::AdapterInfo>& adapters
    ) {
      AdapterKindsSeen seen;
      for (const auto& adapter : device.adapters) {
        classifyAdapterName(adapter, adapters, seen);
      }
      return seen;
    }

  } // namespace

  ConnectionStyle connectionStyleForDevice(
      const net::discovery::DiscoveredDevice& device,
      const std::vector<net::discovery::AdapterInfo>& adapters
  ) {
    const auto seen = collectKinds(device, adapters);
    if (seen.count() > 1)
      return ConnectionStyle::Mixed;
    if (seen.ethernet)
      return ConnectionStyle::Ethernet;
    if (seen.wireless)
      return ConnectionStyle::Wireless;
    if (seen.virtualAdapter)
      return ConnectionStyle::Virtual;
    return ConnectionStyle::Unknown;
  }

  std::string adapterBadgeText(
      const net::discovery::DiscoveredDevice& device,
      const std::vector<net::discovery::AdapterInfo>& adapters
  ) {
    const auto seen = collectKinds(device, adapters);
    std::string badge;
    auto appendToken = [&badge](std::string_view token) {
      if (!badge.empty())
        badge += " + ";
      badge.append(token);
    };
    if (seen.ethernet)
      appendToken("ETH");
    if (seen.wireless)
      appendToken("WI-FI");
    if (seen.virtualAdapter)
      appendToken("VIRT");
    if (!badge.empty())
      return badge;
    if (!device.adapters.empty())
      return device.adapters.front();
    return "NET";
  }

  RadialLayoutResult computeRadialLayout(
      const std::vector<net::discovery::DiscoveredDevice>& devices,
      const std::vector<net::discovery::AdapterInfo>& adapters,
      float width,
      float height
  ) {
    RadialLayoutResult result;
    const float safeWidth = std::max(width, 240.0F);
    const float safeHeight = std::max(height, 240.0F);
    result.centerX = safeWidth * 0.5F;
    result.centerY = safeHeight * 0.5F;

    const float minDim = std::min(safeWidth, safeHeight);
    const float availableRadius = std::max(90.0F, minDim * 0.5F - 68.0F);
    const float innerRadius = std::max(68.0F, availableRadius * 0.44F);

    const std::size_t count = devices.size();
    int ringCount = 1;
    if (count > 20) {
      ringCount = 3;
    } else if (count > 8) {
      ringCount = 2;
    }

    // Bring the outer cards inward while keeping room between occupied rings.
    const float outerFloor = innerRadius + (ringCount == 3 ? 72.0F : 36.0F);
    const float maxRadius =
        std::min(availableRadius, std::max(outerFloor, availableRadius * 0.82F));
    const float midRadius = std::max(innerRadius + 36.0F, maxRadius * 0.72F);

    // Always expose at least two subtle structural rings for visual framing.
    if (ringCount == 1) {
      result.ringRadii = {innerRadius, midRadius, maxRadius};
    } else if (ringCount == 2) {
      result.ringRadii = {innerRadius, maxRadius};
    } else {
      result.ringRadii = {innerRadius, midRadius, maxRadius};
    }

    if (count == 0)
      return result;

    // Distribute devices evenly across active rings with staggered start angles.
    std::vector<std::size_t> ringSizes(static_cast<std::size_t>(ringCount), 0);
    for (std::size_t i = 0; i < count; ++i) {
      const std::size_t ringIdx = i % static_cast<std::size_t>(ringCount);
      ringSizes[ringIdx] += 1;
    }

    std::vector<std::size_t> ringPlaced(static_cast<std::size_t>(ringCount), 0);
    result.nodes.reserve(count);

    const float twoPi = 2.0F * std::numbers::pi_v<float>;
    const float baseAngle = -std::numbers::pi_v<float> * 0.5F;

    for (std::size_t i = 0; i < count; ++i) {
      const std::size_t ringIdx = i % static_cast<std::size_t>(ringCount);
      const std::size_t slotsInRing = std::max<std::size_t>(1, ringSizes[ringIdx]);
      const std::size_t slotPos = ringPlaced[ringIdx]++;

      const float radius = (ringCount == 1) ? midRadius : result.ringRadii[ringIdx];
      const float step = twoPi / static_cast<float>(slotsInRing);
      const float stagger = (ringIdx % 2 == 1) ? (step * 0.5F) : 0.0F;
      const float angle = baseAngle + stagger + step * static_cast<float>(slotPos);

      RadialNodePlacement placement;
      placement.deviceId = devices[i].id;
      placement.ringIndex = static_cast<int>(ringIdx);
      placement.ringRadius = radius;
      placement.angleRadians = angle;
      placement.x = result.centerX + std::cos(angle) * radius;
      placement.y = result.centerY + std::sin(angle) * radius;
      placement.connectionStyle = connectionStyleForDevice(devices[i], adapters);
      result.nodes.push_back(std::move(placement));
    }

    return result;
  }

  void avoidRadialCardCollisions(
      std::span<LayoutRect> cards,
      const LayoutRect& hub,
      float width,
      float height
  ) {
    constexpr float gap = 5.0F;
    constexpr float inset = 8.0F;
    const auto overlaps = [](const LayoutRect& a, const LayoutRect& b) {
      constexpr float roundingTolerance = 0.01F;
      return a.x < b.x + b.width + gap - roundingTolerance
          && b.x < a.x + a.width + gap - roundingTolerance
          && a.y < b.y + b.height + gap - roundingTolerance
          && b.y < a.y + a.height + gap - roundingTolerance;
    };

    std::vector<LayoutRect> placed{hub};
    placed.reserve(cards.size() + 1);
    for (auto& card : cards) {
      const auto blocked = [&](const LayoutRect& candidate) {
        return std::ranges::any_of(placed, [&](const LayoutRect& other) {
          return overlaps(candidate, other);
        });
      };
      if (blocked(card)) {
        const float maxX = std::max(inset, width - card.width - inset);
        const float maxY = std::max(inset, height - card.height - inset);
        std::vector<float> xs{card.x};
        std::vector<float> ys{card.y};
        for (const auto& other : placed) {
          xs.push_back(std::clamp(other.x - card.width - gap, inset, maxX));
          xs.push_back(std::clamp(other.x + other.width + gap, inset, maxX));
          ys.push_back(std::clamp(other.y - card.height - gap, inset, maxY));
          ys.push_back(std::clamp(other.y + other.height + gap, inset, maxY));
        }

        LayoutRect nearest = card;
        float best = std::numeric_limits<float>::infinity();
        for (const float x : xs) {
          const float dx = x - card.x;
          for (const float y : ys) {
            const float dy = y - card.y;
            const float distance = dx * dx + dy * dy;
            const LayoutRect candidate{x, y, card.width, card.height};
            if (distance < best && !blocked(candidate)) {
              nearest = candidate;
              best = distance;
            }
          }
        }
        card = nearest;
      }
      placed.push_back(card);
    }
  }

} // namespace filemanager::network

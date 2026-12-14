#pragma once

#include <net/discovery/types.h>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace filemanager::network {

  using DeviceLabels = std::unordered_map<std::string, std::string>;

  [[nodiscard]] std::string_view deviceLabelKey(const net::discovery::DiscoveredDevice& device);
  [[nodiscard]] std::string_view
  presentedDeviceName(const net::discovery::DiscoveredDevice& device, const DeviceLabels& labels);
  [[nodiscard]] std::string_view primaryMacAddress(const net::discovery::DiscoveredDevice& device);

  /// Returns the local machine's short hostname (stripping ".local" / domain suffix),
  /// falling back to "This PC" if unavailable.
  [[nodiscard]] std::string localHostDisplayName();

  /// Returns true if `text` looks like a UUID, URN UUID, or long hex device identifier
  /// rather than a human-readable device name.
  [[nodiscard]] bool looksLikeUuidOrHexIdentifier(std::string_view text);

  /// Resolves the best human-readable name for `device` using displayName, Avahi TXT metadata
  /// (`fn=`, `md=`, `model=`, `ty=`), clean hostnames, or primary IP/MAC fallback.
  [[nodiscard]] std::string resolveDisplayName(const net::discovery::DiscoveredDevice& device);

  /// Refines device classification using available discovery metadata, services, ports, and names.
  [[nodiscard]] net::discovery::DeviceKind
  classifyDeviceForPresentation(const net::discovery::DiscoveredDevice& device);

  /// Resolves a management URL for manageable infrastructure (`Router`, `Switch`, `Modem`),
  /// falling back to `http://<known-ip>/` when no explicit port-probed URL is present.
  [[nodiscard]] std::optional<std::string> resolveManagementUrlForPresentation(
      const net::discovery::DiscoveredDevice& device,
      net::discovery::DeviceKind kind
  );

  /// Returns true if `device` represents the local machine (matching any local adapter IP, MAC, or
  /// hostname).
  [[nodiscard]] bool isLocalHostDevice(
      const net::discovery::DiscoveredDevice& device,
      const std::vector<net::discovery::AdapterInfo>& adapters,
      std::string_view localHostname
  );

  /// Returns true if on-demand GVfs SMB share browsing is applicable for `device`.
  [[nodiscard]] bool canBrowseSmbShares(const net::discovery::DiscoveredDevice& device);

  /// Filters local host duplicates, refines names/classifications/management URLs, preserves
  /// mounted destinations, and sorts devices deterministically for stable Map/Grid/List
  /// presentation.
  void prepareSnapshotForPresentation(
      net::discovery::NetworkDiscoverySnapshot& snapshot,
      std::string_view localHostname
  );

} // namespace filemanager::network

#pragma once

#include <cstdint>
#include <net/discovery/types.h>

namespace filemanager::network {

  /// Outcome of activating (opening/double-clicking) a discovered device in the Network Explorer.
  enum class DeviceActivationAction : std::uint8_t {
    OpenSingleDestination,
    ShowMultipleDestinationsInPreview,
    ShowInfrastructureInPreview,
    ShowInfoInPreview,
  };

  /// Determines how activating a device should behave based on its destinations and management
  /// metadata.
  [[nodiscard]] inline DeviceActivationAction
  decideDeviceActivation(const net::discovery::DiscoveredDevice& device) {
    if (device.destinations.size() == 1)
      return DeviceActivationAction::OpenSingleDestination;
    if (device.destinations.size() > 1)
      return DeviceActivationAction::ShowMultipleDestinationsInPreview;
    if (device.managementUrl.has_value() && !device.managementUrl->empty())
      return DeviceActivationAction::ShowInfrastructureInPreview;
    return DeviceActivationAction::ShowInfoInPreview;
  }

  /// Returns a human-readable label for a device kind.
  [[nodiscard]] inline const char* deviceKindLabel(net::discovery::DeviceKind kind) {
    switch (kind) {
    case net::discovery::DeviceKind::Router:
      return "Router";
    case net::discovery::DeviceKind::Switch:
      return "Switch";
    case net::discovery::DeviceKind::Modem:
      return "Modem";
    case net::discovery::DeviceKind::FileServer:
      return "File Server";
    case net::discovery::DeviceKind::Workstation:
      return "Workstation";
    case net::discovery::DeviceKind::MediaDevice:
      return "Media Device";
    case net::discovery::DeviceKind::Printer:
      return "Printer";
    case net::discovery::DeviceKind::Unknown:
      break;
    }
    return "Network Device";
  }

  /// Returns a Tabler icon name appropriate for a device kind.
  [[nodiscard]] inline const char*
  deviceKindIcon(net::discovery::DeviceKind kind, bool isGateway = false) {
    if (isGateway && kind == net::discovery::DeviceKind::Unknown)
      return "router";
    switch (kind) {
    case net::discovery::DeviceKind::Router:
    case net::discovery::DeviceKind::Modem:
      return "router";
    case net::discovery::DeviceKind::Switch:
      return "network";
    case net::discovery::DeviceKind::FileServer:
      return "server";
    case net::discovery::DeviceKind::Workstation:
      return "device-desktop";
    case net::discovery::DeviceKind::MediaDevice:
      return "device-tv";
    case net::discovery::DeviceKind::Printer:
      return "printer";
    case net::discovery::DeviceKind::Unknown:
      break;
    }
    return "devices";
  }

} // namespace filemanager::network

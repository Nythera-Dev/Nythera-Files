#pragma once

#include "filemanager/places/places_model.h"
#include "net/discovery/types.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace filemanager {

  struct ParsedNetworkUri {
    net::discovery::FilesystemProtocol protocol = net::discovery::FilesystemProtocol::Smb;
    std::string host;
    std::optional<std::uint16_t> port;
    std::string shareOrPath;
  };

  // Parses smb://host[:port][/share[/...]] and nfs://host[:port][/export[/...]].
  [[nodiscard]] std::optional<ParsedNetworkUri> parseNetworkUri(std::string_view uri);

  // Matches a remote smb:// or nfs:// URI against already-mounted network Places.
  [[nodiscard]] std::optional<std::filesystem::path> matchMountedPlace(
      std::string_view uri,
      const std::vector<Place>& places,
      std::span<const std::string> deviceAddresses = {},
      std::span<const std::string> deviceHostnames = {}
  );

  // Populates mountedPath on matching FilesystemDestinations and attaches MountedLocal
  // destinations for mounted network Places whose host matches a discovered device.
  void enrichDevicesWithMountedPlaces(
      std::vector<net::discovery::DiscoveredDevice>& devices,
      const std::vector<Place>& places
  );

  // Builds a child smb://host[:port]/share URI preserving any non-standard port.
  [[nodiscard]] std::string buildSmbChildUri(std::string_view hostUri, std::string_view shareName);

} // namespace filemanager

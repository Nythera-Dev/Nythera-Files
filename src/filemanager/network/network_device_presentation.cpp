#include "filemanager/network/network_device_presentation.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <unistd.h>

namespace filemanager::network {

  namespace {

    [[nodiscard]] std::string asciiLower(std::string_view text) {
      std::string out;
      out.reserve(text.size());
      for (const char character : text) {
        const auto ch = static_cast<unsigned char>(character);
        out.push_back(static_cast<char>(std::tolower(ch)));
      }
      return out;
    }

    [[nodiscard]] std::string stripLocalDomain(std::string_view host) {
      while (!host.empty() && host.back() == '.')
        host.remove_suffix(1);
      if (host.ends_with(".local"))
        host.remove_suffix(6);
      return std::string(host);
    }

    [[nodiscard]] bool isHexChar(char ch) noexcept {
      return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
    }

    [[nodiscard]] bool
    isIpLiteral(std::string_view text, const net::discovery::DiscoveredDevice& device) {
      return std::ranges::contains(device.ipv4Addresses, text)
          || std::ranges::contains(device.ipv6Addresses, text);
    }

    [[nodiscard]] std::string meaningfulName(std::string_view value) {
      constexpr std::string_view whitespace = " \t\r\n";
      const auto first = value.find_first_not_of(whitespace);
      if (first == std::string_view::npos)
        return {};
      value = value.substr(first, value.find_last_not_of(whitespace) - first + 1);
      std::string name = stripLocalDomain(value);
      const std::string lower = asciiLower(name);
      if (lower.empty()
          || lower == "none"
          || lower == "null"
          || lower == "unknown"
          || lower == "unknown device"
          || lower == "n/a"
          || lower == "localhost"
          || lower == "spotifyconnect"
          || looksLikeUuidOrHexIdentifier(name)) {
        return {};
      }
      // Some service instances append a long opaque ID to their model name.
      const auto suffix = name.find_last_of(' ');
      const auto longId = name.find_last_of("-_");
      if (longId != std::string::npos
          && (suffix == std::string::npos || longId > suffix)
          && looksLikeUuidOrHexIdentifier(std::string_view(name).substr(longId + 1))) {
        return {};
      }
      return name;
    }

    [[nodiscard]] std::string
    extractTxtValue(const std::vector<std::string>& notes, std::string_view prefix) {
      for (const auto& note : notes) {
        if (note.starts_with(prefix)) {
          if (auto name = meaningfulName(std::string_view(note).substr(prefix.size()));
              !name.empty())
            return name;
        }
      }
      return {};
    }

    [[nodiscard]] bool containsAnyToken(
        std::string_view haystackLower,
        std::initializer_list<std::string_view> tokens
    ) {
      return std::ranges::any_of(tokens, [haystackLower](std::string_view token) {
        return haystackLower.contains(token);
      });
    }

    [[nodiscard]] std::string
    combinedSearchTextLower(const net::discovery::DiscoveredDevice& device) {
      std::string text;
      auto append = [&text](std::string_view part) {
        if (part.empty())
          return;
        if (!text.empty())
          text.push_back(' ');
        text.append(asciiLower(part));
      };
      append(device.displayName);
      for (const auto& h : device.hostnames)
        append(h);
      for (const auto& n : device.metadataNotes)
        append(n);
      return text;
    }

    [[nodiscard]] bool
    hasService(const std::vector<std::string>& services, std::string_view needle) {
      const std::string lowerNeedle = asciiLower(needle);
      return std::ranges::any_of(services, [&lowerNeedle](const auto& service) {
        return asciiLower(service).contains(lowerNeedle);
      });
    }

    [[nodiscard]] bool hasPort(const std::vector<std::uint16_t>& ports, std::uint16_t port) {
      return std::ranges::find(ports, port) != ports.end();
    }

    [[nodiscard]] int kindSortPriority(net::discovery::DeviceKind kind) noexcept {
      switch (kind) {
      case net::discovery::DeviceKind::Router:
        return 0;
      case net::discovery::DeviceKind::Modem:
        return 1;
      case net::discovery::DeviceKind::Switch:
        return 2;
      case net::discovery::DeviceKind::FileServer:
        return 3;
      case net::discovery::DeviceKind::Workstation:
        return 4;
      case net::discovery::DeviceKind::Printer:
        return 5;
      case net::discovery::DeviceKind::MediaDevice:
        return 6;
      case net::discovery::DeviceKind::Unknown:
        return 7;
      }
      return 8;
    }

  } // namespace

  std::string_view deviceLabelKey(const net::discovery::DiscoveredDevice& device) {
    // NytheraLib already derives this ID from a normalized MAC, then IPv4 or
    // IPv6. A merged record with conflicting MACs has no unambiguous label.
    const std::string_view id = device.id;
    if (device.macAddresses.size() == 1 && id.starts_with("mac:"))
      return id;
    if (device.macAddresses.empty() && (id.starts_with("ip4:") || id.starts_with("ip6:")))
      return id;
    return {};
  }

  std::string_view
  presentedDeviceName(const net::discovery::DiscoveredDevice& device, const DeviceLabels& labels) {
    const auto key = deviceLabelKey(device);
    if (!key.empty()) {
      const auto label = labels.find(device.id);
      if (label != labels.end() && !label->second.empty())
        return label->second;
    }
    return device.displayName.empty() ? device.id : device.displayName;
  }

  std::string_view primaryMacAddress(const net::discovery::DiscoveredDevice& device) {
    if (device.macAddresses.empty())
      return {};
    return device.macAddresses.front();
  }

  std::string localHostDisplayName() {
    std::array<char, 256> buf{};
    if (::gethostname(buf.data(), buf.size() - 1) == 0) {
      buf.back() = '\0';
      std::string host = stripLocalDomain(buf.data());
      if (!host.empty())
        return host;
    }
    return "This PC";
  }

  bool looksLikeUuidOrHexIdentifier(std::string_view text) {
    if (text.empty())
      return false;
    if (asciiLower(text).starts_with("urn:uuid:"))
      return true;

    // Strip surrounding braces if any.
    if (text.size() >= 2 && text.front() == '{' && text.back() == '}') {
      text.remove_prefix(1);
      text.remove_suffix(1);
    }

    // Standard 8-4-4-4-12 UUID
    if (text.size() == 36
        && text[8] == '-'
        && text[13] == '-'
        && text[18] == '-'
        && text[23] == '-') {
      bool allHex = true;
      for (std::size_t i = 0; i < text.size(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23)
          continue;
        if (!isHexChar(text[i])) {
          allHex = false;
          break;
        }
      }
      if (allHex)
        return true;
    }

    // Long hex / hyphenated opaque device IDs (e.g., UPnP/WSD/mDNS UUID fragments)
    if (text.size() >= 16) {
      std::size_t hexCount = 0;
      std::size_t dashCount = 0;
      bool onlyHexOrSep = true;
      for (const char ch : text) {
        if (isHexChar(ch)) {
          ++hexCount;
        } else if (ch == '-' || ch == '_') {
          ++dashCount;
        } else {
          onlyHexOrSep = false;
          break;
        }
      }
      if (onlyHexOrSep && ((dashCount >= 2 && hexCount >= 12) || hexCount >= 20))
        return true;
    }

    return false;
  }

  std::string resolveDisplayName(const net::discovery::DiscoveredDevice& device) {
    if (const auto friendly = extractTxtValue(device.metadataNotes, "fn=");
        !friendly.empty() && !isIpLiteral(friendly, device))
      return friendly;

    std::string model;
    for (const std::string_view key : {"md=", "model=", "ty="}) {
      model = extractTxtValue(device.metadataNotes, key);
      if (!model.empty() && !isIpLiteral(model, device))
        break;
      model.clear();
    }

    auto name = meaningfulName(device.displayName);
    if (!name.empty()
        && !isIpLiteral(name, device)
        && std::ranges::find(device.macAddresses, name) == device.macAddresses.end()) {
      // An advertised model is clearer than a service instance that embeds it in a
      // manufacturer-prefixed or suffixed composite.
      if (!model.empty() && asciiLower(name).contains(asciiLower(model)))
        return model;
      return name;
    }
    if (!model.empty())
      return model;

    for (const auto& host : device.hostnames) {
      const auto clean = meaningfulName(host);
      if (!clean.empty() && !isIpLiteral(clean, device))
        return clean;
    }

    if (!device.ipv4Addresses.empty())
      return device.ipv4Addresses.front();
    if (!device.ipv6Addresses.empty())
      return device.ipv6Addresses.front();
    if (!device.macAddresses.empty())
      return device.macAddresses.front();
    return "Network Device";
  }

  net::discovery::DeviceKind
  classifyDeviceForPresentation(const net::discovery::DiscoveredDevice& device) {
    const std::string text = combinedSearchTextLower(device);

    const bool looksLikeRouter = device.isGateway
        || containsAnyToken(text,
                            {"zenwifi",  "rt-ax",   "rt-ac",   "router", "gateway",   "unifi",
                             "udm",      "usg",     "openwrt", "fritz",  "pfsense",   "opnsense",
                             "mikrotik", "orbi",    "deco",    "eero",   "nighthawk", "asus",
                             "linksys",  "netgear", "tp-link", "archer", "et12",      "xt8",
                             "xt12",     "ax86"});
    if (looksLikeRouter || device.kind == net::discovery::DeviceKind::Router)
      return net::discovery::DeviceKind::Router;

    if (device.kind == net::discovery::DeviceKind::Modem
        || containsAnyToken(text, {"modem", "ont ", "arris", "surfboard"})) {
      return net::discovery::DeviceKind::Modem;
    }

    if (device.kind == net::discovery::DeviceKind::Switch
        || containsAnyToken(text, {"managed switch", "switch"})) {
      return net::discovery::DeviceKind::Switch;
    }

    if (device.kind == net::discovery::DeviceKind::FileServer
        || !device.destinations.empty()
        || hasPort(device.openPorts, 445)
        || hasPort(device.openPorts, 139)
        || hasPort(device.openPorts, 2049)
        || hasService(device.avahiServices, "_smb._tcp")
        || hasService(device.avahiServices, "_nfs._tcp")
        || containsAnyToken(text, {"nas", "synology", "qnap", "truenas", "unraid", "fileserver"})) {
      return net::discovery::DeviceKind::FileServer;
    }

    if (device.kind == net::discovery::DeviceKind::Printer
        || hasService(device.avahiServices, "_ipp._tcp")
        || hasService(device.avahiServices, "_ipps._tcp")
        || hasService(device.avahiServices, "_printer._tcp")
        || hasService(device.avahiServices, "_pdl-datastream._tcp")
        || containsAnyToken(
            text,
            {"printer", "laserjet", "officejet", "deskjet", "epson", "brother", "canon", "pixma"}
        )) {
      return net::discovery::DeviceKind::Printer;
    }

    if (device.kind == net::discovery::DeviceKind::MediaDevice
        || hasService(device.avahiServices, "_googlecast._tcp")
        || hasService(device.avahiServices, "_airplay._tcp")
        || hasService(device.avahiServices, "_raop._tcp")
        || hasService(device.avahiServices, "_roku-rcp._tcp")
        || hasService(device.avahiServices, "_spotify-connect._tcp")
        || containsAnyToken(
            text,
            {"roku",
             "spotify",
             "chromecast",
             "appletv",
             "apple tv",
             "shield",
             "sonos",
             "bravia",
             "webos",
             "tizen",
             "homepod",
             "echo",
             "nest"}
        )) {
      return net::discovery::DeviceKind::MediaDevice;
    }

    if (device.kind == net::discovery::DeviceKind::Workstation
        || hasService(device.avahiServices, "_workstation._tcp")
        || hasService(device.avahiServices, "_sftp-ssh._tcp")
        || hasService(device.avahiServices, "_ssh._tcp")
        || net::discovery::hasSource(
            device.sourcesMask,
            net::discovery::DiscoverySource::WsDiscovery
        )) {
      return net::discovery::DeviceKind::Workstation;
    }

    return net::discovery::DeviceKind::Unknown;
  }

  std::optional<std::string> resolveManagementUrlForPresentation(
      const net::discovery::DiscoveredDevice& device,
      net::discovery::DeviceKind kind
  ) {
    if (kind != net::discovery::DeviceKind::Router
        && kind != net::discovery::DeviceKind::Switch
        && kind != net::discovery::DeviceKind::Modem) {
      return std::nullopt;
    }
    if (device.managementUrl.has_value() && !device.managementUrl->empty())
      return device.managementUrl;
    if (!device.ipv4Addresses.empty())
      return "http://" + device.ipv4Addresses.front() + "/";
    if (!device.ipv6Addresses.empty())
      return "http://[" + device.ipv6Addresses.front() + "]/";
    return std::nullopt;
  }

  bool isLocalHostDevice(
      const net::discovery::DiscoveredDevice& device,
      const std::vector<net::discovery::AdapterInfo>& adapters,
      std::string_view localHostname
  ) {
    for (const auto& adapter : adapters) {
      for (const auto& subnet : adapter.subnets) {
        if (subnet.address.empty())
          continue;
        if (std::ranges::find(device.ipv4Addresses, subnet.address) != device.ipv4Addresses.end())
          return true;
        if (std::ranges::find(device.ipv6Addresses, subnet.address) != device.ipv6Addresses.end())
          return true;
      }
      if (!adapter.macAddress.empty()) {
        const std::string localMac = asciiLower(adapter.macAddress);
        for (const auto& mac : device.macAddresses) {
          if (asciiLower(mac) == localMac)
            return true;
        }
      }
    }

    if (!localHostname.empty()) {
      const std::string localLower = asciiLower(stripLocalDomain(localHostname));
      for (const auto& host : device.hostnames) {
        if (asciiLower(stripLocalDomain(host)) == localLower)
          return true;
      }
    }
    return false;
  }

  bool canBrowseSmbShares(const net::discovery::DiscoveredDevice& device) {
    if (hasService(device.avahiServices, "_smb._tcp"))
      return true;
    if (hasPort(device.openPorts, 445) || hasPort(device.openPorts, 139))
      return true;
    if (net::discovery::hasSource(device.sourcesMask, net::discovery::DiscoverySource::WsDiscovery))
      return true;
    if (device.kind == net::discovery::DeviceKind::FileServer
        || device.kind == net::discovery::DeviceKind::Workstation) {
      return true;
    }
    return std::ranges::any_of(device.destinations, [](const auto& dest) {
      return dest.protocol == net::discovery::FilesystemProtocol::Smb
          || dest.protocol == net::discovery::FilesystemProtocol::MountedLocal;
    });
  }

  void prepareSnapshotForPresentation(
      net::discovery::NetworkDiscoverySnapshot& snapshot,
      std::string_view localHostname
  ) {
    std::erase_if(
        snapshot.devices,
        [&snapshot, localHostname](const net::discovery::DiscoveredDevice& dev) {
          return isLocalHostDevice(dev, snapshot.adapters, localHostname);
        }
    );

    for (auto& dev : snapshot.devices) {
      dev.kind = classifyDeviceForPresentation(dev);
      dev.displayName = resolveDisplayName(dev);
      dev.managementUrl = resolveManagementUrlForPresentation(dev, dev.kind);
    }

    std::ranges::sort(
        snapshot.devices,
        [](const net::discovery::DiscoveredDevice& a, const net::discovery::DiscoveredDevice& b) {
          if (a.isGateway != b.isGateway)
            return a.isGateway > b.isGateway;
          const int pa = kindSortPriority(a.kind);
          const int pb = kindSortPriority(b.kind);
          if (pa != pb)
            return pa < pb;
          return a.id < b.id;
        }
    );
  }

} // namespace filemanager::network

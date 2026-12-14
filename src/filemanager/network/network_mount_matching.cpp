#include "filemanager/network/network_mount_matching.h"

#include "net/discovery/network_interfaces.h"

#include <algorithm>
#include <cctype>
#include <charconv>

namespace filemanager {
  namespace {

    std::string asciiLower(std::string_view text) {
      std::string out;
      out.reserve(text.size());
      for (const char ch : text)
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
      return out;
    }

    std::string normalizeHostKey(std::string_view host) {
      if (host.size() >= 2 && host.front() == '[' && host.back() == ']')
        host = host.substr(1, host.size() - 2);
      if (const std::string ip = net::discovery::normalizeIpAddress(host); !ip.empty())
        return ip;
      return net::discovery::normalizeHostname(host);
    }

    std::string trimSlashes(std::string_view path) {
      while (!path.empty() && path.front() == '/')
        path.remove_prefix(1);
      while (!path.empty() && path.back() == '/')
        path.remove_suffix(1);
      return std::string(path);
    }

    bool placeMatchesProtocol(const Place& place, net::discovery::FilesystemProtocol proto) {
      const auto fs = asciiLower(place.filesystemType);
      if (proto == net::discovery::FilesystemProtocol::Smb)
        return fs == "cifs"
            || fs == "smb3"
            || fs == "smbfs"
            || place.mountSource.starts_with("smb://")
            || place.mountSource.starts_with("//")
            || place.path.string().contains("smb-share:");
      if (proto == net::discovery::FilesystemProtocol::Nfs)
        return fs == "nfs"
            || fs == "nfs4"
            || place.mountSource.starts_with("nfs://")
            || place.mountSource.contains(":/")
            || place.path.string().contains("/nfs:");
      return false;
    }

    struct MountSourceIdentity {
      net::discovery::FilesystemProtocol protocol = net::discovery::FilesystemProtocol::Smb;
      std::string host;
      std::string shareOrPath;
    };

    std::optional<MountSourceIdentity> parseMountSource(const Place& place) {
      if (!place.mounted || !place.network || place.path.empty())
        return std::nullopt;

      const std::string& src = place.mountSource;
      if (src.starts_with("smb://") || src.starts_with("nfs://")) {
        if (const auto parsed = parseNetworkUri(src)) {
          return MountSourceIdentity{
              .protocol = parsed->protocol,
              .host = normalizeHostKey(parsed->host),
              .shareOrPath = trimSlashes(parsed->shareOrPath),
          };
        }
      }

      const auto fs = asciiLower(place.filesystemType);
      if (src.starts_with("//")) {
        const std::string_view rest(src.data() + 2, src.size() - 2);
        const auto slash = rest.find('/');
        if (slash != std::string_view::npos) {
          return MountSourceIdentity{
              .protocol = net::discovery::FilesystemProtocol::Smb,
              .host = normalizeHostKey(rest.substr(0, slash)),
              .shareOrPath = trimSlashes(rest.substr(slash + 1)),
          };
        }
      }

      if (fs == "nfs" || fs == "nfs4") {
        std::string_view hostPart;
        std::string_view pathPart;
        if (src.starts_with('[')) {
          const auto close = src.find("]:");
          if (close != std::string::npos) {
            hostPart = std::string_view(src).substr(1, close - 1);
            pathPart = std::string_view(src).substr(close + 2);
          }
        } else {
          const auto colon = src.find(":/");
          if (colon != std::string::npos) {
            hostPart = std::string_view(src).substr(0, colon);
            pathPart = std::string_view(src).substr(colon + 1);
          }
        }
        if (!hostPart.empty()) {
          return MountSourceIdentity{
              .protocol = net::discovery::FilesystemProtocol::Nfs,
              .host = normalizeHostKey(hostPart),
              .shareOrPath = trimSlashes(pathPart),
          };
        }
      }

      const std::string pathStr = place.path.filename().string();
      if (pathStr.starts_with("smb-share:")) {
        std::string host;
        std::string share;
        std::string_view rest(pathStr.data() + 10, pathStr.size() - 10);
        while (!rest.empty()) {
          const auto comma = rest.find(',');
          const auto token = rest.substr(0, comma);
          if (token.starts_with("server="))
            host = normalizeHostKey(token.substr(7));
          else if (token.starts_with("share="))
            share = trimSlashes(token.substr(6));
          if (comma == std::string_view::npos)
            break;
          rest.remove_prefix(comma + 1);
        }
        if (!host.empty()) {
          return MountSourceIdentity{
              .protocol = net::discovery::FilesystemProtocol::Smb,
              .host = std::move(host),
              .shareOrPath = std::move(share),
          };
        }
      }

      return std::nullopt;
    }

    bool hostMatches(
        const std::string& targetHost,
        const std::string& sourceHost,
        std::span<const std::string> deviceAddresses,
        std::span<const std::string> deviceHostnames
    ) {
      if (targetHost.empty() || sourceHost.empty())
        return false;
      if (targetHost == sourceHost)
        return true;

      bool targetKnownToDevice = false;
      bool sourceKnownToDevice = false;
      for (const auto& addr : deviceAddresses) {
        const auto norm = normalizeHostKey(addr);
        if (norm == targetHost)
          targetKnownToDevice = true;
        if (norm == sourceHost)
          sourceKnownToDevice = true;
      }
      for (const auto& name : deviceHostnames) {
        const auto norm = normalizeHostKey(name);
        if (norm == targetHost)
          targetKnownToDevice = true;
        if (norm == sourceHost)
          sourceKnownToDevice = true;
      }
      return targetKnownToDevice && sourceKnownToDevice;
    }

  } // namespace

  std::optional<ParsedNetworkUri> parseNetworkUri(std::string_view uri) {
    ParsedNetworkUri parsed;
    if (uri.starts_with("smb://")) {
      parsed.protocol = net::discovery::FilesystemProtocol::Smb;
      uri.remove_prefix(6);
    } else if (uri.starts_with("nfs://")) {
      parsed.protocol = net::discovery::FilesystemProtocol::Nfs;
      uri.remove_prefix(6);
    } else {
      return std::nullopt;
    }

    const auto slashPos = uri.find('/');
    const std::string_view authority =
        slashPos == std::string_view::npos ? uri : uri.substr(0, slashPos);
    const std::string_view path =
        slashPos == std::string_view::npos ? std::string_view{} : uri.substr(slashPos);
    if (authority.empty())
      return std::nullopt;

    std::string_view hostPart = authority;
    if (const auto atPos = hostPart.rfind('@'); atPos != std::string_view::npos)
      hostPart.remove_prefix(atPos + 1);

    if (hostPart.starts_with('[')) {
      const auto closeBracket = hostPart.find(']');
      if (closeBracket == std::string_view::npos)
        return std::nullopt;
      parsed.host = std::string(hostPart.substr(1, closeBracket - 1));
      const auto remainder = hostPart.substr(closeBracket + 1);
      if (remainder.starts_with(':')) {
        std::uint16_t port = 0;
        const auto portView = remainder.substr(1);
        const auto res = std::from_chars(portView.data(), portView.data() + portView.size(), port);
        if (res.ec != std::errc{} || res.ptr != portView.data() + portView.size() || port == 0)
          return std::nullopt;
        parsed.port = port;
      } else if (!remainder.empty()) {
        return std::nullopt;
      }
    } else {
      const auto colonPos = hostPart.rfind(':');
      if (colonPos != std::string_view::npos) {
        parsed.host = std::string(hostPart.substr(0, colonPos));
        const auto portView = hostPart.substr(colonPos + 1);
        std::uint16_t port = 0;
        const auto res = std::from_chars(portView.data(), portView.data() + portView.size(), port);
        if (res.ec != std::errc{} || res.ptr != portView.data() + portView.size() || port == 0)
          return std::nullopt;
        parsed.port = port;
      } else {
        parsed.host = std::string(hostPart);
      }
    }

    if (parsed.host.empty())
      return std::nullopt;
    parsed.shareOrPath = std::string(path);
    return parsed;
  }

  std::optional<std::filesystem::path> matchMountedPlace(
      std::string_view uri,
      const std::vector<Place>& places,
      std::span<const std::string> deviceAddresses,
      std::span<const std::string> deviceHostnames
  ) {
    const auto parsed = parseNetworkUri(uri);
    if (!parsed)
      return std::nullopt;

    const std::string targetHost = normalizeHostKey(parsed->host);
    const std::string targetShare = trimSlashes(parsed->shareOrPath);

    for (const auto& place : places) {
      if (!place.mounted || !place.network || place.path.empty())
        continue;
      if (!placeMatchesProtocol(place, parsed->protocol))
        continue;
      const auto src = parseMountSource(place);
      if (!src)
        continue;
      if (!hostMatches(targetHost, src->host, deviceAddresses, deviceHostnames))
        continue;

      if (targetShare.empty()) {
        if (src->shareOrPath.empty())
          return place.path;
        continue;
      }
      if (asciiLower(targetShare) == asciiLower(src->shareOrPath))
        return place.path;
    }
    return std::nullopt;
  }

  void enrichDevicesWithMountedPlaces(
      std::vector<net::discovery::DiscoveredDevice>& devices,
      const std::vector<Place>& places
  ) {
    for (auto& device : devices) {
      std::vector<std::string> allIps = device.ipv4Addresses;
      allIps.insert(allIps.end(), device.ipv6Addresses.begin(), device.ipv6Addresses.end());

      for (auto& dest : device.destinations) {
        if (dest.mountedPath.empty() && !dest.uri.empty()) {
          if (const auto mounted = matchMountedPlace(dest.uri, places, allIps, device.hostnames))
            dest.mountedPath = mounted->string();
        }
      }

      for (const auto& place : places) {
        const auto src = parseMountSource(place);
        if (!src)
          continue;
        bool matchesDevice = false;
        for (const auto& ip : allIps) {
          if (normalizeHostKey(ip) == src->host) {
            matchesDevice = true;
            break;
          }
        }
        if (!matchesDevice) {
          for (const auto& host : device.hostnames) {
            if (normalizeHostKey(host) == src->host) {
              matchesDevice = true;
              break;
            }
          }
        }
        if (!matchesDevice)
          continue;

        const bool alreadyRepresented =
            std::ranges::any_of(device.destinations, [&](const auto& d) {
              return d.mountedPath == place.path.string();
            });
        if (!alreadyRepresented) {
          device.destinations.push_back(
              net::discovery::FilesystemDestination{
                  .protocol = net::discovery::FilesystemProtocol::MountedLocal,
                  .label = place.label,
                  .uri = place.mountSource,
                  .mountedPath = place.path.string(),
              }
          );
        }
      }
    }
  }

  std::string buildSmbChildUri(std::string_view hostUri, std::string_view shareName) {
    const auto parsed = parseNetworkUri(hostUri);
    if (!parsed)
      return {};
    std::string out = "smb://";
    if (parsed->host.contains(':'))
      out += "[" + parsed->host + "]";
    else
      out += parsed->host;
    if (parsed->port && *parsed->port != 445)
      out += ":" + std::to_string(*parsed->port);
    out += "/" + trimSlashes(shareName);
    return out;
  }

} // namespace filemanager

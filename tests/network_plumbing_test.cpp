#include "filemanager/file_breadcrumbs.h"
#include "filemanager/network/network_discovery_controller.h"
#include "filemanager/network/network_mount_matching.h"
#include "filemanager/settings/optional_dependencies.h"
#include "filemanager/tab_presentation.h"
#include "test_isolation.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <gio/gio.h>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

int main() {
  using namespace filemanager;
  using namespace net::discovery;
  using namespace std::chrono_literals;

  const nythera::test::ScopedTestEnv env({.prefix = "files-net-plumbing", .setXdgDirs = true});
  const nythera::test::ScopedEnvVar vfs("GIO_USE_VFS", "local");
  const nythera::test::ScopedEnvVar dbus("DBUS_SESSION_BUS_ADDRESS", "");

  // 1. URI parsing (standard + non-standard ports, IPv6 bracketed hosts, invalid URIs)
  {
    const auto smbDefault = parseNetworkUri("smb://192.168.50.11/Media");
    TEST_CHECK(smbDefault.has_value());
    TEST_CHECK(smbDefault->protocol == FilesystemProtocol::Smb);
    TEST_CHECK(smbDefault->host == "192.168.50.11");
    TEST_CHECK(!smbDefault->port.has_value());
    TEST_CHECK(smbDefault->shareOrPath == "/Media");

    const auto smbCustom = parseNetworkUri("smb://nas.local:4445/Backups");
    TEST_CHECK(smbCustom.has_value());
    TEST_CHECK(smbCustom->port == std::optional<std::uint16_t>(4445));
    TEST_CHECK(smbCustom->shareOrPath == "/Backups");

    const auto nfsIpv6 = parseNetworkUri("nfs://[fd9a::20]:12049/srv/exports");
    TEST_CHECK(nfsIpv6.has_value());
    TEST_CHECK(nfsIpv6->protocol == FilesystemProtocol::Nfs);
    TEST_CHECK(nfsIpv6->host == "fd9a::20");
    TEST_CHECK(nfsIpv6->port == std::optional<std::uint16_t>(12049));
    TEST_CHECK(nfsIpv6->shareOrPath == "/srv/exports");

    TEST_CHECK(!parseNetworkUri("http://192.168.50.1/").has_value());
    TEST_CHECK(!parseNetworkUri("smb://").has_value());
    TEST_CHECK(buildSmbChildUri("smb://192.168.50.11:4445/", "Public") == "smb://192.168.50.11:4445/Public");
    TEST_CHECK(buildSmbChildUri("smb://192.168.50.11/", "Public") == "smb://192.168.50.11/Public");
  }

  // 2. Mounted place matching and device enrichment
  {
    Place smbPlace;
    smbPlace.label = "Media";
    smbPlace.network = true;
    smbPlace.mounted = true;
    smbPlace.filesystemType = "cifs";
    smbPlace.mountSource = "//192.168.50.11/Media";
    smbPlace.path = "/mnt/media";

    Place nfsPlace;
    nfsPlace.label = "Exports";
    nfsPlace.network = true;
    nfsPlace.mounted = true;
    nfsPlace.filesystemType = "nfs4";
    nfsPlace.mountSource = "fileserver.local:/srv/exports";
    nfsPlace.path = "/mnt/exports";

    Place gvfsPlace;
    gvfsPlace.label = "GVfsDocs";
    gvfsPlace.network = true;
    gvfsPlace.mounted = true;
    gvfsPlace.filesystemType = "fuse.gvfsd-fuse";
    gvfsPlace.path = "/run/user/1000/gvfs/smb-share:server=nas.local,share=Docs";

    const std::vector<Place> places{smbPlace, nfsPlace, gvfsPlace};

    TEST_CHECK(matchMountedPlace("smb://192.168.50.11/media", places) == std::optional<fs::path>("/mnt/media"));
    TEST_CHECK(
        matchMountedPlace("nfs://fileserver.local:12049/srv/exports", places) == std::optional<fs::path>("/mnt/exports")
    );
    TEST_CHECK(
        matchMountedPlace("smb://nas/Docs", places)
        == std::optional<fs::path>("/run/user/1000/gvfs/smb-share:server=nas.local,share=Docs")
    );
    TEST_CHECK(!matchMountedPlace("smb://192.168.50.11/Other", places).has_value());

    DiscoveredDevice nas;
    nas.id = "ip4:192.168.50.11";
    nas.ipv4Addresses = {"192.168.50.11"};
    nas.hostnames = {"nas"};
    nas.destinations.push_back(
        FilesystemDestination{
            .protocol = FilesystemProtocol::Smb,
            .label = "Media",
            .uri = "smb://192.168.50.11/Media",
            .mountedPath = {},
        }
    );
    std::vector<DiscoveredDevice> devices{nas};
    enrichDevicesWithMountedPlaces(devices, places);
    TEST_CHECK(devices[0].destinations[0].mountedPath == "/mnt/media");
    TEST_CHECK(devices[0].destinations.size() == 2);
    TEST_CHECK(devices[0].destinations[1].protocol == FilesystemProtocol::MountedLocal);
    TEST_CHECK(devices[0].destinations[1].mountedPath == "/run/user/1000/gvfs/smb-share:server=nas.local,share=Docs");
  }

  // 3. network:/ virtual location & capabilities
  {
    TEST_CHECK(isNetworkTabPath("network:"));
    TEST_CHECK(isNetworkTabPath("network:/"));
    TEST_CHECK(!isNetworkTabPath("/network"));
    TEST_CHECK(normalizeTabPath("network:") == fs::path("network:/"));
    TEST_CHECK(tabDisplayLabel("network:/", "/home/test") == "Network");
    TEST_CHECK(tabTooltipForPath("network:/") == "Network");
    const auto crumbs = fileBreadcrumbs("network:/");
    TEST_CHECK(crumbs.size() == 1 && crumbs[0].label == "Network" && crumbs[0].path == fs::path("network:/"));

    const auto caps = TabCapabilities::forNetwork();
    TEST_CHECK(!caps.canCreate && !caps.canMutate && !caps.canDragSource && !caps.canAcceptDrop);
  }

  // 4. NetworkDiscoveryController lifecycle (initial scan, coalescing, main-loop delivery, mount enrichment)
  {
    std::atomic<bool> release{false};
    NetworkDiscoveryService::Providers providers{
        .readSystem = [] { return NetworkSystemSnapshot{}; },
        .runWsDiscovery =
            [&release](const std::atomic<bool>& cancel, const std::function<void(DiscoveryObservation)>& onObs) {
              while (!release.load() && !cancel.load())
                std::this_thread::sleep_for(5ms);
              if (cancel.load())
                return WsDiscoveryResult{};
              DiscoveryObservation obs;
              obs.source = DiscoverySource::WsDiscovery;
              obs.displayName = "WIN-SERVER";
              obs.ipv4Addresses = {"192.168.50.25"};
              obs.destinations.push_back({FilesystemProtocol::Smb, "Share", "smb://192.168.50.25/Share", ""});
              onObs(obs);
              return WsDiscoveryResult{.observations = {obs}, .warnings = {}};
            },
        .runNmap = [](const std::vector<AdapterInfo>&, const std::shared_ptr<std::atomic<bool>>&,
                      const std::function<void(DiscoveryObservation)>&) { return NmapDiscoveryResult{}; },
        .runAvahi = [](const std::shared_ptr<std::atomic<bool>>&,
                       const std::function<void(DiscoveryObservation)>&) { return AvahiDiscoveryResult{}; },
        .isNmapAvailable = [] { return false; },
        .isAvahiAvailable = [] { return false; },
    };

    NetworkDiscoveryController controller(std::move(providers));
    controller.setPlacesProvider([] {
      Place p;
      p.label = "Share";
      p.network = true;
      p.mounted = true;
      p.filesystemType = "cifs";
      p.mountSource = "//192.168.50.25/Share";
      p.path = "/mnt/win-share";
      return std::vector<Place>{p};
    });

    bool sawFinal = false;
    controller.setOnSnapshotChanged([&](const NetworkDiscoverySnapshot& snap) {
      if (!snap.scanning && snap.devices.size() == 1)
        sawFinal = true;
    });

    TEST_CHECK(controller.startInitialScan());
    TEST_CHECK(!controller.startInitialScan());
    std::this_thread::sleep_for(15ms);
    TEST_CHECK(!controller.refresh()); // coalesces onto ongoing scan
    release.store(true);

    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (!sawFinal && std::chrono::steady_clock::now() < deadline) {
      if (!g_main_context_iteration(nullptr, false))
        std::this_thread::sleep_for(2ms);
    }
    TEST_CHECK(sawFinal);
    TEST_CHECK(controller.snapshot().devices.size() == 1);
    TEST_CHECK(controller.snapshot().devices[0].destinations[0].mountedPath == "/mnt/win-share");
    controller.shutdown();
  }

  // 5. OptionalDependency::Nmap and Avahi under isolated PATH
  {
    const fs::path binDir = env.work() / "opt-bin";
    fs::create_directories(binDir);
    const nythera::test::ScopedEnvVar pathVar("PATH", binDir.native());
    TEST_CHECK(!hasOptionalDependency(OptionalDependency::Nmap));
    TEST_CHECK(!hasOptionalDependency(OptionalDependency::Avahi));

    for (const auto* tool : {"nmap", "avahi-browse"}) {
      std::ofstream out(binDir / tool);
      out << "#!/bin/sh\nexit 0\n";
      out.close();
      fs::permissions(binDir / tool, fs::perms::owner_exec, fs::perm_options::add);
    }
    TEST_CHECK(hasOptionalDependency(OptionalDependency::Nmap));
    TEST_CHECK(hasOptionalDependency(OptionalDependency::Avahi));
  }

  return 0;
}

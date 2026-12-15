#include "filemanager/config/files_runtime_state.h"
#include "filemanager/dialogs/mount_prompt_dialog.h"
#include "filemanager/directory/directory_session.h"
#include "filemanager/navigation/file_breadcrumbs.h"
#include "filemanager/network/network_device_presentation.h"
#include "filemanager/network/network_discovery_controller.h"
#include "filemanager/network/network_mount_matching.h"
#include "filemanager/places/mount_prompt_helper.h"
#include "filemanager/settings/optional_dependencies.h"
#include "filemanager/workspace/tab_presentation.h"
#include "net/discovery/network_discovery_merger.h"
#include "test_isolation.h"
#include "test_main_context.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gio/gio.h>
#include <semaphore>
#include <string>
#include <vector>

namespace fs = std::filesystem;

int main() {
  using namespace filemanager;
  using namespace net::discovery;
  using namespace std::chrono_literals;

  const nythera::test::ScopedTestEnv env({.prefix = "files-net-plumbing", .setXdgDirs = true});
  const auto disabledBus = env.runtime() / "disabled-bus";
  const char* busAddress = std::getenv("DBUS_SESSION_BUS_ADDRESS");
  const char* vfs = std::getenv("GIO_USE_VFS");
  TEST_CHECK(busAddress && busAddress == "unix:path=" + disabledBus.string());
  TEST_CHECK(!fs::exists(disabledBus));

  {
    const std::vector<std::pair<std::string, int>> choices{
        {"Delete", 0},
        {"Cancel", 5},
        {"Quit", 2},
        {"Empty Wastebin", 4},
        {"Replace all", 3},
        {"Delete item", 1},
        {"OK", 6}
    };
    const auto places = mountDialogChoices(choices, MountPromptSource::Places);
    const auto network = mountDialogChoices(choices, MountPromptSource::Network);
    TEST_CHECK(places.size() == choices.size() && network.size() == choices.size());
    for (std::size_t i = 0; i < choices.size(); ++i) {
      const auto& [label, response] = choices[i];
      TEST_CHECK(places[i].label == label && places[i].response == response);
      TEST_CHECK(network[i].label == label && network[i].response == response);
      const auto base = label == "Cancel" ? DialogChoiceStyle::Cancel : DialogChoiceStyle::Normal;
      TEST_CHECK(network[i].style == base);
      TEST_CHECK(places[i].style == (i >= 2 && i <= 5 ? DialogChoiceStyle::Destructive : base));
    }
  }
  TEST_CHECK(vfs && std::string_view(vfs) == "local");

  {
    std::function<void(std::optional<std::string>)> answer;
    std::string question;
    bool masked = false;
    auto operation = createMountPromptOperation({
        .onTextPrompt = [&](const std::string&, std::string message, bool password, auto callback) {
          question = std::move(message);
          masked = password;
          answer = std::move(callback);
        },
    });
    std::vector<GMountOperationResult> replies;
    g_signal_connect(
        operation.get(),
        "reply",
        G_CALLBACK(+[](GMountOperation*, GMountOperationResult result, void* data) {
          static_cast<std::vector<GMountOperationResult>*>(data)->push_back(result);
        }),
        &replies
    );
    g_signal_emit_by_name(
        operation.get(),
        "ask-password",
        "Authentication Required",
        "kangy",
        "WORKGROUP",
        G_ASK_PASSWORD_NEED_USERNAME | G_ASK_PASSWORD_NEED_DOMAIN | G_ASK_PASSWORD_NEED_PASSWORD
    );
    while (g_main_context_iteration(nullptr, FALSE)) {
    }
    TEST_CHECK(replies.empty() && question.starts_with("Username"));
    auto submit = [&](std::optional<std::string> value) {
      auto response = std::exchange(answer, {});
      response(std::move(value));
    };
    submit(std::string{});
    TEST_CHECK(replies.empty() && question.starts_with("Domain"));
    submit(std::string{});
    TEST_CHECK(replies.empty() && masked && question == "Password");
    submit("fixture-password");
    while (g_main_context_iteration(nullptr, FALSE)) {
    }
    TEST_CHECK(replies == std::vector{G_MOUNT_OPERATION_HANDLED});
    TEST_CHECK(std::string_view(g_mount_operation_get_username(operation.get())) == "kangy");
    TEST_CHECK(std::string_view(g_mount_operation_get_domain(operation.get())) == "WORKGROUP");
    TEST_CHECK(
        std::string_view(g_mount_operation_get_password(operation.get())) == "fixture-password"
    );
  }

  {
    const std::string serverUri = "smb://nas.local/";
    const std::string shareUri = "smb://nas.local/Broly";
    TEST_CHECK(smbServerHost(serverUri) == "nas.local");
    TEST_CHECK(smbServerHost("smb://kangy@[fd9a::20]:4445") == "fd9a::20");
    TEST_CHECK(smbServerHost(shareUri).empty());
    TEST_CHECK(smbServerHost("smb://").empty());
    DirectorySession session(
        env.root(),
        {
            .browseSmbServer =
                [&](const std::string& uri, GCancellable* cancellable, const auto& complete) {
                  TEST_CHECK(uri == serverUri && !g_cancellable_is_cancelled(cancellable));
                  FileEntry share;
                  share.name = "Broly";
                  share.absPath = shareUri;
                  share.isDir = true;
                  complete({share}, {});
                },
        }
    );
    session.navigate(serverUri);
    TEST_CHECK(session.browsingSmbServer() && !session.browsingNetwork());
    TEST_CHECK(session.path().native() == serverUri && !session.canSearch());
    TEST_CHECK(normalizeTabPath(session.path()).native() == serverUri);
    TEST_CHECK(tabDisplayLabel(session.path(), env.root()) == "nas.local");
    TEST_CHECK(
        session.entries().size() == 1 && session.entries().front().absPath.native() == shareUri
    );
    TEST_CHECK(session.backHistory().back().path == env.root());
    TEST_CHECK(fileBreadcrumbs(session.path()).front().label == "nas.local");
  }

  {
    const auto path = env.root() / "network-zoom.toml";
    FilesRuntimeState gridWindow(path);
    FilesRuntimeState listWindow(path);
    TEST_CHECK(gridWindow.loadNetworkGridZoom() == 1.0F);
    TEST_CHECK(listWindow.loadNetworkListZoom() == 1.0F);
    TEST_CHECK(gridWindow.saveNetworkGridZoom(1.5F));
    TEST_CHECK(listWindow.saveNetworkListZoom(0.9F));

    FilesRuntimeState reopened(path);
    TEST_CHECK(reopened.loadNetworkGridZoom() == 1.5F);
    TEST_CHECK(reopened.loadNetworkListZoom() == 0.9F);
    TEST_CHECK(reopened.saveNetworkGridZoom(8.0F));

    FilesRuntimeState reopenedAgain(path);
    TEST_CHECK(reopenedAgain.loadNetworkGridZoom() == 3.0F);
    TEST_CHECK(reopenedAgain.loadNetworkListZoom() == 0.9F);
  }

  {
    using filemanager::network::deviceLabelKey;
    using filemanager::network::presentedDeviceName;
    NetworkDiscoveryMerger merger;
    const auto observe = [&](std::string_view mac, std::string_view ip) {
      DiscoveryObservation obs{
          .source = DiscoverySource::Nmap,
          .displayName = "Discovered Name",
          .hostnames = {"router.local"},
          .ipv4Addresses = {std::string(ip)}
      };
      if (!mac.empty())
        obs.macAddresses.emplace_back(mac);
      merger.addObservation(obs);
    };
    const auto device = [&] { return merger.buildSnapshot().devices.front(); };
    const auto statePath = env.root() / "device-labels.toml";
    FilesRuntimeState state(statePath);

    observe("AA:BB:CC:DD:EE:01", "192.0.2.1");
    const auto original = device();
    TEST_CHECK(deviceLabelKey(original) == "mac:aa:bb:cc:dd:ee:01");
    TEST_CHECK(filemanager::network::primaryMacAddress(original) == "aa:bb:cc:dd:ee:01");
    TEST_CHECK(state.saveNetworkDeviceLabel(deviceLabelKey(original), "Upstairs Router"));
    TEST_CHECK(state.saveNetworkDeviceLabel("ip4:192.0.2.1", "IP-only Device"));

    FilesRuntimeState reopened(statePath);
    auto labels = reopened.loadNetworkDeviceLabels();
    TEST_CHECK(presentedDeviceName(original, labels) == "Upstairs Router");
    TEST_CHECK(original.displayName == "Discovered Name" && original.hostnames.front() == "router");

    merger.reset({});
    observe("aa:bb:cc:dd:ee:01", "192.0.2.2");
    TEST_CHECK(presentedDeviceName(device(), labels) == "Upstairs Router");
    observe("aa:bb:cc:dd:ee:02", "192.0.2.2");
    TEST_CHECK(device().macAddresses.size() == 2);
    TEST_CHECK(deviceLabelKey(device()).empty());
    TEST_CHECK(presentedDeviceName(device(), labels) == "Discovered Name");

    merger.reset({});
    observe("aa:bb:cc:dd:ee:02", "192.0.2.1");
    TEST_CHECK(presentedDeviceName(device(), labels) == "Discovered Name");
    merger.reset({});
    observe("", "192.0.2.1");
    TEST_CHECK(presentedDeviceName(device(), labels) == "IP-only Device");
    TEST_CHECK(reopened.saveNetworkDeviceLabel(deviceLabelKey(device()), ""));
    auto ipOnly = device();
    TEST_CHECK(filemanager::network::primaryMacAddress(ipOnly).empty());
    ipOnly.displayName = ipOnly.ipv4Addresses.front();
    labels = state.loadNetworkDeviceLabels();
    TEST_CHECK(presentedDeviceName(ipOnly, labels) == "192.0.2.1");
    TEST_CHECK(presentedDeviceName(original, labels) == "Upstairs Router");
  }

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
    TEST_CHECK(
        buildSmbChildUri("smb://192.168.50.11:4445/", "Public") == "smb://192.168.50.11:4445/Public"
    );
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

    TEST_CHECK(
        matchMountedPlace("smb://192.168.50.11/media", places)
        == std::optional<fs::path>("/mnt/media")
    );
    TEST_CHECK(
        matchMountedPlace("nfs://fileserver.local:12049/srv/exports", places)
        == std::optional<fs::path>("/mnt/exports")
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
    TEST_CHECK(
        devices[0].destinations[1].mountedPath
        == "/run/user/1000/gvfs/smb-share:server=nas.local,share=Docs"
    );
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
    TEST_CHECK(
        crumbs.size() == 1
        && crumbs[0].label == "Network"
        && crumbs[0].path == fs::path("network:/")
    );

    const auto caps = TabCapabilities::forNetwork();
    TEST_CHECK(!caps.canCreate && !caps.canMutate && !caps.canDragSource && !caps.canAcceptDrop);
  }

  // 4. NetworkDiscoveryController lifecycle (initial scan, coalescing, main-loop delivery, mount
  // enrichment)
  {
    std::binary_semaphore release{0};
    NetworkDiscoveryService::Providers providers{
        .readSystem = [] { return NetworkSystemSnapshot{}; },
        .runWsDiscovery =
            [&release](
                const std::atomic<bool>& cancel,
                const std::function<void(DiscoveryObservation)>& onObs
            ) {
              if (!release.try_acquire_for(5s) || cancel.load())
                return WsDiscoveryResult{};
              DiscoveryObservation obs;
              obs.source = DiscoverySource::WsDiscovery;
              obs.displayName = "WIN-SERVER";
              obs.ipv4Addresses = {"192.168.50.25"};
              obs.destinations.push_back(
                  {FilesystemProtocol::Smb, "Share", "smb://192.168.50.25/Share", ""}
              );
              onObs(obs);
              return WsDiscoveryResult{.observations = {obs}, .warnings = {}};
            },
        .runNmap =
            [](const std::vector<AdapterInfo>&,
               const std::shared_ptr<std::atomic<bool>>&,
               const std::function<void(DiscoveryObservation)>& onObs) {
              onObs(
                  DiscoveryObservation{
                      .source = DiscoverySource::Nmap,
                      .ipv4Addresses = {"192.0.2.50"}
                  }
              );
              return NmapDiscoveryResult{};
            },
        .runAvahi =
            [](const std::shared_ptr<std::atomic<bool>>&,
               const std::function<void(DiscoveryObservation)>& onObs) {
              constexpr std::array excluded{
                  "_spotify-connect._tcp",
                  "_googlecast._tcp",
                  "_airplay._tcp",
                  "_raop._tcp",
                  "_androidtvremote2._tcp",
                  "_samsungctl._tcp",
                  "_companion-link._tcp",
                  "_apple-mobdev2._tcp",
                  "_hap._tcp",
                  "_rtsp._tcp",
                  "_daap._tcp",
              };
              std::string records;
              for (std::size_t i = 0; i < excluded.size(); ++i) {
                const auto address = "192.0.2." + std::to_string(100 + i);
                records += "=;eth0;IPv4;Service;"
                    + std::string(excluded[i])
                    + ";local;device"
                    + std::to_string(i)
                    + ".local;"
                    + address
                    + ";8000;\n";
              }
              records +=
                  "=;eth0;IPv4;Nmap Host;_GOOGLECAST._TCP.;local;nmap-host.local;192.0.2.50;8009;\n"
                  "=;eth0;IPv4;Music;_daap._tcp;local;fileserver.local;192.0.2.51;3689;\n"
                  "=;eth0;IPv4;File Server;_smb._tcp;local;fileserver.local;192.0.2.51;445;\n"
                  "=;eth0;IPv4;File "
                  "Server;_googlezone._tcp;local;fileserver.local;192.0.2.51;8008;\n"
                  "=;eth0;IPv4;NFS "
                  "Server;_nfs._tcp;local;nfsserver.local;192.0.2.52;2049;\"path=/export\"\n"
                  "=;eth0;IPv4;ZenWiFi ET12;_alexa._tcp;local;router.local;192.0.2.53;80;\n"
                  "=;eth0;IPv4;Cross "
                  "Device;_googcrossdevice._tcp;local;cross-device.local;192.0.2.54;8008;\n"
                  "=;eth0;IPv4;Zone "
                  "Device;_GOOGLEZONE._TCP.;local;zone-device.local;192.0.2.55;8008;\n";
              auto observations = parseAvahiBrowseOutput(records);
              for (const auto& obs : observations)
                onObs(obs);
              return AvahiDiscoveryResult{
                  .available = true,
                  .observations = std::move(observations)
              };
            },
        .isNmapAvailable = [] { return true; },
        .isAvahiAvailable = [] { return true; },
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
    bool sawUnexpectedDeviceOrService = false;
    controller.setOnSnapshotChanged([&](const NetworkDiscoverySnapshot& snap) {
      for (const auto& device : snap.devices) {
        for (const auto& address : device.ipv4Addresses)
          sawUnexpectedDeviceOrService |=
              address.starts_with("192.0.2.10") || address == "192.0.2.110";
        for (const auto& service : device.avahiServices)
          sawUnexpectedDeviceOrService |=
              service != "_smb._tcp" && service != "_nfs._tcp" && service != "_alexa._tcp";
      }
      if (!snap.scanning && snap.devices.size() == 7)
        sawFinal = true;
    });

    TEST_CHECK(controller.startInitialScan());
    TEST_CHECK(!controller.startInitialScan());
    // startInitialScan marks the service busy synchronously. Hold the provider
    // until the overlapping request has been checked.
    TEST_CHECK(!controller.refresh());
    release.release();
    nythera::test::pumpUntil([&] { return sawFinal; }, 3000);
    TEST_CHECK(!sawUnexpectedDeviceOrService);
    const auto& devices = controller.snapshot().devices;
    const auto deviceAt = [&](std::string_view address) {
      return std::ranges::find_if(devices, [address](const auto& device) {
        return std::ranges::find(device.ipv4Addresses, address) != device.ipv4Addresses.end();
      });
    };
    const auto workstation = deviceAt("192.168.50.25");
    TEST_CHECK(workstation != devices.end() && workstation->destinations.size() == 1);
    TEST_CHECK(workstation->destinations.front().mountedPath == "/mnt/win-share");
    const auto nmapOnly = deviceAt("192.0.2.50");
    TEST_CHECK(nmapOnly != devices.end() && nmapOnly->avahiServices.empty());
    const auto smb = deviceAt("192.0.2.51");
    TEST_CHECK(smb != devices.end() && smb->destinations.size() == 1);
    TEST_CHECK(smb->destinations.front().protocol == FilesystemProtocol::Smb);
    const auto nfs = deviceAt("192.0.2.52");
    TEST_CHECK(nfs != devices.end() && nfs->destinations.size() == 1);
    TEST_CHECK(nfs->destinations.front().protocol == FilesystemProtocol::Nfs);
    const auto router = deviceAt("192.0.2.53");
    TEST_CHECK(router != devices.end() && router->managementUrl == "http://192.0.2.53/");
    const auto crossDevice = deviceAt("192.0.2.54");
    TEST_CHECK(crossDevice != devices.end() && crossDevice->avahiServices.empty());
    TEST_CHECK(crossDevice->displayName == "Cross Device");
    const auto zoneDevice = deviceAt("192.0.2.55");
    TEST_CHECK(zoneDevice != devices.end() && zoneDevice->avahiServices.empty());
    TEST_CHECK(zoneDevice->displayName == "Zone Device");
    controller.shutdown();
  }

  // 5. Refresh keeps the completed scan visible until the new scan has finished.
  {
    enum class Scan { Initial, Changed, Empty };
    std::atomic<Scan> scan{Scan::Initial};
    std::binary_semaphore finishRefresh{0};
    NetworkDiscoveryService::Providers providers{};
    providers.readSystem = [] { return NetworkSystemSnapshot{}; };
    providers.isNmapAvailable = [] { return false; };
    providers.isAvahiAvailable = [] { return false; };
    providers.runWsDiscovery = [&](const std::atomic<bool>& cancel, const auto& onObservation) {
      if (scan == Scan::Initial) {
        onObservation(
            DiscoveryObservation{
                .source = DiscoverySource::WsDiscovery,
                .ipv4Addresses = {"192.0.2.20"},
                .macAddresses = {"02:00:00:00:00:20"},
            }
        );
        onObservation(
            DiscoveryObservation{
                .source = DiscoverySource::WsDiscovery,
                .ipv4Addresses = {"192.0.2.21"}
            }
        );
      } else if (scan == Scan::Changed) {
        onObservation(
            DiscoveryObservation{
                .source = DiscoverySource::WsDiscovery,
                .ipv4Addresses = {"192.0.2.20"}
            }
        );
        onObservation(
            DiscoveryObservation{
                .source = DiscoverySource::WsDiscovery,
                .ipv4Addresses = {"192.0.2.22"}
            }
        );
      }
      if (scan != Scan::Initial && !cancel.load())
        (void)finishRefresh.try_acquire_for(5s);
      return WsDiscoveryResult{};
    };

    NetworkDiscoveryController controller(std::move(providers));
    const auto deviceCount = [](const NetworkDiscoverySnapshot& snapshot,
                                std::string_view address) {
      return std::ranges::count_if(snapshot.devices, [address](const auto& device) {
        return std::ranges::find(device.ipv4Addresses, address) != device.ipv4Addresses.end();
      });
    };
    bool sawRetainedDevices = false;
    bool lostDeviceDuringRefresh = false;
    controller.setOnSnapshotChanged([&](const NetworkDiscoverySnapshot& snapshot) {
      if (scan != Scan::Changed || !snapshot.scanning)
        return;
      lostDeviceDuringRefresh |=
          deviceCount(snapshot, "192.0.2.20") != 1 || deviceCount(snapshot, "192.0.2.21") != 1;
      sawRetainedDevices |=
          snapshot.devices.size() == 2 && deviceCount(snapshot, "192.0.2.22") == 0;
    });

    TEST_CHECK(controller.startInitialScan());
    nythera::test::pumpUntil([&] {
      return !controller.isScanning() && controller.snapshot().devices.size() == 2;
    });
    scan = Scan::Changed;
    TEST_CHECK(controller.refresh());
    nythera::test::pumpUntil([&] { return deviceCount(controller.snapshot(), "192.0.2.22") == 1; });
    TEST_CHECK(controller.snapshot().scanning);
    TEST_CHECK(sawRetainedDevices && !lostDeviceDuringRefresh);
    TEST_CHECK(controller.snapshot().devices.size() == 3);

    finishRefresh.release();
    nythera::test::pumpUntil([&] { return !controller.isScanning(); });
    TEST_CHECK(controller.snapshot().devices.size() == 2);
    TEST_CHECK(deviceCount(controller.snapshot(), "192.0.2.21") == 0);
    TEST_CHECK(deviceCount(controller.snapshot(), "192.0.2.20") == 1);
    TEST_CHECK(deviceCount(controller.snapshot(), "192.0.2.22") == 1);

    // A third scan must retain the most recent completed results, never
    // resurrect the first scan's missing device, then publish an empty list.
    scan = Scan::Empty;
    TEST_CHECK(controller.refresh());
    nythera::test::pumpUntil([&] { return controller.snapshot().scanning; });
    TEST_CHECK(controller.snapshot().devices.size() == 2);
    TEST_CHECK(deviceCount(controller.snapshot(), "192.0.2.20") == 1);
    TEST_CHECK(deviceCount(controller.snapshot(), "192.0.2.22") == 1);
    finishRefresh.release();
    nythera::test::pumpUntil([&] { return !controller.isScanning(); });
    TEST_CHECK(controller.snapshot().devices.empty());
    controller.shutdown();
  }

  // 6. OptionalDependency::Nmap and Avahi under isolated PATH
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

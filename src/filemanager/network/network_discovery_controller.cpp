#include "filemanager/network/network_discovery_controller.h"

#include "filemanager/network/network_device_presentation.h"
#include "filemanager/network/network_mount_matching.h"

#include <algorithm>
#include <array>
#include <gio/gio.h>
#include <span>
#include <string_view>

namespace filemanager {

  namespace {

    bool sameDevice(
        const net::discovery::DiscoveredDevice& previous,
        const net::discovery::DiscoveredDevice& current
    ) {
      const auto overlaps = [](const auto& a, const auto& b) {
        return std::ranges::find_first_of(a, b) != a.end();
      };
      // A MAC address or another address learned during discovery can change the device ID.
      return previous.id == current.id
          || overlaps(previous.macAddresses, current.macAddresses)
          || overlaps(previous.ipv4Addresses, current.ipv4Addresses)
          || overlaps(previous.ipv6Addresses, current.ipv6Addresses)
          || overlaps(previous.hostnames, current.hostnames);
    }

    bool matchesService(std::string_view service, std::span<const std::string_view> types) {
      if (service.ends_with('.'))
        service.remove_suffix(1);
      return std::ranges::any_of(types, [service](std::string_view type) {
        return service.size() == type.size()
            && g_ascii_strncasecmp(service.data(), type.data(), type.size()) == 0;
      });
    }

    bool keepAvahiObservation(net::discovery::DiscoveryObservation& observation) {
      constexpr std::array<std::string_view, 11> excluded{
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
      constexpr std::array<std::string_view, 2> hiddenServices{
          "_googcrossdevice._tcp",
          "_googlezone._tcp"
      };

      // These advertisements still discover the host. Only the service name is hidden.
      const auto hidden = std::erase_if(observation.avahiServices, [&](std::string_view service) {
        return matchesService(service, hiddenServices);
      });
      const auto excludedCount =
          std::erase_if(observation.avahiServices, [&](std::string_view service) {
            return matchesService(service, excluded);
          });
      return excludedCount == 0
          || hidden > 0
          || !observation.avahiServices.empty()
          || !observation.destinations.empty()
          || observation.isGateway
          || observation.infrastructureHint != net::discovery::InfrastructureHint::None
          || observation.explicitManagementUrl.has_value();
    }

    net::discovery::NetworkDiscoveryService::Providers
    filesDiscoveryProviders(net::discovery::NetworkDiscoveryService::Providers providers) {
      if (providers.runAvahi) {
        // Apply both Files policies before any progressive snapshot is merged.
        providers.runAvahi =
            [run = std::move(providers.runAvahi)](const auto& cancel, const auto& onObservation) {
              auto result =
                  run(cancel, [&onObservation](net::discovery::DiscoveryObservation observation) {
                    if (keepAvahiObservation(observation))
                      onObservation(std::move(observation));
                  });
              std::vector<net::discovery::DiscoveryObservation> observations;
              observations.reserve(result.observations.size());
              for (auto& observation : result.observations) {
                if (keepAvahiObservation(observation))
                  observations.push_back(std::move(observation));
              }
              result.observations = std::move(observations);
              return result;
            };
      }
      return providers;
    }

  } // namespace

  NetworkDiscoveryController::NetworkDiscoveryController()
      : NetworkDiscoveryController(net::discovery::NetworkDiscoveryService::defaultProviders()) {}

  NetworkDiscoveryController::NetworkDiscoveryController(
      net::discovery::NetworkDiscoveryService::Providers providers
  )
      : m_service(filesDiscoveryProviders(std::move(providers))) {
    initSubscription();
  }

  NetworkDiscoveryController::~NetworkDiscoveryController() { shutdown(); }

  void NetworkDiscoveryController::initSubscription() {
    std::weak_ptr<bool> alive = m_alive;
    m_subscriptionId =
        m_service.subscribe([this, alive](net::discovery::NetworkDiscoverySnapshot next) {
          struct Delivery {
            NetworkDiscoveryController* self;
            std::weak_ptr<bool> alive;
            net::discovery::NetworkDiscoverySnapshot snapshot;
          };
          auto* payload = new Delivery{this, alive, std::move(next)};
          g_idle_add_full(
              G_PRIORITY_DEFAULT_IDLE,
              +[](gpointer data) -> gboolean {
                std::unique_ptr<Delivery> d(static_cast<Delivery*>(data));
                const auto locked = d->alive.lock();
                if (!locked || !*locked)
                  return G_SOURCE_REMOVE;
                d->self->applySnapshot(std::move(d->snapshot));
                return G_SOURCE_REMOVE;
              },
              payload,
              nullptr
          );
        });
  }

  void NetworkDiscoveryController::setPlacesProvider(std::function<std::vector<Place>()> provider) {
    m_placesProvider = std::move(provider);
  }

  void NetworkDiscoveryController::setOnSnapshotChanged(
      std::function<void(const net::discovery::NetworkDiscoverySnapshot&)> callback
  ) {
    m_onSnapshotChanged = std::move(callback);
  }

  bool NetworkDiscoveryController::startInitialScan() {
    if (m_initialScanStarted)
      return false;
    m_initialScanStarted = true;
    return m_service.startRefresh();
  }

  bool NetworkDiscoveryController::refresh() { return m_service.startRefresh(); }

  void NetworkDiscoveryController::cancel() { m_service.cancel(); }

  void NetworkDiscoveryController::shutdown() {
    if (m_alive)
      *m_alive = false;
    if (m_subscriptionId != 0) {
      m_service.unsubscribe(m_subscriptionId);
      m_subscriptionId = 0;
    }
    m_service.cancel();
    m_service.waitForIdle();
  }

  void NetworkDiscoveryController::applySnapshot(net::discovery::NetworkDiscoverySnapshot next) {
    if (next.generation < m_snapshot.generation)
      return;

    if (next.scanning) {
      // Fill gaps in the progressive snapshot with devices from the last completed scan.
      next.devices.reserve(next.devices.size() + m_completedDevices.size());
      const std::span<const net::discovery::DiscoveredDevice> current = next.devices;
      for (const auto& previous : m_completedDevices) {
        if (std::ranges::none_of(current, [&](const auto& device) {
              return sameDevice(previous, device);
            }))
          next.devices.push_back(previous);
      }
    } else {
      m_completedDevices = next.devices;
    }

    if (m_placesProvider)
      enrichDevicesWithMountedPlaces(next.devices, m_placesProvider());
    network::prepareSnapshotForPresentation(next, network::localHostDisplayName());
    m_snapshot = std::move(next);
    m_hasSnapshot = true;
    if (m_onSnapshotChanged)
      m_onSnapshotChanged(m_snapshot);
  }

} // namespace filemanager

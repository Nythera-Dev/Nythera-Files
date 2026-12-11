#include "filemanager/network/network_discovery_controller.h"

#include "filemanager/network/network_mount_matching.h"

#include <gio/gio.h>

namespace filemanager {

  NetworkDiscoveryController::NetworkDiscoveryController() { initSubscription(); }

  NetworkDiscoveryController::NetworkDiscoveryController(net::discovery::NetworkDiscoveryService::Providers providers)
      : m_service(std::move(providers)) {
    initSubscription();
  }

  NetworkDiscoveryController::~NetworkDiscoveryController() { shutdown(); }

  void NetworkDiscoveryController::initSubscription() {
    std::weak_ptr<bool> alive = m_alive;
    m_subscriptionId = m_service.subscribe([this, alive](net::discovery::NetworkDiscoverySnapshot next) {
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
          payload, nullptr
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
    if (m_placesProvider)
      enrichDevicesWithMountedPlaces(next.devices, m_placesProvider());
    m_snapshot = std::move(next);
    if (m_onSnapshotChanged)
      m_onSnapshotChanged(m_snapshot);
  }

} // namespace filemanager

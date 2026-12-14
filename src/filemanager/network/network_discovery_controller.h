#pragma once

#include "filemanager/places/places_model.h"
#include "net/discovery/network_discovery_service.h"

#include <functional>
#include <memory>
#include <vector>

namespace filemanager {

  class NetworkDiscoveryController {
  public:
    NetworkDiscoveryController();
    explicit NetworkDiscoveryController(
        net::discovery::NetworkDiscoveryService::Providers providers
    );
    ~NetworkDiscoveryController();

    NetworkDiscoveryController(const NetworkDiscoveryController&) = delete;
    NetworkDiscoveryController& operator=(const NetworkDiscoveryController&) = delete;

    void setPlacesProvider(std::function<std::vector<Place>()> provider);
    void setOnSnapshotChanged(
        std::function<void(const net::discovery::NetworkDiscoverySnapshot&)> callback
    );

    bool startInitialScan();
    bool refresh();
    void cancel();
    void shutdown();

    [[nodiscard]] const net::discovery::NetworkDiscoverySnapshot& snapshot() const noexcept {
      return m_snapshot;
    }
    [[nodiscard]] bool hasSnapshot() const noexcept { return m_hasSnapshot; }
    [[nodiscard]] bool isScanning() const noexcept {
      return m_snapshot.scanning || m_service.isScanning();
    }

  private:
    void initSubscription();
    void applySnapshot(net::discovery::NetworkDiscoverySnapshot next);

    net::discovery::NetworkDiscoveryService m_service;
    net::discovery::NetworkDiscoverySnapshot m_snapshot;
    std::vector<net::discovery::DiscoveredDevice> m_completedDevices;
    std::function<std::vector<Place>()> m_placesProvider;
    std::function<void(const net::discovery::NetworkDiscoverySnapshot&)> m_onSnapshotChanged;
    std::size_t m_subscriptionId = 0;
    bool m_initialScanStarted = false;
    bool m_hasSnapshot = false;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
  };

} // namespace filemanager

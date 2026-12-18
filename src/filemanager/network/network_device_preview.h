#pragma once

#include "ui/views/preview_pane_frame.h"

#include <functional>
#include <memory>
#include <net/discovery/types.h>
#include <optional>
#include <string>
#include <vector>

class Flex;
class Label;
class ScrollView;

namespace filemanager::network {

  /// Preview-pane presenter for a selected network device: metadata, destinations,
  /// infrastructure management URL action, and on-demand SMB share browsing.
  class NetworkDevicePreview {
  public:
    struct Callbacks {
      std::function<void()> close;
      std::function<void(const net::discovery::FilesystemDestination&)> openDestination;
      std::function<void(const std::string&)> openManagementUrl;
      std::function<void(const net::discovery::DiscoveredDevice&)> browseSmbShares;
    };

    std::unique_ptr<Flex> build(Callbacks callbacks, float headerHeight);
    void detach();

    void setDevice(
        std::optional<net::discovery::DiscoveredDevice> device,
        const std::vector<net::discovery::AdapterInfo>& adapters,
        bool enumeratingSmb = false,
        const std::string& statusMessage = {}
    );

    [[nodiscard]] const std::optional<net::discovery::DiscoveredDevice>& device() const noexcept {
      return m_device;
    }

  private:
    void rebuildBody();

    Callbacks m_callbacks;
    std::optional<net::discovery::DiscoveredDevice> m_device;
    std::vector<net::discovery::AdapterInfo> m_adapters;
    bool m_enumeratingSmb{false};
    std::string m_statusMessage;

    ui::PreviewPaneFrame m_frame;
    Flex* m_content{nullptr};
  };

} // namespace filemanager::network

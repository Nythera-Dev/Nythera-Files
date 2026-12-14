#pragma once

#include "filemanager/network/network_device_presentation.h"
#include "filemanager/network/network_radial_layout.h"

#include <chrono>
#include <functional>
#include <net/discovery/types.h>
#include <render/core/texture_manager.h>
#include <string>
#include <ui/controls/flex.h>
#include <vector>

class Button;
class Glyph;
class ImageNode;
class Label;

namespace filemanager::network {

  /// Interactive radial map view: local hostname at centre, concentric structural rings,
  /// adapter-styled connection spokes, and clickable device nodes.
  class NetworkRadialCanvas : public Flex {
  public:
    using DeviceCallback = std::function<void(const std::string& deviceId)>;
    using DeviceContextCallback =
        std::function<void(const std::string& deviceId, float x, float y)>;

    NetworkRadialCanvas();
    ~NetworkRadialCanvas() override;

    void setOnDeviceSelected(DeviceCallback cb);
    void setOnDeviceActivated(DeviceCallback cb);
    void setOnDeviceContextMenu(DeviceContextCallback cb);

    void setSnapshot(
        const net::discovery::NetworkDiscoverySnapshot& snapshot,
        const DeviceLabels& labels
    );
    void setMapZoom(float zoom);
    void setSelectedDeviceId(const std::string& deviceId);
    [[nodiscard]] const std::string& selectedDeviceId() const noexcept {
      return m_selectedDeviceId;
    }

  protected:
    LayoutSize doMeasure(Renderer& renderer, const LayoutConstraints& constraints) override;
    void doArrange(Renderer& renderer, const LayoutRect& rect) override;
    void doInvalidateGpuResources(Renderer& renderer) override;

  private:
    struct DeviceNodeItem {
      std::string deviceId;
      Button* button;
      Flex* content;
      Flex* titleRow;
      Flex* metadataRow;
      Glyph* icon;
      Label* name;
      Label* address;
      Label* mac;
      Flex* badge;
      Label* badgeText;
      ConnectionStyle connectionStyle;
    };

    void rebuildDeviceNodes(const DeviceLabels& labels);
    void updateZoomMetrics();
    void updateNodeSelectionStyles();
    void ensureBackdropTexture(
        Renderer& renderer,
        float width,
        float height,
        const RadialLayoutResult& layout
    );
    bool rasterizeBackdrop(
        int pixelWidth,
        int pixelHeight,
        float logicalWidth,
        float logicalHeight,
        const RadialLayoutResult& layout
    );

    std::vector<net::discovery::DiscoveredDevice> m_devices;
    std::vector<net::discovery::AdapterInfo> m_adapters;
    std::string m_selectedDeviceId;
    std::string m_lastStructureSignature;

    DeviceCallback m_onDeviceSelected;
    DeviceCallback m_onDeviceActivated;
    DeviceContextCallback m_onDeviceContextMenu;

    ImageNode* m_backdrop{nullptr};
    Flex* m_hubCard{nullptr};
    Glyph* m_hubIcon{nullptr};
    Label* m_hubLabel{nullptr};
    std::vector<DeviceNodeItem> m_deviceNodes;
    float m_zoom{1.0F};

    TextureManager* m_textures{nullptr};
    TextureHandle m_backdropTexture{};
    std::vector<std::uint8_t> m_pixels;
    bool m_backdropDirty{true};
    float m_lastBackdropWidth{0.0F};
    float m_lastBackdropHeight{0.0F};

    std::string m_lastClickedDeviceId;
    std::chrono::steady_clock::time_point m_lastClickTime;
  };

} // namespace filemanager::network

#pragma once

#include "filemanager/network/network_device_presentation.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <net/discovery/types.h>
#include <optional>
#include <string>
#include <ui/controls/flex.h>
#include <vector>

class Button;
class InputDispatcher;
class Label;
class ScrollView;
class Spinner;
struct PointerEvent;

namespace filemanager::network {

  class NetworkRadialCanvas;
  class NetworkMapViewport;
  class NetworkListColumns;

  /// Network Explorer view for `network:/` supporting Map, Grid, and List presentations
  /// of the same discovered devices, progressive updates, and a scanning indicator.
  class NetworkExplorerView : public Flex {
  public:
    enum class ViewMode : std::uint8_t {
      Map,
      Grid,
      List,
    };

    struct Callbacks {
      std::function<void(const std::string& deviceId)> onDeviceSelected;
      std::function<void(const std::string& deviceId)> onDeviceActivated;
      std::function<void()> onRefresh;
      std::function<void(const std::string& deviceId, float x, float y)> onDeviceContextMenu;
      std::function<void(ViewMode mode, float scale)> onZoomChanged;
    };

    explicit NetworkExplorerView(Callbacks callbacks);

    void setSnapshot(const net::discovery::NetworkDiscoverySnapshot& snapshot, const DeviceLabels& labels);
    void setZoomLevels(float gridScale, float listScale);
    void setViewMode(ViewMode mode);
    void setNetworkVisible(bool show);
    [[nodiscard]] ViewMode viewMode() const noexcept { return m_viewMode; }

    void setSelectedDeviceId(const std::string& deviceId);
    [[nodiscard]] const std::string& selectedDeviceId() const noexcept { return m_selectedDeviceId; }

    void setAnimationManager(AnimationManager* mgr) override;
    bool handlePointer(const PointerEvent& event, bool control, InputDispatcher& dispatcher);
    [[nodiscard]] bool overListDivider(float x, float y) const;

  private:
    void updateToolbarState();
    void rebuildGridAndList(const DeviceLabels& labels);
    void updateGridAndListSelectionStyles();
    void handleDeviceClick(const std::string& deviceId);
    void sortList(std::size_t column);
    void applyListSort();
    bool handleMapPointer(const PointerEvent& event, InputDispatcher& dispatcher);
    bool handleListResize(const PointerEvent& event);

    Callbacks m_callbacks;
    ViewMode m_viewMode{ViewMode::Map};
    net::discovery::NetworkDiscoverySnapshot m_snapshot;
    DeviceLabels m_labels;
    std::string m_selectedDeviceId;
    std::string m_lastStructureSignature;

    Spinner* m_spinner{nullptr};
    Label* m_statusLabel{nullptr};
    Button* m_mapButton{nullptr};
    Button* m_gridButton{nullptr};
    Button* m_listButton{nullptr};
    Button* m_refreshButton{nullptr};

    NetworkRadialCanvas* m_mapCanvas{nullptr};
    NetworkMapViewport* m_mapViewport{nullptr};
    ScrollView* m_gridScroll{nullptr};
    Flex* m_gridContent{nullptr};
    ScrollView* m_listScroll{nullptr};
    Flex* m_listContent{nullptr};
    NetworkListColumns* m_listHeaderColumns{nullptr};
    std::array<Button*, 6> m_listHeaders{};
    std::optional<std::size_t> m_sortColumn;
    bool m_sortAscending{true};
    float m_gridScale{1.0F};
    float m_listScale{1.0F};
    std::optional<std::array<float, 6>> m_listColumnFractions;

    struct MapDrag {
      float x;
      float y;
      float offsetX;
      float offsetY;
      bool dragging{false};
    };
    std::optional<MapDrag> m_mapDrag;
    struct ListResize {
      std::size_t column;
      float startX;
      std::array<float, 6> startWidths;
    };
    std::optional<ListResize> m_listResize;

    struct DeviceRowItem {
      std::string deviceId;
      Button* button{nullptr};
      std::array<std::string, 6> sortKeys;
    };
    std::vector<DeviceRowItem> m_gridItems;
    std::vector<DeviceRowItem> m_listItems;

    std::string m_lastClickedDeviceId;
    std::chrono::steady_clock::time_point m_lastClickTime;
  };

} // namespace filemanager::network

#include "filemanager/network/network_browser_controller.h"

#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/menus/file_menu_controller.h"
#include "filemanager/menus/menu_ids.h"
#include "filemanager/navigation/navigation_controller.h"
#include "filemanager/network/network_device_interaction.h"
#include "filemanager/network/network_discovery_controller.h"
#include "filemanager/preview/preview_controller.h"
#include "filemanager/workspace/tab_manager.h"
#include "filemanager/workspace/workspace_controller.h"
#include "util/string_utils.h"

#include <algorithm>
namespace filemanager {
  NetworkBrowserController::NetworkBrowserController(
      TabManager& tabs,
      WorkspaceController& workspace,
      FileManagerSettings& settings,
      FilesRuntimeState& runtimeState,
      FileMenuController& menus,
      ModalDialogHost& modalDialog,
      NavigationController& navigation,
      PreviewController& preview,
      NetworkDiscoveryController& discovery,
      Callbacks callbacks
  )
      : m_tabs(tabs),
        m_workspace(workspace),
        m_settings(settings),
        m_runtimeState(runtimeState),
        m_menus(menus),
        m_modalDialog(modalDialog),
        m_navigation(navigation),
        m_preview(preview),
        m_networkDiscovery(discovery),
        m_callbacks(std::move(callbacks)),
        m_networkGridZoom(runtimeState.loadNetworkGridZoom()),
        m_networkListZoom(runtimeState.loadNetworkListZoom()) {}
  void NetworkBrowserController::initialize() {
    m_networkDeviceLabels = m_runtimeState.loadNetworkDeviceLabels();
    m_networkDiscovery.setOnSnapshotChanged([this](const auto&) {
      m_workspace.syncNetworkExplorerViews();
      if (!m_selectedNetworkDeviceId.empty())
        syncPreview();
      if (m_callbacks.windowOpen() && m_tabs.activeTab().session.browsingNetwork()) {
        m_callbacks.updateStatus();
        m_callbacks.refreshWindow();
      }
    });
  }
  void NetworkBrowserController::syncPreview() {
    const auto& snap = m_networkDiscovery.snapshot();
    std::optional<net::discovery::DiscoveredDevice> selected;
    for (const auto& dev : snap.devices) {
      if (dev.id == m_selectedNetworkDeviceId) {
        selected = dev;
        break;
      }
    }
    m_preview.networkDevicePreview().setDevice(
        std::move(selected),
        snap.adapters,
        m_enumeratingNetworkSmb,
        m_networkPreviewStatus
    );
  }
  void NetworkBrowserController::invalidateRequests() {
    ++m_selectionGeneration;
    ++m_enumerationGeneration;
    if (m_enumeratingNetworkSmb) {
      m_enumeratingNetworkSmb = false;
      syncPreview();
    }
  }
  void NetworkBrowserController::syncExplorer(network::NetworkExplorerView& explorer) const {
    explorer.setZoomLevels(m_networkGridZoom, m_networkListZoom);
    explorer.setSnapshot(m_networkDiscovery.snapshot(), m_networkDeviceLabels);
    explorer.setSelectedDeviceId(m_selectedNetworkDeviceId);
  }
  void
  NetworkBrowserController::zoomChanged(network::NetworkExplorerView::ViewMode mode, float scale) {
    const bool isGrid = mode == filemanager::network::NetworkExplorerView::ViewMode::Grid;
    (isGrid ? m_networkGridZoom : m_networkListZoom) = scale;
    const bool saved = isGrid ? m_runtimeState.saveNetworkGridZoom(scale)
                              : m_runtimeState.saveNetworkListZoom(scale);
    if (!saved)
      m_callbacks.status("Unable to save Network Explorer zoom");
    m_workspace.syncNetworkExplorerViews();
  }
  void NetworkBrowserController::openDeviceDestination(
      const net::discovery::FilesystemDestination& destination
  ) {
    m_navigation.openNetworkDestination(destination, [this, selection = m_selectionGeneration] {
      return selection == m_selectionGeneration;
    });
  }
  void
  NetworkBrowserController::openNetworkDeviceMenu(const std::string& deviceId, float x, float y) {
    using namespace filemanager::menu_id;
    const auto& devices = m_networkDiscovery.snapshot().devices;
    const auto device = std::ranges::find(devices, deviceId, &net::discovery::DiscoveredDevice::id);
    if (device == devices.end())
      return;
    const std::string key(filemanager::network::deviceLabelKey(*device));
    if (key.empty())
      return;

    std::vector<ContextMenuControlEntry> entries{
        {.id = kRenameNetworkDevice, .label = "Rename Device…"}
    };
    if (m_networkDeviceLabels.contains(key))
      entries.push_back({.id = kClearNetworkDeviceLabel, .label = "Clear Custom Label"});
    auto save = [this, key](std::string_view label) {
      if (!m_runtimeState.saveNetworkDeviceLabel(key, label)) {
        m_callbacks.status("Unable to save the network device label");
        return;
      }
      m_networkDeviceLabels = m_runtimeState.loadNetworkDeviceLabels();
      m_workspace.syncNetworkExplorerViews();
      m_callbacks.refreshWindow();
    };
    m_menus.openNetworkDeviceMenu(
        std::move(entries),
        x,
        y,
        [this,
         name =
             std::string(filemanager::network::presentedDeviceName(*device, m_networkDeviceLabels)),
         save](int id) {
          if (id == kClearNetworkDeviceLabel) {
            save({});
          } else if (id == kRenameNetworkDevice) {
            m_modalDialog.textPrompt(
                "Rename Network Device",
                "Enter a custom label for " + name + ". Leave it blank to use the discovered name.",
                false,
                [save](std::optional<std::string> response) {
                  if (response)
                    save(StringUtils::trim(*response));
                }
            );
          }
        }
    );
  }

  void NetworkBrowserController::handleNetworkDeviceSelected(const std::string& deviceId) {
    ++m_selectionGeneration;
    ++m_enumerationGeneration;
    m_selectedNetworkDeviceId = deviceId;
    m_enumeratingNetworkSmb = false;
    m_networkPreviewStatus.clear();
    syncPreview();
    m_workspace.selectNetworkDevice(deviceId);

    if (m_settings.previewMode() == filemanager::PreviewMode::Hidden) {
      m_preview.setPreviewMode(m_preview.lastVisibleMode());
    } else
      m_callbacks.refreshWindow();
  }

  void NetworkBrowserController::handleNetworkDeviceActivated(const std::string& deviceId) {
    const auto& snap = m_networkDiscovery.snapshot();
    for (const auto& dev : snap.devices) {
      if (dev.id != deviceId)
        continue;
      switch (filemanager::network::decideDeviceActivation(dev)) {
      case filemanager::network::DeviceActivationAction::OpenSingleDestination:
        openDeviceDestination(dev.destinations.front());
        return;
      case filemanager::network::DeviceActivationAction::ShowMultipleDestinationsInPreview:
      case filemanager::network::DeviceActivationAction::ShowInfrastructureInPreview:
      case filemanager::network::DeviceActivationAction::ShowInfoInPreview:
        handleNetworkDeviceSelected(deviceId);
        return;
      }
    }
  }

  void NetworkBrowserController::browseNetworkDeviceSmbShares(
      const net::discovery::DiscoveredDevice& device
  ) {
    std::string host;
    if (!device.ipv4Addresses.empty()) {
      host = device.ipv4Addresses.front();
    } else if (!device.hostnames.empty()) {
      host = device.hostnames.front();
    }
    if (host.empty() || device.id != m_selectedNetworkDeviceId)
      return;

    m_enumeratingNetworkSmb = true;
    m_networkPreviewStatus.clear();
    const auto& snap = m_networkDiscovery.snapshot();
    m_preview.networkDevicePreview().setDevice(device, snap.adapters, true, {});

    const auto request = ++m_enumerationGeneration;
    const auto origin = m_tabs.activeTabId();
    const auto navigation = m_tabs.activeTab().session.navigationGeneration();
    m_callbacks.enumerateShares(
        "smb://" + host + "/",
        [this, request, origin, navigation, deviceId = device.id](
            std::vector<net::discovery::FilesystemDestination> shares,
            const std::string& error
        ) {
          if (!m_callbacks.windowOpen()
              || request != m_enumerationGeneration
              || deviceId != m_selectedNetworkDeviceId
              || origin != m_tabs.activeTabId()
              || navigation != m_tabs.activeTab().session.navigationGeneration())
            return;
          m_enumeratingNetworkSmb = false;
          const auto& currentSnap = m_networkDiscovery.snapshot();
          std::optional<net::discovery::DiscoveredDevice> target;
          for (const auto& d : currentSnap.devices) {
            if (d.id == deviceId) {
              target = d;
              break;
            }
          }
          if (target.has_value() && error.empty() && !shares.empty()) {
            for (auto& s : shares) {
              const bool exists =
                  std::ranges::any_of(target->destinations, [&s](const auto& existing) {
                    return existing.uri == s.uri;
                  });
              if (!exists) {
                target->destinations.push_back(std::move(s));
              }
            }
            m_networkPreviewStatus.clear();
          } else if (!error.empty()) {
            m_networkPreviewStatus = error;
          } else if (shares.empty()) {
            m_networkPreviewStatus = "No SMB shares advertised";
          }
          m_preview.networkDevicePreview()
              .setDevice(std::move(target), currentSnap.adapters, false, m_networkPreviewStatus);
          m_callbacks.refreshWindow();
        }
    );
  }

} // namespace filemanager

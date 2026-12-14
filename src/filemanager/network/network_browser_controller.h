#pragma once
#include "filemanager/network/gvfs_share_opener.h"
#include "filemanager/network/network_explorer_view.h"

#include <unordered_map>
class FileManagerTestAccess;
namespace filemanager {
  class FilesRuntimeState;
  class FileManagerSettings;
  class FileMenuController;
  class NavigationController;
  class ModalDialogHost;
  class TabManager;
  class WorkspaceController;
  class PreviewController;
  class NetworkDiscoveryController;
  class NetworkBrowserController {
  public:
    struct Callbacks {
      std::function<bool()> windowOpen;
      std::function<void()> updateStatus;
      std::function<void(std::string)> status;
      std::function<void()> refreshWindow;
      std::function<void(std::string, GvfsShareOpener::SharesCallback)> enumerateShares;
    };
    NetworkBrowserController(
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
    );
    void initialize();
    void invalidateRequests();
    void syncExplorer(network::NetworkExplorerView& explorer) const;
    void zoomChanged(network::NetworkExplorerView::ViewMode mode, float scale);
    void openDeviceDestination(const net::discovery::FilesystemDestination& destination);
    void openNetworkDeviceMenu(const std::string& deviceId, float x, float y);
    void handleNetworkDeviceSelected(const std::string& deviceId);
    void handleNetworkDeviceActivated(const std::string& deviceId);
    void browseNetworkDeviceSmbShares(const net::discovery::DiscoveredDevice& device);

  private:
    friend class ::FileManagerTestAccess;
    void syncPreview();
    TabManager& m_tabs;
    WorkspaceController& m_workspace;
    FileManagerSettings& m_settings;
    FilesRuntimeState& m_runtimeState;
    FileMenuController& m_menus;
    ModalDialogHost& m_modalDialog;
    NavigationController& m_navigation;
    PreviewController& m_preview;
    NetworkDiscoveryController& m_networkDiscovery;
    Callbacks m_callbacks;
    float m_networkGridZoom;
    float m_networkListZoom;
    std::unordered_map<std::string, std::string> m_networkDeviceLabels;
    std::string m_selectedNetworkDeviceId;
    bool m_enumeratingNetworkSmb = false;
    std::string m_networkPreviewStatus;

    std::uint64_t m_enumerationGeneration = 0;
    std::uint64_t m_selectionGeneration = 0;
  };
} // namespace filemanager

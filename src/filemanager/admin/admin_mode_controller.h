#pragma once

#include "filemanager/admin/admin_session_client.h"
#include "filemanager/workspace/tab_manager.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

class FileManagerTestAccess;

namespace filemanager {

  class BrowserTab;

  // Coordinates per-tab Administrator Mode policy and session transitions.
  // Application-specific presentation and path recovery are supplied as callbacks.
  class AdminModeController {
  public:
    struct Callbacks {
      std::function<bool()> adminModeEnabled;
      std::function<std::uint32_t()> inactivityTimeoutMs;
      std::function<void(TabId, std::string)> setStatus;
      std::function<std::filesystem::path()> defaultTabPath;
      std::function<void(BrowserTab&, bool modeDisabled)> onModeExiting;
      std::function<void(BrowserTab&)> onModeEntering;
      std::function<void(BrowserTab&)> onModeEntered;
      std::function<void(BrowserTab&)> onAdminNavigation;
      std::function<void(BrowserTab&, const std::string&, bool modeDisabled)> onModeExited;
      std::function<void(BrowserTab&, const AdminSessionStatus&)> onSessionStateChanged;
    };

    AdminModeController(TabManager& tabs, Callbacks callbacks);
    ~AdminModeController();

    AdminModeController(const AdminModeController&) = delete;
    AdminModeController& operator=(const AdminModeController&) = delete;
    AdminModeController(AdminModeController&&) = delete;
    AdminModeController& operator=(AdminModeController&&) = delete;

    [[nodiscard]] bool
    enterAdministratorMode(TabId tabId, std::optional<std::filesystem::path> targetDirectory = std::nullopt);
    void finishAdministratorMode(TabId tabId, const std::string& statusMessage = {}, bool modeDisabled = false);
    void recordUserActivity(BrowserTab& tab);

    // Returns true when a failed active session was handled as an Administrator Mode expiry.
    [[nodiscard]] bool onSessionStatusChanged(BrowserTab& tab, const AdminSessionStatus& status);

    void applySettings(bool enabled);
    void updateInactivityTimeout(std::uint32_t inactivityTimeoutMs);
    void setUnprivilegedDirectoryAccessibleHook(std::function<std::optional<bool>(const std::filesystem::path&)> hook);

  private:
    friend class ::FileManagerTestAccess;

    void recoverUnprivilegedLocation(TabId tabId, const std::string& statusMessage);
    void setStatus(TabId tabId, std::string message);

    TabManager& m_tabs;
    Callbacks m_callbacks;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
    std::function<std::optional<bool>(const std::filesystem::path&)> m_unprivilegedDirectoryAccessibleHook;
  };

} // namespace filemanager

#include "filemanager/admin/admin_mode_controller.h"

#include "filemanager/navigation/location_path.h"
#include "filemanager/workspace/browser_tab.h"

#include <gio/gio.h>
#include <memory>
#include <unistd.h>
#include <utility>

namespace filemanager {

  namespace {

    struct Recovery {
      AdminModeController* controller = nullptr;
      std::weak_ptr<bool> alive;
      TabId tabId = kInvalidTabId;
      std::uint64_t enumerationGeneration = 0;
      std::filesystem::path currentPath;
      std::function<std::optional<bool>(const std::filesystem::path&)> accessHook;
      std::function<std::filesystem::path()> defaultPath;
      std::string statusMessage;
    };

    bool accessibleDirectory(
        const std::filesystem::path& path,
        const std::function<std::optional<bool>(const std::filesystem::path&)>& accessHook
    ) {
      if (path.empty() || isTrashTabPath(path))
        return false;
      if (accessHook) {
        if (const auto overridden = accessHook(path); overridden.has_value())
          return *overridden;
      }
      std::error_code error;
      return std::filesystem::is_directory(path, error) && ::access(path.c_str(), R_OK | X_OK) == 0;
    }

  } // namespace

  AdminModeController::AdminModeController(TabManager& tabs, Callbacks callbacks)
      : m_tabs(tabs), m_callbacks(std::move(callbacks)) {}

  AdminModeController::~AdminModeController() { *m_alive = false; }

  void AdminModeController::setStatus(TabId tabId, std::string message) {
    if (m_callbacks.setStatus)
      m_callbacks.setStatus(tabId, std::move(message));
  }

  bool AdminModeController::enterAdministratorMode(
      TabId tabId,
      std::optional<std::filesystem::path> targetDirectory
  ) {
    auto* tab = m_tabs.findTab(tabId);
    if (tab == nullptr)
      return false;
    if (!m_callbacks.adminModeEnabled || !m_callbacks.adminModeEnabled()) {
      if (tab->active)
        setStatus(tabId, "Administrator Mode is disabled in Settings.");
      return false;
    }
    if (tab->session.browsingArchive()) {
      setStatus(tabId, "Administrator Mode is unavailable inside archives");
      return false;
    }
    if (tab->session.browsingTrash() || (targetDirectory && isTrashTabPath(*targetDirectory))) {
      if (tab->active)
        setStatus(tabId, "Administrator Mode is unavailable in Wastebin");
      return false;
    }
    if (tab->hasActiveAdminSession()) {
      if (targetDirectory && !targetDirectory->empty()) {
        tab->session.navigate(*targetDirectory, true);
        if (m_callbacks.onAdminNavigation)
          m_callbacks.onAdminNavigation(*tab);
        return true;
      }
      return false;
    }
    if (tab->adminSession.isAuthenticating()) {
      if (tab->active)
        setStatus(tabId, "Administrator authentication is already in progress for this tab");
      return false;
    }

    if (!tab->adminSession.hasCustomTimeoutForTesting() && m_callbacks.inactivityTimeoutMs)
      tab->adminSession.setInactivityTimeoutMs(m_callbacks.inactivityTimeoutMs());

    const std::weak_ptr<bool> alive = m_alive;
    const bool started = tab->adminSession.startSessionAsync(
        [this,
         alive,
         tabId,
         targetDirectory = std::move(targetDirectory)](bool, const AdminSessionStatus& status) {
          const auto locked = alive.lock();
          if (!locked || !*locked)
            return;
          const TabId completedTabId = status.tabId != kInvalidTabId ? status.tabId : tabId;
          auto* currentTab = m_tabs.findTab(completedTabId);
          if (currentTab == nullptr)
            return;

          if (status.state == AdminSessionState::Active) {
            currentTab->administratorBrowsing = true;
            if (m_callbacks.onModeEntering)
              m_callbacks.onModeEntering(*currentTab);
            currentTab->cancelStatusFreeSpaceQuery();
            currentTab->cancelSelectionInfoQuery();
            if (targetDirectory && !targetDirectory->empty())
              currentTab->session.navigate(*targetDirectory, true);
            else
              currentTab->session.enumerate(currentTab->session.path());
            if (m_callbacks.onModeEntered)
              m_callbacks.onModeEntered(*currentTab);
            if (currentTab->active)
              setStatus(completedTabId, "Administrator Mode active.");
            else
              currentTab->lastStatusMessage = "Administrator Mode active.";
            return;
          }
          if (status.state == AdminSessionState::Inactive) {
            const std::string message = "Administrator authentication cancelled.";
            if (currentTab->active)
              setStatus(completedTabId, message);
            else
              currentTab->lastStatusMessage = message;
            return;
          }
          if (status.state == AdminSessionState::Failed) {
            const std::string message =
                status.message.empty() ? "Administrator authentication failed." : status.message;
            if (currentTab->active)
              setStatus(completedTabId, message);
            else
              currentTab->lastStatusMessage = message;
          }
        }
    );
    if (started && tab->active)
      setStatus(tabId, "Authenticating Administrator Mode…");
    return started;
  }

  void AdminModeController::finishAdministratorMode(
      TabId tabId,
      const std::string& statusMessage,
      bool modeDisabled
  ) {
    auto* tab = m_tabs.findTab(tabId);
    if (tab == nullptr)
      return;

    if (m_callbacks.onModeExiting)
      m_callbacks.onModeExiting(*tab, modeDisabled);
    tab->leaveAdministratorMode(modeDisabled);
    tab->needsRefresh = false;
    if (modeDisabled) {
      tab->operationResultAfterRefresh.reset();
      tab->session.enumerate(tab->session.path());
    }
    if (m_callbacks.onModeExited)
      m_callbacks.onModeExited(*tab, statusMessage, modeDisabled);
    if (!statusMessage.empty()) {
      if (tab->active)
        setStatus(tabId, statusMessage);
      else
        tab->lastStatusMessage = statusMessage;
    }
    if (!modeDisabled)
      recoverUnprivilegedLocation(tabId, statusMessage);
  }

  void AdminModeController::recordUserActivity(BrowserTab& tab) {
    if (tab.hasActiveAdminSession())
      tab.adminSession.renewActivityAsync();
  }

  bool
  AdminModeController::onSessionStatusChanged(BrowserTab& tab, const AdminSessionStatus& status) {
    if (status.state == AdminSessionState::Failed && tab.administratorBrowsing) {
      finishAdministratorMode(
          tab.id,
          status.message.empty() ? "Administrator Mode ended." : status.message
      );
      return true;
    }
    if (m_callbacks.onSessionStateChanged)
      m_callbacks.onSessionStateChanged(tab, status);
    return false;
  }

  void AdminModeController::applySettings(bool enabled) {
    if (enabled)
      return;
    constexpr auto message = "Administrator Mode is disabled in Settings.";
    for (const auto& tab : m_tabs.tabs()) {
      if (tab->administratorBrowsing || tab->hasActiveAdminSession()) {
        finishAdministratorMode(tab->id, message, true);
      } else if (tab->adminSession.cancelAuthentication()) {
        if (tab->active)
          setStatus(tab->id, message);
        else
          tab->lastStatusMessage = message;
      }
    }
  }

  void AdminModeController::updateInactivityTimeout(std::uint32_t inactivityTimeoutMs) {
    for (const auto& tab : m_tabs.tabs()) {
      if (!tab->adminSession.hasCustomTimeoutForTesting())
        tab->adminSession.setInactivityTimeoutMs(inactivityTimeoutMs);
    }
  }

  void AdminModeController::setUnprivilegedDirectoryAccessibleHook(
      std::function<std::optional<bool>(const std::filesystem::path&)> hook
  ) {
    m_unprivilegedDirectoryAccessibleHook = std::move(hook);
  }

  void
  AdminModeController::recoverUnprivilegedLocation(TabId tabId, const std::string& statusMessage) {
    auto* tab = m_tabs.findTab(tabId);
    if (tab == nullptr || !m_callbacks.defaultTabPath)
      return;

    GTask* task = g_task_new(
        nullptr,
        nullptr,
        [](GObject*, GAsyncResult* result, gpointer) {
          auto* completed = G_TASK(result);
          const auto& recovery = *static_cast<Recovery*>(g_task_get_task_data(completed));
          const std::unique_ptr<std::filesystem::path> path(
              static_cast<std::filesystem::path*>(g_task_propagate_pointer(completed, nullptr))
          );
          const auto alive = recovery.alive.lock();
          if (!alive || !*alive || !path)
            return;
          auto& controller = *recovery.controller;
          auto* origin = controller.m_tabs.findTab(recovery.tabId);
          if (!origin
              || origin->session.enumerationGeneration() != recovery.enumerationGeneration
              || origin->hasActiveAdminSession())
            return;
          if (*path == origin->session.path())
            origin->session.enumerate(*path);
          else
            origin->session.navigate(*path, false);
          if (origin->active && !recovery.statusMessage.empty())
            controller.setStatus(origin->id, recovery.statusMessage);
          else
            origin->lastStatusMessage = recovery.statusMessage;
        },
        nullptr
    );
    g_task_set_task_data(
        task,
        new Recovery{
            this,
            m_alive,
            tabId,
            tab->session.enumerationGeneration(),
            tab->session.path(),
            m_unprivilegedDirectoryAccessibleHook,
            m_callbacks.defaultTabPath,
            statusMessage
        },
        [](gpointer data) { delete static_cast<Recovery*>(data); }
    );
    g_task_run_in_thread(task, [](GTask* worker, gpointer, gpointer data, GCancellable*) {
      const auto& recovery = *static_cast<Recovery*>(data);
      const auto accessible = [&](const std::filesystem::path& path) {
        return accessibleDirectory(path, recovery.accessHook);
      };
      auto path = recovery.currentPath;
      if (!accessible(path)) {
        path = recovery.defaultPath();
        if (!accessible(path)) {
          path = g_get_home_dir();
          if (!accessible(path))
            path = "/";
        }
      }
      g_task_return_pointer(worker, new std::filesystem::path(std::move(path)), [](gpointer value) {
        delete static_cast<std::filesystem::path*>(value);
      });
    });
    g_object_unref(task);
  }

} // namespace filemanager

#include "filemanager/wastebin/wastebin_maintenance_controller.h"

#include "filemanager/wastebin/wastebin_fallback.h"

#include <array>
#include <chrono>
#include <ctime>
#include <format>
#include <sys/stat.h>
#include <utility>

namespace filemanager {

  WastebinMaintenanceController::WastebinMaintenanceController(
      FileManagerSettings& settings,
      FilesRuntimeState& runtimeState,
      FileOperationManager& operations,
      Callbacks callbacks
  )
      : m_settings(settings),
        m_runtimeState(runtimeState),
        m_operations(operations),
        m_callbacks(std::move(callbacks)) {}

  WastebinMaintenanceController::~WastebinMaintenanceController() { shutdown(); }

  void WastebinMaintenanceController::sync(bool runSoon, bool forPreferenceChange) {
    if (!m_settings.wastebinAutoCleanupEnabled()) {
      m_timer.stop();
      if (m_activeOperationId != 0)
        m_operations.cancel(m_activeOperationId);
      if (forPreferenceChange)
        (void)m_runtimeState.clearWastebinAutoCleanupPolicyToken();
      return;
    }
    if (!m_timer.active())
      m_timer.startRepeating(std::chrono::hours(1), [this] { trigger(false); });
    if (runSoon)
      trigger(forPreferenceChange);
  }

  std::string WastebinMaintenanceController::computePreferencePolicyToken() const {
    const int days = m_settings.wastebinAutoCleanupDays();
    std::string token = std::format("days={}", days);

    const std::array<nythera::config::ConfigKeyPath, 2> keys = {{
        {"files", "wastebin_auto_cleanup_enabled"},
        {"files", "wastebin_auto_cleanup_days"},
    }};
    for (const auto& path : keys) {
      const auto* winner = m_settings.sourceMap().winner(path);
      if (!winner || winner->origin.file.empty()) {
        token += ";unset";
        continue;
      }
      token +=
          std::format(";{}:{}:{}", winner->origin.file, winner->origin.line, winner->origin.column);
      struct stat st{};
      if (::stat(winner->origin.file.c_str(), &st) == 0) {
        token += std::format(
            "@dev={}:ino={}:{}.{}:sz={}",
            static_cast<std::uint64_t>(st.st_dev),
            static_cast<std::uint64_t>(st.st_ino),
            static_cast<std::int64_t>(st.st_mtim.tv_sec),
            static_cast<std::int64_t>(st.st_mtim.tv_nsec),
            static_cast<std::int64_t>(st.st_size)
        );
      }
      struct stat lst{};
      if (::lstat(winner->origin.file.c_str(), &lst) == 0 && S_ISLNK(lst.st_mode)) {
        token += std::format(
            "#lnk={}:{}.{}",
            static_cast<std::uint64_t>(lst.st_ino),
            static_cast<std::int64_t>(lst.st_mtim.tv_sec),
            static_cast<std::int64_t>(lst.st_mtim.tv_nsec)
        );
      }
    }
    return token;
  }

  void WastebinMaintenanceController::trigger(bool forPreferenceChange) {
    if (!m_callbacks.isWindowOpen
        || !m_callbacks.isWindowOpen()
        || (m_callbacks.isQuitting && m_callbacks.isQuitting())
        || !m_settings.wastebinAutoCleanupEnabled()
        || m_activeOperationId != 0
        || m_operations.active()
        || (m_callbacks.hasActiveDeviceOperations && m_callbacks.hasActiveDeviceOperations())
        || wastebin_fallback::productionWastebinForbidden()) {
      return;
    }

    FileOperationManager::AutoCleanupOptions options{
        .maxAgeDays = m_settings.wastebinAutoCleanupDays(),
        .nowUnixSec = static_cast<std::int64_t>(std::time(nullptr)),
        .minIntervalSec = 3600,
        .ignoreCooldown = false,
        .policyToken = forPreferenceChange ? computePreferencePolicyToken() : std::string{},
        .statePath = m_runtimeState.statePath(),
        .completed = [this, alive = std::weak_ptr<bool>(m_alive)](
                         const wastebin_operations::AutoCleanupResult& result,
                         bool deferred
                     ) {
          (void)deferred;
          const auto token = alive.lock();
          if (!token || !*token)
            return;
          m_activeOperationId = 0;
          if (result.removed > 0 && m_callbacks.onItemsRemoved)
            m_callbacks.onItemsRemoved();
        },
    };
    m_activeOperationId = m_operations.autoCleanupWastebin(std::move(options));
  }

  void WastebinMaintenanceController::shutdown() {
    if (m_alive)
      *m_alive = false;
    m_timer.stop();
    if (m_activeOperationId != 0) {
      m_operations.cancel(m_activeOperationId);
      m_activeOperationId = 0;
    }
  }

} // namespace filemanager

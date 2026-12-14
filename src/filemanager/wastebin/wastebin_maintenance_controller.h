#pragma once

#include "core/timer_manager.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/operations/file_operation_manager.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace filemanager {

  class WastebinMaintenanceController {
  public:
    struct Callbacks {
      std::function<bool()> isWindowOpen;
      std::function<bool()> isQuitting;
      std::function<bool()> hasActiveDeviceOperations;
      std::function<void()> onItemsRemoved;
    };

    WastebinMaintenanceController(
        FileManagerSettings& settings,
        FilesRuntimeState& runtimeState,
        FileOperationManager& operations,
        Callbacks callbacks
    );
    ~WastebinMaintenanceController();

    WastebinMaintenanceController(const WastebinMaintenanceController&) = delete;
    WastebinMaintenanceController& operator=(const WastebinMaintenanceController&) = delete;

    void sync(bool runSoon = false, bool forPreferenceChange = false);
    void trigger(bool forPreferenceChange = false);
    void shutdown();
    [[nodiscard]] std::string computePreferencePolicyToken() const;

  private:
    Timer m_timer;
    std::uint64_t m_activeOperationId = 0;
    FileManagerSettings& m_settings;
    FilesRuntimeState& m_runtimeState;
    FileOperationManager& m_operations;
    Callbacks m_callbacks;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
  };

} // namespace filemanager

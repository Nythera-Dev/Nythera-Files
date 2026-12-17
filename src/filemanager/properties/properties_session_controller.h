#pragma once

#include "core/timer_manager.h"
#include "filemanager/views/column_metadata.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <gio/gio.h>
#include <memory>
#include <optional>
#include <string>

class FileManagerTestAccess;
class FileOperationManager;
class PropertiesWindow;

namespace filemanager {
  class BrowserTab;
  class FileManagerSettings;
  class PropertiesFolderScanner;
  class PropertiesModel;

  class PropertiesSessionController {
  public:
    using AdministratorTab = std::function<BrowserTab*()>;

    struct HostCallbacks {
      std::function<bool()> isOpen;
      std::function<void()> markDirtyAndRequestLayout;
      std::function<void()> requestLayout;
      std::function<void()> updatePermissionControls;
      std::function<void()> updateFooter;
      std::function<void()> stopKeyRepeat;
      std::function<void(const std::string&)> updateTitle;
      std::function<void()> onRenameCommitted;
      std::function<void()> refreshExtendedMetadata;
      std::function<bool()> hasPendingAdditionalChanges;
      std::function<void(std::function<void(bool)>)> applyAdditionalChanges;
      std::function<void(bool)> updateMetadataTabButton;
      std::function<void(int)> onMetadataTabFallback;
    };

    PropertiesSessionController(
        FileOperationManager& operations,
        FileManagerSettings& settings,
        PropertiesModel& model,
        PropertiesFolderScanner& scanner,
        HostCallbacks host
    );
    ~PropertiesSessionController();

    static constexpr int kMetadataTab = 3;

    void beginTarget(AdministratorTab administratorTab);
    [[nodiscard]] bool usesAdministratorTab(const BrowserTab& tab) const;
    [[nodiscard]] BrowserTab* activeAdministratorTab() const;
    [[nodiscard]] bool hasAdministratorTab() const noexcept {
      return static_cast<bool>(m_administratorTab);
    }
    [[nodiscard]] std::uint64_t generation() const noexcept { return m_generation; }
    [[nodiscard]] std::uint64_t nextGeneration() noexcept { return ++m_generation; }

    void refreshMetadata();
    void loadChoices();
    void queryFilesystemMetadata();
    void queryMountCapacity();
    void applyPendingChanges();
    void confirmRename(bool applyOtherChanges = false);
    void applyPermissions();
    void applyNextSelectionPermission();
    void applyDefaultApplication();
    void finishAdditionalChanges(bool retainPending = false);
    void finishChanges(bool retainPending = false);

    [[nodiscard]] bool metadataTabAvailable() const;
    [[nodiscard]] int adjacentTab(int currentTab, int tabCount, int delta) const;
    void refreshExtendedMetadata(int& currentTab);
    void requestExtendedMetadata(int currentTab);
    [[nodiscard]] const std::optional<MetadataValues>& extendedMetadata() const noexcept {
      return m_extendedMetadata;
    }

    bool handleDeferClose(bool discard, bool editingName, bool& outDiscardRequested);
    void cancelForClose(bool finishOperation);

    [[nodiscard]] bool applying() const noexcept { return m_applying; }
    [[nodiscard]] bool refreshing() const noexcept { return m_refreshing; }
    [[nodiscard]] bool choicesLoading() const noexcept { return m_choicesLoading; }
    [[nodiscard]] bool renaming() const noexcept { return m_renaming; }
    [[nodiscard]] bool continueAfterRename() const noexcept { return m_continueAfterRename; }
    [[nodiscard]] std::uint64_t operation() const noexcept { return m_operation; }

  private:
    friend class ::PropertiesWindow;
    friend class ::FileManagerTestAccess;

    void queryReady(GFileInfo* info, const std::string& error);
    void queryUserFileInfo();
    void filesystemReady(GFileInfo* info);

    FileOperationManager& m_operations;
    FileManagerSettings& m_settings;
    PropertiesModel& m_model;
    PropertiesFolderScanner& m_scanner;
    HostCallbacks m_host;

    AdministratorTab m_administratorTab;
    std::uint64_t m_administratorGeneration = 0;
    std::uint64_t m_generation = 0;
    std::uint64_t m_operation = 0;
    bool m_choicesLoading = false;
    bool m_refreshing = false;
    bool m_applying = false;
    bool m_renaming = false;
    bool m_continueAfterRename = false;
    std::size_t m_selectionPermissionIndex = 0;
    std::uint64_t m_selectionPermissionSucceeded = 0;
    std::uint64_t m_selectionPermissionFailed = 0;
    std::shared_ptr<nythera::metadata::Service> m_extendedMetadataService;
    nythera::metadata::Service::Client m_extendedMetadataClient = 0;
    Timer m_extendedMetadataDispatch;
    std::optional<MetadataValues> m_extendedMetadata;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
  };
} // namespace filemanager

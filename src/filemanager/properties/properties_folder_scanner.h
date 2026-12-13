#pragma once

#include "filemanager/directory/folder_size.h"
#include "filemanager/properties/properties_model.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <gio/gio.h>
#include <memory>
#include <vector>

class FileManagerTestAccess;

namespace filemanager {
  class BrowserTab;

  class PropertiesFolderScanner {
  public:
    struct Callbacks {
      std::function<bool()> hasAdministratorTab;
      std::function<BrowserTab*()> activeAdministratorTab;
      std::function<std::uint64_t()> currentGeneration;
      std::function<std::filesystem::path()> currentPath;
      std::function<void()> onRowsChanged;
      std::function<void(const FolderSizeResult&)> onSelectionCompleted;
    };

    explicit PropertiesFolderScanner(Callbacks callbacks);
    ~PropertiesFolderScanner();

    void cancel();
    void requestStop();
    void ensureFolderSize(const FolderSizeRequest& target, std::uint64_t generation);
    void ensureSelectionSize(
        const std::filesystem::path& primaryPath, const std::vector<std::filesystem::path>& selectionPaths,
        std::vector<SelectionPermissionItem>& permissionItems, bool& sameFilesystem, std::uint64_t& filesystemDevice,
        std::uint64_t generation
    );

    [[nodiscard]] bool scanning() const noexcept { return m_folderScanning; }
    [[nodiscard]] bool complete() const noexcept { return m_folderComplete; }
    [[nodiscard]] const FolderSizeResult& result() const noexcept { return m_folderResult; }

  private:
    friend class ::FileManagerTestAccess;

    void scanAdministratorSelectionItem(
        std::size_t index, std::shared_ptr<FolderSizeResult> total,
        const std::vector<std::filesystem::path>& selectionPaths, std::vector<SelectionPermissionItem>& permissionItems,
        bool& sameFilesystem, std::uint64_t& filesystemDevice, std::uint64_t generation
    );
    void finishSelectionSize(FolderSizeResult result);

    Callbacks m_callbacks;
    GCancellable* m_folderCancel = nullptr;
    std::function<bool()> m_cancelProtectedFolderSize;
    FolderSizeRequest m_folderRequest;
    FolderSizeResult m_folderResult;
    std::uint64_t m_folderRevision = 0;
    bool m_folderScanning = false;
    bool m_folderComplete = false;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
  };
} // namespace filemanager

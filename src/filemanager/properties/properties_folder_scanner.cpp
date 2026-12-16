#include "filemanager/properties/properties_folder_scanner.h"

#include "filemanager/gio_file_size.h"
#include "filemanager/properties/property_operations.h"
#include "filemanager/workspace/browser_tab.h"

#include <limits>
#include <utility>

namespace filemanager {
  PropertiesFolderScanner::PropertiesFolderScanner(Callbacks callbacks)
      : m_callbacks(std::move(callbacks)) {}

  PropertiesFolderScanner::~PropertiesFolderScanner() {
    *m_alive = false;
    cancel();
  }

  void PropertiesFolderScanner::cancel() {
    ++m_folderRevision;
    if (auto cancelProtected = std::exchange(m_cancelProtectedFolderSize, {}))
      (void)cancelProtected();
    if (m_folderCancel) {
      g_cancellable_cancel(m_folderCancel);
      g_clear_object(&m_folderCancel);
    }
    m_folderScanning = false;
    m_folderComplete = false;
    m_folderRequest = {};
    m_folderResult = {};
  }

  void PropertiesFolderScanner::requestStop() {
    if (m_folderScanning && m_folderCancel) {
      g_cancellable_cancel(m_folderCancel);
      if (m_cancelProtectedFolderSize)
        (void)m_cancelProtectedFolderSize();
    }
  }

  void PropertiesFolderScanner::ensureSelectionSize(
      const std::filesystem::path& primaryPath,
      const std::vector<std::filesystem::path>& selectionPaths,
      std::vector<SelectionPermissionItem>& permissionItems,
      bool& sameFilesystem,
      std::uint64_t& filesystemDevice,
      std::uint64_t generation
  ) {
    const FolderSizeRequest target{primaryPath, 0, 0};
    if (target == m_folderRequest && (m_folderScanning || m_folderComplete)) {
      if (m_callbacks.onRowsChanged)
        m_callbacks.onRowsChanged();
      return;
    }
    cancel();
    m_folderRequest = target;
    m_folderCancel = g_cancellable_new();
    m_folderScanning = true;
    if (m_callbacks.onRowsChanged)
      m_callbacks.onRowsChanged();
    if (m_callbacks.hasAdministratorTab && m_callbacks.hasAdministratorTab()) {
      if (!m_callbacks.activeAdministratorTab || !m_callbacks.activeAdministratorTab()) {
        auto failed =
            FolderSizeResult{.failed = true, .reason = "The Administrator session has ended."};
        finishSelectionSize(std::move(failed));
      } else {
        scanAdministratorSelectionItem(
            0,
            std::make_shared<FolderSizeResult>(),
            selectionPaths,
            permissionItems,
            sameFilesystem,
            filesystemDevice,
            generation
        );
      }
      return;
    }
    calculateSelectionSizeAsync(
        selectionPaths,
        m_folderCancel,
        [this, alive = std::weak_ptr<bool>(m_alive), generation, revision = m_folderRevision](
            FolderSizeResult size
        ) {
          const auto token = alive.lock();
          if (token
              && *token
              && m_callbacks.currentGeneration
              && generation == m_callbacks.currentGeneration()
              && revision == m_folderRevision)
            finishSelectionSize(std::move(size));
        }
    );
  }

  void PropertiesFolderScanner::finishSelectionSize(FolderSizeResult result) {
    m_folderResult = std::move(result);
    m_folderScanning = false;
    m_folderComplete = true;
    m_cancelProtectedFolderSize = {};
    g_clear_object(&m_folderCancel);
    if (m_callbacks.onSelectionCompleted)
      m_callbacks.onSelectionCompleted(m_folderResult);
  }

  void PropertiesFolderScanner::scanAdministratorSelectionItem(
      std::size_t index,
      std::shared_ptr<FolderSizeResult> total,
      const std::vector<std::filesystem::path>& selectionPaths,
      std::vector<SelectionPermissionItem>& permissionItems,
      bool& sameFilesystem,
      std::uint64_t& filesystemDevice,
      std::uint64_t generation
  ) {
    if (m_folderCancel && g_cancellable_is_cancelled(m_folderCancel)) {
      total->cancelled = true;
      finishSelectionSize(std::move(*total));
      return;
    }
    auto* tab = m_callbacks.activeAdministratorTab ? m_callbacks.activeAdministratorTab() : nullptr;
    if (!tab) {
      total->failed = true;
      ++total->errors;
      total->reason = "The originating Administrator session has ended.";
      finishSelectionSize(std::move(*total));
      return;
    }
    if (index >= selectionPaths.size()) {
      finishSelectionSize(std::move(*total));
      return;
    }
    const auto revision = m_folderRevision;
    const auto& path = selectionPaths[index];
    const auto alive = std::weak_ptr<bool>(m_alive);
    if (!tab->adminSession.statInfoAsync(
            path,
            true,
            [this,
             alive,
             generation,
             revision,
             index,
             path,
             total,
             &selectionPaths,
             &permissionItems,
             &sameFilesystem,
             &filesystemDevice](bool ok, const auto& record, auto, const std::string& detail) {
              const auto token = alive.lock();
              if (!token
                  || !*token
                  || !m_callbacks.currentGeneration
                  || generation != m_callbacks.currentGeneration()
                  || revision != m_folderRevision
                  || index >= selectionPaths.size()
                  || path != selectionPaths[index])
                return;
              auto* currentTab = m_callbacks.activeAdministratorTab
                  ? m_callbacks.activeAdministratorTab()
                  : nullptr;
              g_autoptr(GFileInfo) info = ok ? decodePropertyInfo(record.properties) : nullptr;
              if (!currentTab || !info) {
                total->failed = true;
                total->allocatedSizeAvailable = false;
                ++total->errors;
                if (total->reason.empty())
                  total->reason =
                      detail.empty() ? "Administrator metadata is unavailable." : detail;
                if (total->diagnostics.size() < 16)
                  total->diagnostics.push_back(
                      {path.string(), "inspect selected item", 0, true, total->reason}
                  );
                scanAdministratorSelectionItem(
                    index + 1,
                    total,
                    selectionPaths,
                    permissionItems,
                    sameFilesystem,
                    filesystemDevice,
                    generation
                );
                return;
              }
              const auto mode = g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_MODE);
              const auto device =
                  g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_DEVICE);
              const auto inode =
                  g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_UNIX_INODE);
              const auto uid = g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_UID);
              const auto gid = g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_GID);
              const auto type = g_file_info_get_file_type(info);
              const bool directory = type == G_FILE_TYPE_DIRECTORY;
              const bool symlink = g_file_info_get_is_symlink(info);
              auto& selected = permissionItems[index];
              selected.device = device;
              selected.inode = inode;
              selected.mode = mode & 07777U;
              selected.directory = directory;
              selected.supported = !symlink
                  && (type == G_FILE_TYPE_DIRECTORY || type == G_FILE_TYPE_REGULAR)
                  && g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_UNIX_MODE)
                  && g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_UNIX_INODE)
                  && g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_UNIX_DEVICE);
              selected.owner = uid;
              selected.group = gid;
              if (index == 0) {
                filesystemDevice = device;
                sameFilesystem = true;
              } else {
                sameFilesystem = sameFilesystem && filesystemDevice == device;
              }
              if (!directory) {
                FolderSizeResult itemResult;
                if (symlink)
                  ++itemResult.links;
                else if (type == G_FILE_TYPE_REGULAR)
                  ++itemResult.files;
                else
                  ++itemResult.other;
                if (const auto size = gioFileSize(info))
                  itemResult.bytes = *size;
                else if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_SIZE)) {
                  ++itemResult.errors;
                  itemResult.reason = "File size is outside the supported range.";
                }
                if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_UNIX_BLOCKS)) {
                  const auto blocks =
                      g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_UNIX_BLOCKS);
                  if (blocks <= std::numeric_limits<std::uint64_t>::max() / 512ULL)
                    itemResult.allocatedBytes = blocks * 512ULL;
                  else {
                    itemResult.allocatedSizeAvailable = false;
                    ++itemResult.errors;
                    if (itemResult.reason.empty())
                      itemResult.reason = "Allocated byte total exceeds the supported range.";
                  }
                } else
                  itemResult.allocatedSizeAvailable = false;
                PropertiesModel::mergeSelectionScan(*total, itemResult, path);
                scanAdministratorSelectionItem(
                    index + 1,
                    total,
                    selectionPaths,
                    permissionItems,
                    sameFilesystem,
                    filesystemDevice,
                    generation
                );
                return;
              }
              auto operation = currentTab->adminSession.runOperation(
                  {.kind = file_operation_engine::Kind::ProtectedFolderSize,
                   .destination = path.string(),
                   .renameIdentity = {{device, inode}}},
                  currentTab->adminSession.sessionGeneration(),
                  nullptr,
                  [this,
                   alive,
                   generation,
                   revision,
                   index,
                   path,
                   total,
                   &selectionPaths,
                   &permissionItems,
                   &sameFilesystem,
                   &filesystemDevice](const AdminServerFrame& frame) {
                    const auto frameToken = alive.lock();
                    if (!frameToken
                        || !*frameToken
                        || !m_callbacks.currentGeneration
                        || generation != m_callbacks.currentGeneration()
                        || revision != m_folderRevision
                        || index >= selectionPaths.size()
                        || path != selectionPaths[index])
                      return;
                    m_cancelProtectedFolderSize = {};
                    const auto folder = decodeFolderSizeResult(frame.customDescription)
                                            .value_or(
                                                FolderSizeResult{
                                                    .allocatedSizeAvailable = false,
                                                    .failed = true,
                                                    .reason = frame.detail
                                                }
                                            );
                    PropertiesModel::mergeSelectionScan(*total, folder, path);
                    scanAdministratorSelectionItem(
                        index + 1,
                        total,
                        selectionPaths,
                        permissionItems,
                        sameFilesystem,
                        filesystemDevice,
                        generation
                    );
                  }
              );
              m_cancelProtectedFolderSize = std::move(operation.cancel);
            },
            AdminStatDetail::Properties
        )) {
      total->failed = true;
      total->allocatedSizeAvailable = false;
      ++total->errors;
      if (total->reason.empty())
        total->reason = "Could not request Administrator metadata.";
      scanAdministratorSelectionItem(
          index + 1,
          std::move(total),
          selectionPaths,
          permissionItems,
          sameFilesystem,
          filesystemDevice,
          generation
      );
    }
  }

  void PropertiesFolderScanner::ensureFolderSize(
      const FolderSizeRequest& target,
      std::uint64_t generation
  ) {
    if (target == m_folderRequest && (m_folderScanning || m_folderComplete)) {
      if (m_callbacks.onRowsChanged)
        m_callbacks.onRowsChanged();
      return;
    }
    cancel();
    m_folderRequest = target;
    m_folderCancel = g_cancellable_new();
    m_folderScanning = true;
    if (m_callbacks.onRowsChanged)
      m_callbacks.onRowsChanged();
    if (m_callbacks.hasAdministratorTab && m_callbacks.hasAdministratorTab()) {
      auto* tab =
          m_callbacks.activeAdministratorTab ? m_callbacks.activeAdministratorTab() : nullptr;
      if (!tab) {
        m_folderResult = {.failed = true, .reason = "The originating Administrator session ended."};
        m_folderScanning = false;
        m_folderComplete = true;
        g_clear_object(&m_folderCancel);
        if (m_callbacks.onRowsChanged)
          m_callbacks.onRowsChanged();
        return;
      }
      auto operation = tab->adminSession.runOperation(
          {.kind = file_operation_engine::Kind::ProtectedFolderSize,
           .destination = target.path.string(),
           .renameIdentity = {{target.device, target.inode}}},
          tab->adminSession.sessionGeneration(),
          nullptr,
          [this,
           alive = std::weak_ptr<bool>(m_alive),
           revision = m_folderRevision](const AdminServerFrame& frame) {
            const auto token = alive.lock();
            if (!token || !*token || revision != m_folderRevision)
              return;
            m_cancelProtectedFolderSize = {};
            m_folderResult =
                decodeFolderSizeResult(frame.customDescription)
                    .value_or(FolderSizeResult{.failed = true, .reason = frame.detail});
            m_folderScanning = false;
            m_folderComplete = true;
            g_clear_object(&m_folderCancel);
            if (m_callbacks.onRowsChanged)
              m_callbacks.onRowsChanged();
          }
      );
      m_cancelProtectedFolderSize = std::move(operation.cancel);
      return;
    }
    struct Completion {
      PropertiesFolderScanner* scanner;
      std::weak_ptr<bool> alive;
      std::uint64_t generation;
      std::uint64_t revision;
      FolderSizeRequest target;
    };
    struct Work {
      FolderSizeRequest target;
      GCancellable* cancel;
    };
    auto* task = g_task_new(
        nullptr,
        nullptr,
        [](GObject*, GAsyncResult* result, gpointer data) {
          std::unique_ptr<Completion> request(static_cast<Completion*>(data));
          std::unique_ptr<FolderSizeResult> size(
              static_cast<FolderSizeResult*>(g_task_propagate_pointer(G_TASK(result), nullptr))
          );
          const auto alive = request->alive.lock();
          if (!alive || !*alive)
            return;
          auto* scanner = request->scanner;
          const auto currentGen =
              scanner->m_callbacks.currentGeneration ? scanner->m_callbacks.currentGeneration() : 0;
          const auto currentPath = scanner->m_callbacks.currentPath
              ? scanner->m_callbacks.currentPath()
              : std::filesystem::path{};
          if (request->generation != currentGen
              || request->revision != scanner->m_folderRevision
              || request->target != scanner->m_folderRequest
              || request->target.path != currentPath)
            return;
          scanner->m_folderResult = std::move(*size);
          scanner->m_folderScanning = false;
          scanner->m_folderComplete = true;
          g_clear_object(&scanner->m_folderCancel);
          if (scanner->m_callbacks.onRowsChanged)
            scanner->m_callbacks.onRowsChanged();
        },
        new Completion{this, m_alive, generation, m_folderRevision, target}
    );
    g_task_set_task_data(
        task,
        new Work{target, G_CANCELLABLE(g_object_ref(m_folderCancel))},
        [](gpointer data) {
          auto* work = static_cast<Work*>(data);
          g_object_unref(work->cancel);
          delete work;
        }
    );
    g_task_run_in_thread(task, [](GTask* worker, gpointer, gpointer data, GCancellable*) {
      auto* work = static_cast<Work*>(data);
      auto* result = new FolderSizeResult(calculateFolderSize(work->target, [work] {
        return g_cancellable_is_cancelled(work->cancel);
      }));
      g_task_return_pointer(worker, result, [](gpointer value) {
        delete static_cast<FolderSizeResult*>(value);
      });
    });
    g_object_unref(task);
  }
} // namespace filemanager

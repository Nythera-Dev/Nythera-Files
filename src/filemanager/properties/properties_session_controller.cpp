#include "filemanager/properties/properties_session_controller.h"

#include "core/files/metadata/capabilities.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/directory/file_entry_info.h"
#include "filemanager/interaction/file_interaction.h"
#include "filemanager/metadata_extractors.h"
#include "filemanager/operations/file_operation_manager.h"
#include "filemanager/properties/properties_folder_scanner.h"
#include "filemanager/properties/properties_model.h"
#include "filemanager/properties/property_metadata.h"
#include "filemanager/properties/property_operations.h"
#include "filemanager/ui/byte_size_format.h"
#include "filemanager/workspace/browser_tab.h"
#include "ui/dialogs/file_artwork.h"

#include <algorithm>
#include <chrono>
#include <gio/gunixmounts.h>
#include <sys/statvfs.h>
#include <utility>

namespace filemanager {
  namespace {
    struct SessionQueryData {
      PropertiesSessionController* controller;
      std::weak_ptr<bool> alive;
      std::uint64_t generation;
      std::filesystem::path path;
    };
  } // namespace

  PropertiesSessionController::PropertiesSessionController(
      FileOperationManager& operations,
      FileManagerSettings& settings,
      PropertiesModel& model,
      PropertiesFolderScanner& scanner,
      HostCallbacks host
  )
      : m_operations(operations),
        m_settings(settings),
        m_model(model),
        m_scanner(scanner),
        m_host(std::move(host)) {}

  PropertiesSessionController::~PropertiesSessionController() {
    *m_alive = false;
    m_extendedMetadataDispatch.stop();
    if (m_extendedMetadataClient && m_extendedMetadataService) {
      m_extendedMetadataService->removeClient(m_extendedMetadataClient);
      m_extendedMetadataClient = 0;
    }
  }

  void PropertiesSessionController::beginTarget(AdministratorTab administratorTab) {
    m_administratorTab = std::move(administratorTab);
    const auto* tab = m_administratorTab ? m_administratorTab() : nullptr;
    m_administratorGeneration = tab ? tab->adminSession.sessionGeneration() : 0;
    ++m_generation;
    m_renaming = false;
    m_continueAfterRename = false;
    m_selectionPermissionIndex = 0;
    m_selectionPermissionSucceeded = 0;
    m_selectionPermissionFailed = 0;
    m_refreshing = false;
    m_choicesLoading = false;
    m_operation = 0;
    m_applying = false;
  }

  bool PropertiesSessionController::usesAdministratorTab(const BrowserTab& tab) const {
    return m_administratorTab && m_administratorTab() == &tab;
  }

  BrowserTab* PropertiesSessionController::activeAdministratorTab() const {
    auto* tab = m_administratorTab ? m_administratorTab() : nullptr;
    return tab
            && tab->hasActiveAdminSession()
            && tab->adminSession.sessionGeneration() == m_administratorGeneration
        ? tab
        : nullptr;
  }

  void PropertiesSessionController::refreshMetadata() {
    if (m_model.m_volumeOnly)
      return;
    if (m_administratorTab) {
      auto* tab = activeAdministratorTab();
      if (!tab) {
        queryReady(nullptr, "The originating Administrator session has ended.");
        return;
      }
      const auto generation = m_generation;
      const auto path = m_model.m_path;
      const auto alive = std::weak_ptr<bool>(m_alive);
      if (!tab->adminSession.statInfoAsync(
              path,
              true,
              [this,
               generation,
               path,
               alive](bool ok, const auto& record, auto, const std::string& detail) {
                const auto token = alive.lock();
                if (!token || !*token || generation != m_generation || path != m_model.m_path)
                  return;
                if (!activeAdministratorTab()) {
                  queryReady(nullptr, "The originating Administrator session has ended.");
                  return;
                }
                g_autoptr(GFileInfo) info = ok ? decodePropertyInfo(record.properties) : nullptr;
                queryReady(
                    info,
                    detail.empty() ? "Administrator metadata is unavailable." : detail
                );
              },
              AdminStatDetail::Properties
          ))
        queryReady(nullptr, "Could not request Administrator metadata.");
      return;
    }
    queryUserFileInfo();
  }

  void PropertiesSessionController::queryUserFileInfo() {
    g_autoptr(GFile) file = PropertiesModel::fileForPath(m_model.m_path);
    g_file_query_info_async(
        file,
        m_administratorTab
            ? "standard::name,standard::type,standard::is-symlink,standard::content-type,"
              "standard::size,time::modified,unix::device,unix::inode,access::can-read"
            : kPropertyInfoAttributes,
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
        G_PRIORITY_DEFAULT,
        nullptr,
        [](GObject* source, GAsyncResult* result, gpointer data) {
          std::unique_ptr<SessionQueryData> request(static_cast<SessionQueryData*>(data));
          g_autoptr(GError) error = nullptr;
          g_autoptr(GFileInfo) info = g_file_query_info_finish(G_FILE(source), result, &error);
          const auto alive = request->alive.lock();
          auto* self = request->controller;
          if (!alive
              || !*alive
              || request->generation != self->m_generation
              || request->path != self->m_model.m_path)
            return;
          if (!self->m_administratorTab) {
            self->queryReady(info, error ? error->message : std::string{});
            return;
          }

          // Keep helper-only records out of extractors and verify that the user
          // query still describes the very same regular file.
          if (!self->activeAdministratorTab()
              || !self->m_model.m_itemAvailable
              || !info
              || g_file_info_get_file_type(info) != G_FILE_TYPE_REGULAR
              || !g_file_info_get_attribute_boolean(info, G_FILE_ATTRIBUTE_ACCESS_CAN_READ))
            return;
          auto entry = makeFileEntry(info, request->path);
          if (!entry.hasIdentity
              || entry.device != self->m_model.m_device
              || entry.inode != self->m_model.m_inode)
            return;
          self->m_model.m_metadataEntry = std::move(entry);
          if (self->m_host.refreshExtendedMetadata)
            self->m_host.refreshExtendedMetadata();
        },
        new SessionQueryData{this, m_alive, m_generation, m_model.m_path}
    );
  }

  void PropertiesSessionController::loadChoices() {
    if (m_choicesLoading)
      return;
    m_choicesLoading = true;
    struct Choices {
      PropertyAccounts accounts;
      std::string mime;
      std::vector<std::shared_ptr<GAppInfo>> apps;
      std::shared_ptr<GAppInfo> current;
    };
    auto* task = g_task_new(
        nullptr,
        nullptr,
        [](GObject*, GAsyncResult* result, gpointer data) {
          std::unique_ptr<SessionQueryData> request(static_cast<SessionQueryData*>(data));
          std::unique_ptr<Choices> choices(
              static_cast<Choices*>(g_task_propagate_pointer(G_TASK(result), nullptr))
          );
          const auto alive = request->alive.lock();
          if (!alive
              || !*alive
              || request->generation != request->controller->m_generation
              || (!request->path.empty() && request->path != request->controller->m_model.m_path))
            return;
          auto* controller = request->controller;
          controller->m_choicesLoading = false;
          controller->m_model.applyChoices(
              std::move(choices->accounts),
              std::move(choices->apps),
              std::move(choices->current)
          );
          if (controller->m_host.markDirtyAndRequestLayout)
            controller->m_host.markDirtyAndRequestLayout();
        },
        new SessionQueryData{this, m_alive, m_generation, m_model.m_path}
    );
    g_task_set_task_data(task, new Choices{{}, m_model.m_mime, {}, {}}, [](gpointer data) {
      delete static_cast<Choices*>(data);
    });
    g_task_run_in_thread(task, [](GTask* worker, gpointer, gpointer data, GCancellable*) {
      auto* choices = static_cast<Choices*>(data);
      choices->accounts = propertyAccounts();
      if (!choices->mime.empty()) {
        choices->current = std::shared_ptr<GAppInfo>(
            g_app_info_get_default_for_type(choices->mime.c_str(), FALSE),
            g_object_unref
        );
        GList* apps = g_app_info_get_all_for_type(choices->mime.c_str());
        for (GList* item = apps; item; item = item->next) {
          auto* app = G_APP_INFO(item->data);
          if (g_app_info_get_id(app))
            choices->apps.emplace_back(app, g_object_unref);
          else
            g_object_unref(app);
        }
        g_list_free(apps);
      }
      g_task_return_pointer(worker, new Choices(std::move(*choices)), [](gpointer value) {
        delete static_cast<Choices*>(value);
      });
    });
    g_object_unref(task);
  }

  void PropertiesSessionController::queryFilesystemMetadata() {
    if ((m_host.isOpen && !m_host.isOpen()) || !m_generation)
      return;
    const auto generation = m_generation;
    struct MountData {
      std::filesystem::path path;
      PropertySection section{PropertySectionId::Filesystem, "Filesystem", {}};
      bool mountTarget = false;
      bool selectionShared = false;
    };
    auto* task = g_task_new(
        nullptr,
        nullptr,
        [](GObject*, GAsyncResult* result, gpointer data) {
          std::unique_ptr<SessionQueryData> request(static_cast<SessionQueryData*>(data));
          std::unique_ptr<MountData> metadata(
              static_cast<MountData*>(g_task_propagate_pointer(G_TASK(result), nullptr))
          );
          const auto alive = request->alive.lock();
          if (!alive
              || !*alive
              || request->generation != request->controller->m_generation
              || request->path != request->controller->m_model.m_path
              || !metadata)
            return;
          auto* controller = request->controller;
          controller->m_model.m_mountTarget = metadata->mountTarget;
          controller->queryMountCapacity();
          for (auto& row : metadata->section.rows)
            controller->m_model.m_filesystem.rows.push_back(std::move(row));
          controller->m_model.syncFilesystemSections();
          if (controller->m_host.markDirtyAndRequestLayout)
            controller->m_host.markDirtyAndRequestLayout();
        },
        new SessionQueryData{this, m_alive, generation, m_model.m_path}
    );
    g_task_set_task_data(
        task,
        new MountData{
            m_model.m_path,
            {PropertySectionId::Filesystem, "Filesystem", {}},
            false,
            m_model.m_multipleSelection
        },
        [](gpointer data) { delete static_cast<MountData*>(data); }
    );
    g_task_run_in_thread(task, [](GTask* worker, gpointer, gpointer data, GCancellable*) {
      auto* metadata = static_cast<MountData*>(data);
      if (auto* entry = g_unix_mount_entry_for(metadata->path.c_str(), nullptr)) {
        const auto add = [&](PropertyRowId id, const char* key, const char* value) {
          if (value && *value)
            metadata->section.rows.push_back({id, key, value});
        };
        metadata->mountTarget = metadata->selectionShared
            || propertyMountTarget(metadata->path, g_unix_mount_entry_get_mount_path(entry));
        if (metadata->mountTarget) {
          const char* type = g_unix_mount_entry_get_fs_type(entry);
          const char* options = g_unix_mount_entry_get_options(entry);
          if (type && *type)
            metadata->section.rows.push_back(
                {PropertyRowId::FilesystemType,
                 "Filesystem type",
                 propertyFilesystemTypeDescription(type, options ? options : "")}
            );
          add(PropertyRowId::MountPoint, "Mount point", g_unix_mount_entry_get_mount_path(entry));
          add(PropertyRowId::CustomMetadata,
              "Mount options",
              g_unix_mount_entry_get_options(entry));
        }
        g_unix_mount_entry_free(entry);
      }
      struct statvfs state{};
      if (metadata->mountTarget && statvfs(metadata->path.c_str(), &state) == 0)
        metadata->section.rows.push_back(
            {PropertyRowId::CustomMetadata,
             "Block size",
             formatFixedByteSize(state.f_frsize, nythera::files::SizeUnitFormat::Binary)}
        );
      g_task_return_pointer(worker, new MountData(*metadata), [](gpointer value) {
        delete static_cast<MountData*>(value);
      });
    });
    g_object_unref(task);
  }

  void PropertiesSessionController::queryMountCapacity() {
    if (m_host.isOpen && !m_host.isOpen())
      return;
    const auto generation = m_generation;
    if (m_administratorTab) {
      if (auto* tab = activeAdministratorTab()) {
        (void)tab->adminSession.statVfsAsync(
            m_model.m_path,
            [this, alive = std::weak_ptr<bool>(m_alive), generation, path = m_model.m_path](
                bool ok,
                const AdminStatVfsRecord& record,
                auto,
                const std::string&
            ) {
              const auto token = alive.lock();
              if (!token
                  || !*token
                  || !ok
                  || generation != m_generation
                  || path != m_model.m_path
                  || !activeAdministratorTab())
                return;
              g_autoptr(GFileInfo) info = g_file_info_new();
              g_file_info_set_attribute_boolean(
                  info,
                  G_FILE_ATTRIBUTE_FILESYSTEM_READONLY,
                  record.readOnly
              );
              g_file_info_set_attribute_uint64(
                  info,
                  G_FILE_ATTRIBUTE_FILESYSTEM_SIZE,
                  record.totalBytes
              );
              g_file_info_set_attribute_uint64(
                  info,
                  G_FILE_ATTRIBUTE_FILESYSTEM_FREE,
                  record.freeBytes
              );
              filesystemReady(info);
            }
        );
      }
      return;
    }
    auto* file = PropertiesModel::fileForPath(m_model.m_path);
    auto* filesystemData = new SessionQueryData{this, m_alive, generation, m_model.m_path};
    g_file_query_filesystem_info_async(
        file,
        m_model.m_mountTarget ? G_FILE_ATTRIBUTE_FILESYSTEM_SIZE
            "," G_FILE_ATTRIBUTE_FILESYSTEM_FREE "," G_FILE_ATTRIBUTE_FILESYSTEM_TYPE
            "," G_FILE_ATTRIBUTE_FILESYSTEM_READONLY
                              : G_FILE_ATTRIBUTE_FILESYSTEM_READONLY,
        G_PRIORITY_DEFAULT,
        nullptr,
        [](GObject* source, GAsyncResult* result, gpointer data) {
          std::unique_ptr<SessionQueryData> request(static_cast<SessionQueryData*>(data));
          GError* error = nullptr;
          GFileInfo* info = g_file_query_filesystem_info_finish(G_FILE(source), result, &error);
          const auto alive = request->alive.lock();
          if (alive
              && *alive
              && request->generation == request->controller->m_generation
              && (request->path.empty() || request->path == request->controller->m_model.m_path))
            request->controller->filesystemReady(info);
          if (info)
            g_object_unref(info);
          if (error)
            g_error_free(error);
        },
        filesystemData
    );
    g_object_unref(file);
  }

  void PropertiesSessionController::queryReady(GFileInfo* info, const std::string& error) {
    const bool refreshing = std::exchange(m_refreshing, false);
    if (refreshing)
      m_applying = false;
    bool replaced = false;
    m_model.applyQueryResult(
        info,
        error,
        refreshing,
        static_cast<bool>(m_administratorTab),
        m_settings,
        replaced
    );
    // The tab strip can already exist when the asynchronous query completes.
    if (m_host.refreshExtendedMetadata)
      m_host.refreshExtendedMetadata();
    if (!info || replaced) {
      m_scanner.cancel();
    } else {
      const bool link = g_file_info_get_is_symlink(info);
      if (link) {
        auto* targetFile = PropertiesModel::fileForPath(m_model.m_path);
        g_file_query_info_async(
            targetFile,
            G_FILE_ATTRIBUTE_STANDARD_TYPE "," G_FILE_ATTRIBUTE_STANDARD_ICON,
            G_FILE_QUERY_INFO_NONE,
            G_PRIORITY_DEFAULT,
            nullptr,
            [](GObject* source, GAsyncResult* result, gpointer data) {
              std::unique_ptr<SessionQueryData> request(static_cast<SessionQueryData*>(data));
              g_autoptr(GError) error = nullptr;
              g_autoptr(GFileInfo) targetInfo =
                  g_file_query_info_finish(G_FILE(source), result, &error);
              const auto alive = request->alive.lock();
              auto* controller = request->controller;
              if (!alive
                  || !*alive
                  || request->generation != controller->m_generation
                  || request->path != controller->m_model.m_path
                  || !controller->m_model.m_symlink)
                return;
              controller->m_model.m_symlinkToDirectory =
                  targetInfo && g_file_info_get_file_type(targetInfo) == G_FILE_TYPE_DIRECTORY;
              // Only artwork follows the target. Identity and editable metadata remain link-local.
              if (controller->m_model.m_symlinkToDirectory)
                controller->m_model.m_iconNames =
                    artworkFromFileInfo(targetInfo, request->path, true, true, false).names;
              if (controller->m_host.markDirtyAndRequestLayout)
                controller->m_host.markDirtyAndRequestLayout();
            },
            new SessionQueryData{this, m_alive, m_generation, m_model.m_path}
        );
        g_object_unref(targetFile);
      }
      if (m_administratorTab && !link && g_file_info_get_file_type(info) == G_FILE_TYPE_REGULAR)
        queryUserFileInfo();
      if (!link)
        queryFilesystemMetadata();
      loadChoices();
      if (m_model.m_directory && !link)
        m_scanner.ensureFolderSize(
            {m_model.m_path, m_model.m_device, m_model.m_inode},
            m_generation
        );
    }
    if (m_host.markDirtyAndRequestLayout)
      m_host.markDirtyAndRequestLayout();
    if (m_continueAfterRename) {
      m_continueAfterRename = false;
      if (m_model.m_itemAvailable)
        applyPermissions();
      else {
        m_model.m_renameError = "Incomplete apply. "
            + m_model.m_applySummary
            + "Could not refresh the renamed item; remaining changes were not applied.";
        m_model.m_applySummary.clear();
      }
    }
  }

  void PropertiesSessionController::filesystemReady(GFileInfo* info) {
    bool readOnlyChanged = false;
    m_model.applyFilesystemInfo(info, m_settings, readOnlyChanged);
    if (readOnlyChanged && m_host.updatePermissionControls)
      m_host.updatePermissionControls();
    if (m_model.m_mountTarget && m_host.markDirtyAndRequestLayout)
      m_host.markDirtyAndRequestLayout();
  }

  void PropertiesSessionController::applyPendingChanges() {
    if (m_applying || m_refreshing)
      return;
    if (m_model.m_multipleSelection) {
      m_model.m_applySummary.clear();
      applyPermissions();
      return;
    }
    m_model.m_applySummary.clear();
    if (propertyApplyStep(
            m_model.m_path.filename().string(),
            m_model.m_nameDraft,
            m_model.permissionsPending()
        )
        == PropertyApplyStep::Rename)
      confirmRename(true);
    else
      applyPermissions();
  }

  void PropertiesSessionController::confirmRename(bool applyOtherChanges) {
    if (m_applying || m_refreshing || !m_model.m_itemAvailable)
      return;
    if (m_model.m_nameDraft == m_model.m_path.filename().string()) {
      if (m_host.onRenameCommitted)
        m_host.onRenameCommitted();
      return;
    }
    if (const auto reason = invalidFileNameReason(m_model.m_nameDraft); !reason.empty()) {
      m_model.m_renameError = reason;
      if (m_host.markDirtyAndRequestLayout)
        m_host.markDirtyAndRequestLayout();
      return;
    }
    const auto destination = m_model.m_path.parent_path() / m_model.m_nameDraft;
    auto* administrator = activeAdministratorTab();
    if (m_administratorTab && !administrator) {
      queryReady(nullptr, "The originating Administrator session has ended.");
      return;
    }
    m_continueAfterRename = applyOtherChanges
        && (m_model.permissionsPending()
            || m_model.m_pendingApplication
            || (m_host.hasPendingAdditionalChanges && m_host.hasPendingAdditionalChanges()));
    m_model.m_applySummary.clear();
    m_renaming = m_applying = true;
    const auto alive = std::weak_ptr<bool>(m_alive);
    const auto generation = m_generation;
    m_operation = m_operations.renameChecked(
        m_model.m_path.string(),
        destination.string(),
        m_model.m_device,
        m_model.m_inode,
        [this, alive, generation, destination](bool success, const std::string& message) {
          const auto token = alive.lock();
          if (!token || !*token || generation != m_generation)
            return;
          m_operation = 0;
          m_renaming = m_applying = false;
          if (!success)
            m_model.m_renameError = message;
          else
            m_model.m_renameError.clear();
          if (!success)
            m_continueAfterRename = false;
          if (success) {
            if (m_continueAfterRename)
              m_model.m_applySummary = message + " ";
            m_scanner.cancel();
            m_model.m_path = destination;
            m_model.m_nameDraft = destination.filename().string();
            if (m_host.onRenameCommitted)
              m_host.onRenameCommitted();
            if (m_host.stopKeyRepeat)
              m_host.stopKeyRepeat();
            auto identity = std::ranges::find(
                m_model.m_general,
                PropertySectionId::Identity,
                &PropertySection::id
            );
            if (identity != m_model.m_general.end()) {
              auto name = std::ranges::find(identity->rows, PropertyRowId::Name, &PropertyRow::id);
              if (name != identity->rows.end())
                name->value = m_model.m_nameDraft;
            }
            if (m_host.updateTitle)
              m_host.updateTitle("Properties — " + m_model.m_nameDraft);
            m_choicesLoading = false;
            m_refreshing = true;
            m_model.m_retainPending = true;
            m_model.m_mountTarget = false;
            m_model.m_filesystem.rows.clear();
            m_model.m_capacity = -1.0F;
            refreshMetadata();
          }
          if (m_host.markDirtyAndRequestLayout)
            m_host.markDirtyAndRequestLayout();
        },
        adminOperationContext(administrator)
    );
    if (!m_operation) {
      m_renaming = m_applying = m_continueAfterRename = false;
      m_model.m_renameError = "Wait for Undo or Redo to finish.";
    }
    if (m_host.updatePermissionControls)
      m_host.updatePermissionControls();
  }

  void PropertiesSessionController::applyPermissions() {
    if (m_applying || m_refreshing)
      return;
    // Icon-only edits also reach this step after a successful rename.
    if (!m_model.permissionsPending()) {
      if (m_host.hasPendingAdditionalChanges && m_host.hasPendingAdditionalChanges())
        finishAdditionalChanges();
      return;
    }
    const bool filesystemChange =
        (m_model.m_multipleSelection
             ? m_model.m_selectionTouchedMode != 0
             : ((m_model.m_originalMode ^ m_model.m_editedMode) & 0777) != 0)
        || !m_model.m_pendingOwner.empty()
        || !m_model.m_pendingGroup.empty();
    if (!filesystemChange) {
      applyDefaultApplication();
      return;
    }
    auto* administrator = activeAdministratorTab();
    if (m_administratorTab && !administrator) {
      queryReady(nullptr, "The originating Administrator session has ended.");
      return;
    }
    if (!m_model.m_permissionEditable) {
      m_model.m_permissionError = "Incomplete apply. "
          + m_model.m_applySummary
          + "Permission or ownership changes are unavailable; remaining edits stay staged.";
      m_model.m_applySummary.clear();
      if (m_host.updatePermissionControls)
        m_host.updatePermissionControls();
      return;
    }
    if (m_model.m_multipleSelection) {
      m_applying = true;
      m_selectionPermissionIndex = 0;
      m_selectionPermissionSucceeded = 0;
      m_selectionPermissionFailed = 0;
      m_model.m_permissionError.clear();
      if (m_host.updatePermissionControls)
        m_host.updatePermissionControls();
      applyNextSelectionPermission();
      return;
    }
    const PropertyRequest request{
        m_model.m_path,
        m_model.m_device,
        m_model.m_inode,
        m_model.m_originalMode & 07777U,
        m_model.m_editedMode & 07777U,
        m_model.m_pendingOwner,
        m_model.m_pendingGroup,
        m_model.m_recursive
    };
    m_applying = true;
    const auto alive = std::weak_ptr<bool>(m_alive);
    const auto generation = m_generation;
    m_operation = m_operations.modifyProperties(
        request,
        m_model.m_uid,
        [this, alive, generation](const auto& result) {
          const auto token = alive.lock();
          if (!token || !*token || generation != m_generation)
            return;
          m_operation = 0;
          m_model.m_permissionError =
              result.needsFeedback() ? m_model.m_applySummary + result.summary() : "";
          if (result.ok() && m_model.m_pendingApplication) {
            m_model.m_applySummary += result.summary() + " ";
            applyDefaultApplication();
            return;
          }
          finishAdditionalChanges(!result.ok());
        },
        adminOperationContext(administrator)
    );
    if (!m_operation) {
      m_applying = false;
      m_model.m_permissionError = "An operation on this item is already active.";
    }
    if (m_host.updatePermissionControls)
      m_host.updatePermissionControls();
  }

  void PropertiesSessionController::applyNextSelectionPermission() {
    if (!m_model.m_multipleSelection || !m_applying)
      return;
    while (m_selectionPermissionIndex < m_model.m_selectionPermissionItems.size()
           && m_model.m_selectionPermissionItems[m_selectionPermissionIndex].applied) {
      ++m_selectionPermissionSucceeded;
      ++m_selectionPermissionIndex;
    }
    if (m_selectionPermissionIndex >= m_model.m_selectionPermissionItems.size()) {
      const auto firstError = m_model.m_permissionError;
      m_model.m_permissionError = m_selectionPermissionFailed ? "Updated "
              + std::to_string(m_selectionPermissionSucceeded)
              + " of "
              + std::to_string(m_model.m_selectionPermissionItems.size())
              + " selected items; "
              + std::to_string(m_selectionPermissionFailed)
              + " could not be updated."
              + (firstError.empty() ? "" : " " + firstError)
                                                              : firstError;
      finishChanges(m_selectionPermissionFailed != 0);
      return;
    }
    auto* administrator = activeAdministratorTab();
    if (m_administratorTab && !administrator) {
      ++m_selectionPermissionFailed;
      ++m_selectionPermissionIndex;
      m_model.m_permissionError = "The originating Administrator session has ended.";
      applyNextSelectionPermission();
      return;
    }
    const auto& item = m_model.m_selectionPermissionItems[m_selectionPermissionIndex];
    const auto touched = m_model.m_selectionTouchedMode;
    const auto edited = (item.mode & ~touched) | (m_model.m_editedMode & touched);
    PropertyRequest request{
        item.path,
        item.device,
        item.inode,
        item.mode,
        edited,
        {},
        {},
        m_model.m_recursive && item.directory
    };
    const auto alive = std::weak_ptr<bool>(m_alive);
    const auto generation = m_generation;
    m_operation = m_operations.modifyProperties(
        std::move(request),
        m_model.m_uid,
        [this, alive, generation](const PropertyResult& result) {
          const auto token = alive.lock();
          if (!token || !*token || generation != m_generation)
            return;
          m_operation = 0;
          auto& completed = m_model.m_selectionPermissionItems[m_selectionPermissionIndex];
          if (result.ok()) {
            completed.mode = (completed.mode & ~m_model.m_selectionTouchedMode)
                | (m_model.m_editedMode & m_model.m_selectionTouchedMode);
            completed.applied = true;
            ++m_selectionPermissionSucceeded;
          } else {
            ++m_selectionPermissionFailed;
          }
          if (result.needsFeedback() && m_model.m_permissionError.empty())
            m_model.m_permissionError = result.summary();
          if (result.cancelled)
            m_selectionPermissionIndex = m_model.m_selectionPermissionItems.size();
          else
            ++m_selectionPermissionIndex;
          applyNextSelectionPermission();
        },
        adminOperationContext(administrator)
    );
    if (!m_operation) {
      ++m_selectionPermissionFailed;
      ++m_selectionPermissionIndex;
      if (m_model.m_permissionError.empty())
        m_model.m_permissionError = "An operation on a selected item is already active.";
      applyNextSelectionPermission();
    }
  }

  void PropertiesSessionController::applyDefaultApplication() {
    if (!m_model.m_pendingApplication || m_model.m_mime.empty()) {
      finishAdditionalChanges();
      return;
    }
    struct ApplicationChange {
      std::shared_ptr<GAppInfo> app;
      std::string mime;
    };
    m_applying = true;
    if (m_host.updatePermissionControls)
      m_host.updatePermissionControls();
    auto* task = g_task_new(
        nullptr,
        nullptr,
        [](GObject*, GAsyncResult* result, gpointer data) {
          std::unique_ptr<SessionQueryData> request(static_cast<SessionQueryData*>(data));
          GError* error = nullptr;
          const bool ok = g_task_propagate_boolean(G_TASK(result), &error);
          const auto alive = request->alive.lock();
          if (alive
              && *alive
              && request->generation == request->controller->m_generation
              && (request->path.empty() || request->path == request->controller->m_model.m_path)) {
            auto* controller = request->controller;
            if (ok) {
              controller->m_model.m_pendingApplication.reset();
              controller->m_model.m_applicationError.clear();
            } else {
              controller->m_model.m_applicationError = controller->m_model.m_applySummary
                  + "Could not save default application: "
                  + (error ? error->message : "Unknown error");
            }
            controller->finishAdditionalChanges(!ok);
          }
          g_clear_error(&error);
        },
        new SessionQueryData{this, m_alive, m_generation, m_model.m_path}
    );
    g_task_set_task_data(
        task,
        new ApplicationChange{m_model.m_pendingApplication, m_model.m_mime},
        [](gpointer data) { delete static_cast<ApplicationChange*>(data); }
    );
    g_task_run_in_thread(task, [](GTask* worker, gpointer, gpointer data, GCancellable*) {
      const auto* change = static_cast<ApplicationChange*>(data);
      GError* error = nullptr;
      if (savePropertyDefaultApplication(change->app.get(), change->mime, &error))
        g_task_return_boolean(worker, true);
      else if (error)
        g_task_return_error(worker, error);
      else
        g_task_return_new_error(
            worker,
            G_IO_ERROR,
            G_IO_ERROR_FAILED,
            "Could not save default application"
        );
    });
    g_object_unref(task);
  }

  void PropertiesSessionController::finishChanges(bool retainPending) {
    if (m_model.m_multipleSelection) {
      m_model.m_retainPending = false;
      m_applying = false;
      if (!retainPending) {
        m_model.m_recursive = false;
        m_model.m_selectionTouchedMode = 0;
      }
      m_model.m_originalMode = 0;
      for (auto& item : m_model.m_selectionPermissionItems) {
        m_model.m_originalMode |= item.mode;
        if (!retainPending)
          item.applied = false;
      }
      m_model.m_editedMode = (m_model.m_originalMode & ~m_model.m_selectionTouchedMode)
          | (m_model.m_editedMode & m_model.m_selectionTouchedMode);
      if (m_host.updatePermissionControls)
        m_host.updatePermissionControls();
      return;
    }
    m_model.m_retainPending = retainPending;
    // Keep the footer busy until the refreshed metadata resolves which edits remain staged.
    m_applying = true;
    m_model.m_applySummary.clear();
    m_model.m_recursive = false;
    m_refreshing = true;
    m_model.m_filesystem.rows.clear();
    refreshMetadata();
    if (m_host.updatePermissionControls)
      m_host.updatePermissionControls();
  }

  void PropertiesSessionController::finishAdditionalChanges(bool retainPending) {
    if (!m_host.hasPendingAdditionalChanges
        || !m_host.hasPendingAdditionalChanges()
        || !m_host.applyAdditionalChanges) {
      finishChanges(retainPending);
      return;
    }
    m_applying = true;
    if (m_host.updatePermissionControls)
      m_host.updatePermissionControls();
    const auto alive = std::weak_ptr<bool>(m_alive);
    const auto generation = m_generation;
    m_host.applyAdditionalChanges([this, alive, generation, retainPending](bool success) {
      const auto token = alive.lock();
      if (!token || !*token || generation != m_generation)
        return;
      finishChanges(retainPending || !success);
    });
  }

  bool PropertiesSessionController::metadataTabAvailable() const {
    return m_model.m_metadataEntry
        && !m_model.m_metadataEntry->isDir
        && !m_model.m_metadataEntry->isSymlink
        && nythera::metadata::supportsExtendedMetadata(
               m_model.m_metadataEntry->absPath,
               m_model.m_metadataEntry->type,
               applicationMetadataExtractors()
        );
  }

  int PropertiesSessionController::adjacentTab(int currentTab, int tabCount, int delta) const {
    const int next = (currentTab + delta + tabCount) % tabCount;
    return next == kMetadataTab && !metadataTabAvailable() ? (next + delta + tabCount) % tabCount
                                                           : next;
  }

  void PropertiesSessionController::refreshExtendedMetadata(int& currentTab) {
    m_extendedMetadataDispatch.stop();
    if (m_extendedMetadataClient) {
      m_extendedMetadataService->removeClient(m_extendedMetadataClient);
      m_extendedMetadataClient = 0;
    }
    m_extendedMetadata.reset();
    const bool available = metadataTabAvailable();
    if (m_host.updateMetadataTabButton)
      m_host.updateMetadataTabButton(available);
    if (currentTab == kMetadataTab) {
      if (!available)
        currentTab = kMetadataTab - 1;
      if (m_host.markDirtyAndRequestLayout)
        m_host.markDirtyAndRequestLayout();
    }
  }

  void PropertiesSessionController::requestExtendedMetadata(int currentTab) {
    using namespace nythera::metadata;
    if (currentTab != kMetadataTab
        || !metadataTabAvailable()
        || m_extendedMetadata
        || m_extendedMetadataClient)
      return;
    const auto scope = m_settings.metadataScope();
    if (scope == Scope::Never) {
      m_extendedMetadata.emplace();
      return;
    }
    auto roles = propertyMetadataRoles(*m_model.m_metadataEntry);
    std::erase_if(roles, [](auto role) { return !columnNeedsExtraction(role); });
    m_extendedMetadataService = applicationMetadata(m_settings.metadataCacheMiB());
    m_extendedMetadataClient = m_extendedMetadataService->addClient();
    m_extendedMetadataService->submit(
        m_extendedMetadataClient,
        {{.location = m_model.m_metadataEntry->absPath.string(),
          .mime = m_model.m_metadataEntry->type,
          .roles = std::move(roles),
          .scope = scope,
          .persistent = !m_administratorTab && m_settings.metadataCache()}},
        [this](const Request&, Values values) {
          m_extendedMetadata = std::move(values);
          m_extendedMetadataDispatch.stop();
          m_extendedMetadataService->removeClient(m_extendedMetadataClient);
          m_extendedMetadataClient = 0;
          if (m_host.onMetadataTabFallback)
            m_host.onMetadataTabFallback(kMetadataTab);
        }
    );
    m_extendedMetadataDispatch.startRepeating(std::chrono::milliseconds(40), [this] {
      m_extendedMetadataService->dispatch();
    });
  }

  bool PropertiesSessionController::handleDeferClose(
      bool discard,
      bool /*editingName*/,
      bool& outDiscardRequested
  ) {
    if (m_continueAfterRename && m_refreshing) {
      m_continueAfterRename = false;
      m_model.m_permissionError = "Remaining changes cancelled; they remain staged.";
      m_model.m_applySummary.clear();
      if (m_host.updatePermissionControls)
        m_host.updatePermissionControls();
      return false;
    }
    // Permission changes can be cancelled through the persistent operation notification.
    if (m_applying) {
      if (!m_renaming || !m_operation)
        return false;
      m_continueAfterRename = false;
      m_operations.cancel(m_operation);
      m_model.m_permissionError =
          "Cancellation requested. Previously applied changes are not rolled back.";
      if (m_host.updatePermissionControls)
        m_host.updatePermissionControls();
      return false;
    }
    if ((m_model.permissionsPending()
         || m_model.m_nameDraft != m_model.m_path.filename().string()
         || (m_host.hasPendingAdditionalChanges && m_host.hasPendingAdditionalChanges()))
        && !discard) {
      outDiscardRequested = true;
      if (m_host.updateFooter)
        m_host.updateFooter();
      if (m_host.requestLayout)
        m_host.requestLayout();
      return false;
    }
    return true;
  }

  void PropertiesSessionController::cancelForClose(bool finishOperation) {
    m_administratorTab = {};
    m_continueAfterRename = false;
    if (const auto operation = std::exchange(m_operation, 0); operation && !finishOperation)
      m_operations.cancel(operation);
    ++m_generation;
  }
} // namespace filemanager

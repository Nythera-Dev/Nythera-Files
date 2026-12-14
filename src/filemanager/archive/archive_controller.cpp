#include "filemanager/archive/archive_controller.h"

#include "core/files/display_text.h"
#include "filemanager/archive/archive_backend.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/dialogs/compression_dialog_controller.h"
#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/integrations/file_launch_controller.h"
#include "filemanager/menus/file_menu_controller.h"
#include "filemanager/places/places_sidebar.h"
#include "filemanager/transfer/file_transfer_payload.h"
#include "ui/dialogs/file_dialog.h"
#include "wayland/native_data_transfer.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <array>
#include <utility>

namespace filemanager {

  ArchiveController::ArchiveController(
      FileOperationManager& operations,
      TabManager& tabs,
      NativeDataTransfer& transfer,
      WaylandConnection& wayland,
      FileManagerSettings& settings,
      PlacesSidebarController& places,
      FileMenuController& menus,
      FileLaunchController& launcher,
      ModalDialogHost& modalDialog,
      CompressionDialogController& compressionDialog,
      Callbacks callbacks
  )
      : m_operations(operations),
        m_tabs(tabs),
        m_transfer(transfer),
        m_wayland(wayland),
        m_settings(settings),
        m_places(places),
        m_menus(menus),
        m_launcher(launcher),
        m_modalDialog(modalDialog),
        m_compressionDialog(compressionDialog),
        m_callbacks(std::move(callbacks)) {}

  void ArchiveController::shutdown() noexcept {
    m_shutdown = true;
    ++m_copyGeneration;
  }

  bool canRouteArchive(const BrowserTab& tab, const FileEntry& entry, bool afterNativeFailure) {
    const auto& session = tab.session;
    const bool externalAccess = session.browsingArchive()
        ? afterNativeFailure && session.path() == entry.absPath
        : tab.capabilities().canRunExternalTools;
    return externalAccess
        && !entry.isDir
        && !entry.isSymlink
        && entry.absPath.is_absolute()
        && !entry.type.starts_with("inode/")
        && !session.browsingTrash()
        && !tab.administratorBrowsing
        && !tab.hasActiveAdminSession();
  }

  bool canBrowseArchive(const BrowserTab& tab, const FileEntry& entry) {
#ifdef NYTHERA_FILES_ARCHIVES
    if (!canRouteArchive(tab, entry))
      return false;
    const auto format = archive_backend::formatFromName(entry.name);
    return format && std::ranges::any_of(archive_backend::capabilities(), [&](const auto& cap) {
             return cap.extract && cap.format == *format;
           });
#else
    (void)tab;
    (void)entry;
    return false;
#endif
  }

  ArchiveSelection archiveSelection(const BrowserTab& tab, const std::vector<std::string>& paths) {
    ArchiveSelection result;
#ifdef NYTHERA_FILES_ARCHIVES
    const auto& session = tab.session;
    if (session.browsingArchive()
        || paths.empty()
        || tab.administratorBrowsing
        || tab.hasActiveAdminSession()
        || session.browsingTrash()
        || session.loading()
        || !session.path().is_absolute())
      return result;
    const auto available = archive_backend::capabilities();
    bool extraction = true;
    for (const auto& path : paths) {
      if (!std::filesystem::path(path).is_absolute())
        return {};
      const auto found =
          std::ranges::find(session.entries(), std::filesystem::path(path), &FileEntry::absPath);
      if (found == session.entries().end()
          || found->isSymlink
          || (!found->isDir && found->type.starts_with("inode/")))
        return {};
      const auto name = found->absPath.filename().native();
      const auto format = archive_backend::formatFromName(name);
      const auto capability = format
          ? std::ranges::find(available, *format, &archive_backend::Capability::format)
          : available.end();
      extraction &= !found->isDir && capability != available.end() && capability->extract;
      if (paths.size() == 1) {
        result.baseName = found->isDir ? name : archive_backend::archiveStem(name);
        result.canGzip = !found->isDir;
      }
    }
    if (paths.size() > 1)
      result.baseName = "Archive";
    for (const auto& capability : available) {
      if (!capability.create)
        continue;
      result.canCompress |= capability.format != archive_backend::Format::Gzip || result.canGzip;
      result.canZip |= capability.format == archive_backend::Format::Zip;
      result.canTarGzip |= capability.format == archive_backend::Format::TarGzip;
    }
    result.canExtract = extraction;
    result.canWriteHere = session.currentDirectoryWritable();
#else
    (void)tab;
    (void)paths;
#endif
    return result;
  }
  void ArchiveController::materialiseArchiveSelection(
      std::vector<std::string> members,
      std::function<void(const FileOperationManager::Operation&)> ready
  ) {
    const auto catalogue = m_tabs.activeTab().session.archiveCatalogue();
    if (!catalogue || members.empty())
      return;
    g_autoptr(GError) error = nullptr;
    g_autofree gchar* path = g_dir_make_tmp("nythera-archive-members-XXXXXX", &error);
    if (!path) {
      m_callbacks.onStatus(
          error ? error->message : "Could not create a temporary archive directory."
      );
      return;
    }
    const auto temporary = std::shared_ptr<const std::filesystem::path>(
        new std::filesystem::path(path),
        [](const std::filesystem::path* owned) {
          std::error_code cleanupError;
          std::filesystem::remove_all(*owned, cleanupError);
          delete owned;
        }
    );
    const std::weak_ptr<bool> alive = m_callbacks.alive;
    if (!m_operations.extractSelected(
            {catalogue, std::move(members)},
            temporary->native(),
            m_tabs.activeTab().session.archivePassword(),
            [this, alive, temporary, ready = std::move(ready)](const auto& operation) {
              const auto life = alive.lock();
              if (!life
                  || !*life
                  || m_shutdown
                  || !operation.succeeded
                  || operation.completedEntries.empty())
                return;
              m_temporary.push_back(temporary);
              ready(operation);
            }
        ))
      m_callbacks.onStatus("Could not start extracting the archive selection.");
  }

  void
  ArchiveController::openArchiveMember(const std::filesystem::path& member, bool withApplication) {
    const auto catalogue = m_tabs.activeTab().session.archiveCatalogue();
    if (!catalogue)
      return;
    const auto found = catalogue->entries.find(member.native());
    if (found == catalogue->entries.end())
      return;
    using filemanager::archive_backend::EntryKind;
    if (found->second.kind == EntryKind::Directory || found->second.kind == EntryKind::Symlink)
      return;
    const auto tabId = m_tabs.activeTab().id;
    const auto navigation = m_tabs.activeTab().session.navigationGeneration();
    materialiseArchiveSelection(
        {member.native()},
        [this, tabId, navigation, withApplication](const auto& operation) {
          const auto* tab = m_tabs.findTab(tabId);
          if (!tab || tab->session.navigationGeneration() != navigation)
            return;
          const auto& path = operation.completedEntries.front().path;
          if (withApplication) {
            if (tabId == m_tabs.activeTabId()) {
              m_menus.setContextMenuTarget(path);
              m_launcher.openApplicationChooser(path);
            }
          } else {
            g_autoptr(GFile) file = g_file_new_for_path(path.c_str());
            m_launcher.launchFileUri(tabId, file);
          }
        }
    );
  }

  void ArchiveController::copyArchiveMembers() {
    const auto request = ++m_copyGeneration;
    const auto generation = m_transfer.selectionGeneration();
    const auto serial = m_wayland.lastInputSerial();
    materialiseArchiveSelection(
        m_callbacks.selectedPaths(),
        [this, request, generation, serial](const auto& operation) {
          if (request != m_copyGeneration || generation != m_transfer.selectionGeneration())
            return;
          std::vector<std::string> paths;
          paths.reserve(operation.completedEntries.size());
          for (const auto& entry : operation.completedEntries)
            paths.push_back(entry.path);
          try {
            if (!m_transfer.setSelection(filemanager::encodeFileTransfer(paths, false), serial))
              m_callbacks.onStatus("Could not publish the archive selection to the clipboard.");
          } catch (const std::exception& error) {
            m_callbacks.onStatus(error.what());
          }
        }
    );
  }

  void ArchiveController::extractArchiveMembersTo() {
    auto catalogue = m_tabs.activeTab().session.archiveCatalogue();
    auto members = m_callbacks.selectedPaths();
    if (!catalogue || members.empty())
      return;
    const std::weak_ptr<bool> alive = m_callbacks.alive;
    const auto tabId = m_tabs.activeTab().id;
    const auto navigation = m_tabs.activeTab().session.navigationGeneration();
    const auto startDirectory = catalogue->source.parent_path();
    if (!FileDialog::open(
            {.mode = FileDialogMode::SelectFolder,
             .startDirectory = startDirectory,
             .title = "Extract Selected…"},
            [this,
             alive,
             tabId,
             navigation,
             selection =
                 filemanager::archive_backend::Selection{std::move(catalogue), std::move(members)}](
                auto destination
            ) mutable {
              const auto life = alive.lock();
              if (!life || !*life || !destination)
                return;
              const auto* tab = m_tabs.findTab(tabId);
              if (!tab || tab->session.navigationGeneration() != navigation)
                return;
              if (!m_operations.extractSelected(
                      std::move(selection),
                      destination->native(),
                      tab->session.archivePassword()
                  ))
                m_callbacks.onStatus("Could not start extracting the archive selection.");
            }
        ))
      m_callbacks.onStatus("Could not open the destination picker.");
  }

  void ArchiveController::showArchiveMemberProperties(const std::filesystem::path& member) {
    const auto catalogue = m_tabs.activeTab().session.archiveCatalogue();
    if (!catalogue)
      return;
    const auto found = catalogue->entries.find(member.native());
    if (found == catalogue->entries.end())
      return;
    using filemanager::archive_backend::EntryKind;
    const auto& entry = found->second;
    const char* type = entry.kind == EntryKind::Directory ? "Folder"
        : entry.kind == EntryKind::Symlink                ? "Symbolic link"
        : entry.kind == EntryKind::Hardlink               ? "Hard link"
                                                          : "File";
    std::string summary = "Type: ";
    summary += type;
    if (entry.size)
      summary += "\nSize: " + std::to_string(*entry.size) + " bytes";
    if (!entry.link.empty())
      summary += "\nTarget: " + filemanager::sanitizeFilenameForDisplay(entry.link);
    if (entry.modified) {
      g_autoptr(GDateTime) stamp = g_date_time_new_from_unix_local(*entry.modified);
      if (stamp) {
        g_autofree gchar* formatted = g_date_time_format(stamp, "%x %X");
        if (formatted)
          summary += "\nModified: " + std::string(formatted);
      }
    }
    m_modalDialog.showDialog(
        filemanager::sanitizeFilenameForDisplay(member.filename().native()),
        std::move(summary),
        {{"Close", 0}},
        {}
    );
  }

  bool ArchiveController::activateArchiveAction(int id) {
    if (m_shutdown)
      return false;
    using namespace filemanager::menu_id;
    if (id == kExtractSelected) {
      if (m_tabs.activeTab().session.browsingArchive())
        extractArchiveMembersTo();
      return true;
    }
    if (id == kOpenArchiveMemberWith) {
      if (m_tabs.activeTab().session.browsingArchive() && m_tabs.activeTab().selectedPath())
        openArchiveMember(*m_tabs.activeTab().selectedPath(), true);
      return true;
    }
    if (id < kArchiveCompress || id > kAvoidRedundantExtractionFolders)
      return false;
#ifdef NYTHERA_FILES_ARCHIVES
    using namespace filemanager::archive_backend;
    if (id == kAvoidRedundantExtractionFolders) {
      if (!m_settings.setAvoidRedundantExtractionFolders(
              !m_settings.avoidRedundantExtractionFolders()
          ))
        m_callbacks.onStatus("Could not save the extraction preference.");
      return true;
    }
    if (m_places.hasActiveDeviceOperations() || m_operations.replaying())
      return true;
    auto sources = m_callbacks.selectedPaths();
    const auto selection = filemanager::archiveSelection(m_tabs.activeTab(), sources);
    const auto directory = m_tabs.activeTab().session.path();
    if (id == kCompressTo && selection.canCompress) {
      m_compressionDialog.show(std::move(sources), selection.baseName, selection.canGzip);
    } else if (
        (id == kCompressTarGzip || id == kCompressZip)
        && selection.canCompress
        && selection.canWriteHere
    ) {
      if (id == kCompressZip ? !selection.canZip : !selection.canTarGzip)
        return true;
      const auto format = id == kCompressZip ? Format::Zip : Format::TarGzip;
      const auto output = directory / (selection.baseName + std::string(extension(format)));
      m_operations.compress(std::move(sources), output.native(), format, Level::Balanced);
    } else if (
        (id == kExtractHere || id == kExtractFolder)
        && selection.canExtract
        && selection.canWriteHere
    ) {
      const auto mode = id == kExtractHere               ? Extraction::Direct
          : m_settings.avoidRedundantExtractionFolders() ? Extraction::SmartFolder
                                                         : Extraction::Folder;
      for (auto& source : sources)
        m_operations.extract(std::move(source), directory.native(), mode);
    } else if (id == kExtractTo && selection.canExtract) {
      const std::weak_ptr<bool> alive = m_callbacks.alive;
      const auto tabId = m_tabs.activeTab().id;
      const auto navigation = m_tabs.activeTab().session.navigationGeneration();
      if (!FileDialog::open(
              {.mode = FileDialogMode::SelectFolder,
               .startDirectory = directory,
               .title = "Extract To…"},
              [this, alive, tabId, navigation, sources = std::move(sources)](
                  auto destination
              ) mutable {
                const auto life = alive.lock();
                if (!life || !*life || !m_callbacks.isWindowOpen() || !destination)
                  return;
                const auto* tab = m_tabs.findTab(tabId);
                if (!tab
                    || tab->session.navigationGeneration() != navigation
                    || tab->hasActiveAdminSession())
                  return;
                for (auto& source : sources)
                  m_operations.extract(std::move(source), destination->native());
              }
          ))
        m_callbacks.onStatus("Could not open the destination picker.");
    }
#endif
    return true;
  }

} // namespace filemanager

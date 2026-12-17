#include "filemanager/directory/directory_session.h"

#include "core/files/storage_identity.h"
#include "core/log.h"
#include "filemanager/directory/file_entry_info.h"
#include "filemanager/directory/file_sort.h"
#include "filemanager/directory/folder_size.h"
#include "filemanager/file_columns.h"
#include "filemanager/navigation/file_breadcrumbs.h"
#include "filemanager/wastebin/wastebin_fallback.h"
#include "filemanager/wastebin/wastebin_operations.h"
#include "ui/dialogs/file_icon.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <gio/gunixmounts.h>
#include <mutex>
#include <ranges>
#include <utility>

namespace filemanager {
  struct DirectorySession::ArchiveCredentials {
    std::mutex mutex;
    std::string value;
    ~ArchiveCredentials() { explicit_bzero(value.data(), value.size()); }
  };

  namespace {

    constexpr Logger kLog("files-nav");

    FileEntry makeFileEntryFromAdminRecord(
        const AdminDirEntryRecord& rec,
        const std::filesystem::path& dirPath
    ) {
      FileEntry entry;
      entry.name = rec.name;
      entry.absPath = dirPath / rec.name;
      entry.isDir = rec.isDir;
      entry.size = rec.size;
      if (!rec.contentType.empty()) {
        entry.type = rec.contentType;
      } else if (rec.isDir) {
        entry.type = "inode/directory";
      } else if (gchar* guessed = g_content_type_guess(rec.name.c_str(), nullptr, 0, nullptr)) {
        entry.type = guessed;
        g_free(guessed);
      }
      entry.mtime = std::filesystem::file_time_type::clock::from_sys(
          std::chrono::system_clock::from_time_t(static_cast<std::time_t>(rec.mtimeSec))
      );
      entry.hasCreated = rec.hasCreated;
      entry.created = rec.hasCreated ? rec.createdSec : 0;
      entry.hasAccessed = rec.hasAccessed;
      entry.accessed = rec.hasAccessed ? rec.accessedSec : 0;
      entry.isSymlink = rec.isSymlink;
      if (rec.hasIdentity) {
        entry.device = rec.device;
        entry.inode = rec.inode;
        entry.hasIdentity = true;
      }
      return entry;
    }

    bool sameEntry(const FileEntry& lhs, const FileEntry& rhs) {
      return lhs.name == rhs.name
          && lhs.absPath == rhs.absPath
          && lhs.isDir == rhs.isDir
          && lhs.size == rhs.size
          && lhs.mtime == rhs.mtime
          && lhs.created == rhs.created
          && lhs.accessed == rhs.accessed
          && lhs.hasCreated == rhs.hasCreated
          && lhs.hasAccessed == rhs.hasAccessed
          && lhs.device == rhs.device
          && lhs.inode == rhs.inode
          && lhs.hasIdentity == rhs.hasIdentity
          && lhs.isSymlink == rhs.isSymlink
          && lhs.type == rhs.type;
    }

    struct MonitoredFileQuery {
      DirectorySession* session;
      std::weak_ptr<bool> alive;
      std::uint64_t generation;
      std::filesystem::path path;
      std::filesystem::path replacedPath;
      bool useFastContentType = false;
    };

    constexpr const char* kEnumerateAttributes =
        "standard::name,standard::display-name,standard::type,standard::size,standard::content-"
        "type,standard::is-symlink,"
        "time::modified,time::created,time::access,trash::orig-path,unix::device,unix::inode";

    constexpr const char* kFastEnumerateAttributes =
        "standard::name,standard::display-name,standard::type,standard::size,standard::fast-"
        "content-type,standard::is-symlink,"
        "time::modified,time::created,time::access,trash::orig-path,unix::device,unix::inode";

    constexpr const char* kMonitorAttributes =
        "standard::name,standard::type,standard::size,standard::content-type,standard::is-symlink,"
        "time::modified,time::created,time::access,unix::device,unix::inode";

    constexpr const char* kFastMonitorAttributes =
        "standard::name,standard::type,standard::size,standard::fast-content-type,standard::is-"
        "symlink,"
        "time::modified,time::created,time::access,unix::device,unix::inode";

  } // namespace

  bool isRemoteDirectoryPath(const std::filesystem::path& path) {
    if (path.empty())
      return false;
#if GLIB_CHECK_VERSION(2, 84, 0)
    const auto freeMount = g_unix_mount_entry_free;
    const auto mountType = g_unix_mount_entry_get_fs_type;
    std::unique_ptr<GUnixMountEntry, decltype(freeMount)> mount(
        g_unix_mount_entry_for(path.c_str(), nullptr),
        freeMount
    );
#else
    const auto freeMount = g_unix_mount_free;
    const auto mountType = g_unix_mount_get_fs_type;
    std::unique_ptr<GUnixMountEntry, decltype(freeMount)> mount(
        g_unix_mount_for(path.c_str(), nullptr),
        freeMount
    );
#endif
    if (!mount)
      return false;
    const char* fsType = mountType(mount.get());
    return fsType != nullptr && nythera::files::isRemoteFilesystemType(fsType);
  }

  DirectorySession::DirectorySession(std::filesystem::path initialPath, Callbacks callbacks)
      : m_callbacks(std::move(callbacks)),
        m_path(
            initialPath == "trash:"         ? std::filesystem::path("trash:/")
                : initialPath == "recent:"  ? std::filesystem::path("recent:/")
                : initialPath == "network:" ? std::filesystem::path("network:/")
                                            : std::move(initialPath)
        ),
        m_browsingTrash(m_path == "trash:" || m_path.string().starts_with("trash:/")),
        m_browsingRecent(isRecentTabPath(m_path)),
        m_browsingNetwork(isNetworkTabPath(m_path)),
        m_browsingSmbServer(!smbServerHost(m_path.native()).empty()) {}

  DirectorySession::~DirectorySession() { shutdown(); }

  void DirectorySession::shutdown() {
    if (m_alive)
      *m_alive = false;
    m_search.cancel();
    clearFolderCounts();
    cancelDirectoryWritableQuery();
    cancelEnumeration();
    closeMonitor();
  }

  void DirectorySession::navigate(
      const std::filesystem::path& requestedPath,
      bool recordHistory,
      std::string_view revealName
  ) {
    navigateLocation(BrowserLocation{requestedPath}, recordHistory, revealName);
  }

  void DirectorySession::navigateLocation(
      BrowserLocation target,
      bool recordHistory,
      std::string_view revealName,
      std::function<bool()> onUnsupportedArchive,
      std::span<const std::filesystem::path> revealItems
  ) {
    if (m_active && m_callbacks.onCancelFileGesture)
      m_callbacks.onCancelFileGesture();
    const auto& requestedPath = target.path;
    std::error_code ec;
    const bool trash = !target.archiveDirectory
        && (requestedPath == "trash:" || requestedPath.string().starts_with("trash:/"));
    const bool recent = !target.archiveDirectory && isRecentTabPath(requestedPath);
    const bool network = !target.archiveDirectory && isNetworkTabPath(requestedPath);
    const bool smbServer =
        !target.archiveDirectory && !smbServerHost(requestedPath.native()).empty();
    if ((trash || recent || network || smbServer || target.archiveDirectory)
        && isPrivilegedBackendActive())
      return;
    auto path = smbServer ? requestedPath
        : (trash || recent || network)
        ? requestedPath.lexically_normal()
        : std::filesystem::absolute(requestedPath, ec).lexically_normal();
    if (ec)
      path = requestedPath.lexically_normal();
    if (trash && !path.string().starts_with("trash:/"))
      path = "trash:/";
    if (recent)
      path = "recent:/";
    if (network)
      path = "network:/";
    const bool pathChanged = path != m_path || m_archiveDirectory != target.archiveDirectory;
    m_archiveFallback.reset();
    if (target.archiveDirectory && pathChanged && onUnsupportedArchive)
      m_archiveFallback = ArchiveFallback{
          location(),
          recordHistory ? m_forwardHistory : std::vector<BrowserLocation>{},
          recordHistory,
          std::move(onUnsupportedArchive)
      };
    if (m_callbacks.onBeforeNavigate)
      m_callbacks.onBeforeNavigate(path, pathChanged);
    closeSearch();
    if (recordHistory && pathChanged) {
      m_backHistory.push_back(location());
      m_forwardHistory.clear();
    }
    if (pathChanged) {
      m_listingAfterAdministratorDisabled = false;
      ++m_navigationGeneration;
      m_chooseFirstAfterLoad = true;
      m_entries.clear();
      if (m_callbacks.onBeforePathChange)
        m_callbacks.onBeforePathChange(path);
    }
    if (path != m_path || !target.archiveDirectory || !m_archiveDirectory) {
      m_archiveCatalogue.reset();
      m_archiveCredentials.reset();
    }
    m_archiveDirectory = std::move(target.archiveDirectory);
    m_path = std::move(path);
    m_revealedHiddenNames.clear();
    m_browsingTrash = trash;
    m_browsingRecent = recent;
    m_browsingNetwork = network;
    m_browsingSmbServer = smbServer;
    m_trashUris.clear();
    m_trashOriginalPaths.clear();
    if (m_callbacks.onAfterNavigatePathSet)
      m_callbacks.onAfterNavigatePathSet(m_path, pathChanged);
    if (revealName.starts_with('.'))
      m_revealedHiddenNames.emplace(revealName);
    for (const auto& item : revealItems) {
      auto name = item.filename().native();
      if (name.starts_with('.'))
        m_revealedHiddenNames.insert(std::move(name));
    }
    enumerate(m_path);
  }

  std::function<std::optional<std::string>(bool, GCancellable*)>
  DirectorySession::archivePassword() const {
    if (!m_archiveCredentials || !m_callbacks.archivePassword)
      return {};
    return
        [credentials = m_archiveCredentials,
         prompt = m_callbacks.archivePassword,
         source =
             m_path.native()](bool retry, GCancellable* cancellable) -> std::optional<std::string> {
          {
            std::scoped_lock lock(credentials->mutex);
            if (!retry && !credentials->value.empty())
              return credentials->value;
            explicit_bzero(credentials->value.data(), credentials->value.size());
            credentials->value.clear();
          }
          auto answer = prompt(source, retry, cancellable);
          if (answer) {
            std::scoped_lock lock(credentials->mutex);
            explicit_bzero(credentials->value.data(), credentials->value.size());
            credentials->value = *answer;
          }
          return answer;
        };
  }

  void DirectorySession::showArchiveEntries() {
    m_entries.clear();
    const auto prefix = m_archiveDirectory->empty() ? std::string{} : *m_archiveDirectory + "/";
    for (auto member = m_archiveCatalogue->entries.lower_bound(prefix);
         member != m_archiveCatalogue->entries.end() && member->first.starts_with(prefix);
         ++member) {
      const auto name = std::string_view(member->first).substr(prefix.size());
      if (name.contains('/') || hideEntry(name))
        continue;
      const auto& meta = member->second;
      FileEntry entry;
      entry.name = name;
      // Relative catalogue keys are used by the view; they are never filesystem operand paths.
      entry.absPath = member->first;
      entry.isDir = meta.kind == archive_backend::EntryKind::Directory;
      entry.isSymlink = meta.kind == archive_backend::EntryKind::Symlink;
      entry.size = meta.size.value_or(0);
      if (meta.modified)
        entry.mtime = std::filesystem::file_time_type::clock::from_sys(
            std::chrono::sys_seconds(std::chrono::seconds(*meta.modified))
        );
      g_autofree gchar* type =
          entry.isDir ? nullptr : g_content_type_guess(entry.name.c_str(), nullptr, 0, nullptr);
      entry.type = entry.isDir ? "inode/directory"
          : entry.isSymlink    ? "inode/symlink"
          : type               ? type
                               : "";
      m_entries.push_back(std::move(entry));
    }
    sortFileEntries(m_entries);
    m_loading = false;
    kLog.debug("Enumerated archive '{}' ({} entries)", m_path.string(), m_entries.size());
    const bool chooseFirst = std::exchange(m_chooseFirstAfterLoad, false);
    if (m_callbacks.onEnumerateCompletedStatus)
      m_callbacks.onEnumerateCompletedStatus(m_entries.empty());
    if (m_callbacks.onEntriesLoaded)
      m_callbacks.onEntriesLoaded(chooseFirst);
    if (m_callbacks.onAfterEntriesLoaded)
      m_callbacks.onAfterEntriesLoaded();
  }

  void DirectorySession::enumerateArchive() {
#ifdef NYTHERA_FILES_ARCHIVES
    if (m_archiveCatalogue) {
      showArchiveEntries();
      return;
    }
    if (!m_archiveCredentials)
      m_archiveCredentials = std::make_shared<ArchiveCredentials>();
    struct Request {
      DirectorySession* session;
      std::weak_ptr<bool> alive;
      std::uint64_t generation;
      std::filesystem::path source;
      std::function<std::optional<std::string>(bool, GCancellable*)> password;
    };
    auto* request = new Request{this, m_alive, m_enumerationGeneration, m_path, archivePassword()};
    g_autoptr(GTask) task = g_task_new(
        nullptr,
        m_enumerationCancellable,
        [](GObject*, GAsyncResult* result, gpointer) {
          const auto& job = *static_cast<const Request*>(g_task_get_task_data(G_TASK(result)));
          g_autoptr(GError) error = nullptr;
          auto catalogue = std::unique_ptr<std::shared_ptr<const archive_backend::Catalogue>>(
              static_cast<std::shared_ptr<const archive_backend::Catalogue>*>(
                  g_task_propagate_pointer(G_TASK(result), &error)
              )
          );
          const auto alive = job.alive.lock();
          if (!alive || !*alive || job.session->m_enumerationGeneration != job.generation)
            return;
          auto& session = *job.session;
          session.m_loading = false;
          auto fallback = std::exchange(session.m_archiveFallback, std::nullopt);
          if (!catalogue) {
            if (fallback
                && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED)
                && fallback->openExternally()) {
              if (fallback->recordedHistory) {
                session.m_backHistory.pop_back();
                session.m_forwardHistory = std::move(fallback->forwardHistory);
              }
              session.navigateLocation(std::move(fallback->origin), false);
              return;
            }
            const std::string detail = error ? error->message : "Could not read this archive.";
            kLog.warn("Failed to enumerate archive '{}': {}", session.m_path.string(), detail);
            if (session.m_callbacks.onEnumerateFailed)
              session.m_callbacks.onEnumerateFailed(detail);
            return;
          }
          session.m_archiveCatalogue = std::move(*catalogue);
          session.showArchiveEntries();
        },
        nullptr
    );
    g_task_set_task_data(task, request, [](gpointer data) { delete static_cast<Request*>(data); });
    g_task_run_in_thread(
        task,
        [](GTask* worker, gpointer, gpointer data, GCancellable* cancellable) {
          const auto& job = *static_cast<const Request*>(data);
          try {
            archive_backend::Callbacks callbacks;
            if (job.password)
              callbacks.password = [&](bool retry) { return job.password(retry, cancellable); };
            auto catalogue = archive_backend::inspect(job.source, cancellable, callbacks);
            g_task_return_pointer(
                worker,
                new std::shared_ptr(std::move(catalogue)),
                [](gpointer result) {
                  delete static_cast<std::shared_ptr<const archive_backend::Catalogue>*>(result);
                }
            );
          } catch (const archive_backend::UnsupportedArchive& error) {
            g_task_return_new_error(
                worker,
                G_IO_ERROR,
                G_IO_ERROR_NOT_SUPPORTED,
                "%s",
                error.what()
            );
          } catch (const std::exception& error) {
            g_task_return_new_error(worker, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", error.what());
          }
        }
    );
#else
    m_loading = false;
#endif
  }

  void DirectorySession::navigateTrash() { navigate(std::filesystem::path("trash:/")); }

  void DirectorySession::navigateRecent() { navigate(std::filesystem::path("recent:/")); }

  void DirectorySession::navigateNetwork() { navigate(std::filesystem::path("network:/")); }

  void DirectorySession::setActive(bool active) {
    if (m_active == active)
      return;
    m_active = active;
    if (!m_active) {
      if (m_folderCountCancellable != nullptr) {
        g_cancellable_cancel(m_folderCountCancellable);
        g_clear_object(&m_folderCountCancellable);
      }
      if (m_activePrivilegedFolderCountRequestId != kInvalidAdminRequestId
          && m_privilegedBackend.cancelRequest) {
        m_privilegedBackend.cancelRequest(
            std::exchange(m_activePrivilegedFolderCountRequestId, kInvalidAdminRequestId)
        );
      }
      m_visibleSearchFolders.clear();
      m_runningFolderCountPath.clear();
      m_pendingFolderCounts.clear();
      m_folderCountRunning = false;
      std::erase_if(m_folderCounts, [](const auto& item) {
        return !item.second.items.has_value();
      });
    }
  }

  void DirectorySession::setHistory(
      std::vector<BrowserLocation> back,
      std::vector<BrowserLocation> forward
  ) {
    m_backHistory = std::move(back);
    m_forwardHistory = std::move(forward);
  }

  std::optional<std::uint64_t> DirectorySession::folderItemCount(const FileEntry& entry) {
    if (browsingArchive()
        || m_browsingSmbServer
        || !m_active
        || !entry.isDir
        || !(m_callbacks.isSizeColumnVisible && m_callbacks.isSizeColumnVisible()))
      return std::nullopt;
    const auto path = entry.absPath.string();
    if (const auto found = m_folderCounts.find(path); found != m_folderCounts.end())
      return found->second.items;
    if (!m_search.active() && !m_loading) {
      enqueueFolderCount(path);
      startNextFolderCount();
    }
    return std::nullopt;
  }

  std::optional<std::uint64_t>
  DirectorySession::cachedFolderItemCount(const FileEntry& entry) const {
    const auto found = m_folderCounts.find(entry.absPath.native());
    return found == m_folderCounts.end() ? std::nullopt : found->second.items;
  }

  void DirectorySession::enqueueFolderCount(const std::string& path) {
    if (m_folderCounts.contains(path))
      return;
    const auto id = ++m_nextFolderCountId;
    m_folderCounts.emplace(path, FolderCount{id, std::nullopt});
    m_pendingFolderCounts.emplace_back(path, id);
  }

  void DirectorySession::updateVisibleSearchFolders(
      std::unordered_map<std::string, std::size_t> visible
  ) {
    if (!m_active || !m_search.active() || m_visibleSearchFolders == visible)
      return;
    for (const auto& [path, index] : m_visibleSearchFolders) {
      if (!visible.contains(path)) {
        if (auto found = m_folderCounts.find(path);
            found != m_folderCounts.end() && !found->second.items)
          m_folderCounts.erase(found);
        if (m_folderCountCancellable && path == m_runningFolderCountPath)
          g_cancellable_cancel(m_folderCountCancellable);
      }
    }
    m_visibleSearchFolders = std::move(visible);
    std::erase_if(m_pendingFolderCounts, [this](const auto& pending) {
      return !m_visibleSearchFolders.contains(pending.first);
    });
    for (const auto& [path, index] : m_visibleSearchFolders)
      enqueueFolderCount(path);
    startNextFolderCount();
  }

  void DirectorySession::startNextFolderCount() {
    if (!m_active || m_folderCountRunning)
      return;
    // Only one worker per window. Recent rows take priority after a scroll.
    while (!m_pendingFolderCounts.empty()) {
      auto [path, id] = std::move(m_pendingFolderCounts.back());
      m_pendingFolderCounts.pop_back();
      const auto cached = m_folderCounts.find(path);
      if (cached == m_folderCounts.end() || cached->second.id != id)
        continue;

      if (!m_userMount && isPrivilegedBackendActive() && m_privilegedBackend.countFolderItems) {
        m_folderCountRunning = true;
        const std::filesystem::path targetPath(path);
        std::weak_ptr<bool> weakAlive = m_alive;
        m_activePrivilegedFolderCountRequestId = m_privilegedBackend.countFolderItems(
            targetPath,
            [this, weakAlive, targetPath, id](std::optional<std::uint64_t> count) {
              const auto locked = weakAlive.lock();
              if (!locked || !*locked)
                return;
              m_activePrivilegedFolderCountRequestId = kInvalidAdminRequestId;
              if (!m_active) {
                m_folderCountRunning = false;
                std::erase_if(m_folderCounts, [](const auto& item) {
                  return !item.second.items.has_value();
                });
                return;
              }
              m_folderCountRunning = false;
              const auto found = m_folderCounts.find(targetPath.string());
              if (count && found != m_folderCounts.end() && found->second.id == id) {
                found->second.items = count;
                const auto row = std::ranges::find(m_entries, targetPath, &FileEntry::absPath);
                if (row != m_entries.end() && m_callbacks.onEntryChangedAt)
                  m_callbacks.onEntryChangedAt(static_cast<std::size_t>(row - m_entries.begin()));
              }
              startNextFolderCount();
            }
        );
        if (m_activePrivilegedFolderCountRequestId == kInvalidAdminRequestId) {
          m_folderCountRunning = false;
          continue;
        }
        return;
      }

      g_autoptr(GFile) directory = nullptr;
      if (m_browsingTrash) {
        const auto uri = m_trashUris.find(path);
        if (uri == m_trashUris.end())
          continue;
        directory = g_file_new_for_uri(uri->second.c_str());
      } else {
        directory = g_file_new_for_path(path.c_str());
      }

      struct Request {
        DirectorySession* session;
        std::weak_ptr<bool> alive;
        std::filesystem::path path;
        std::uint64_t id;
      };
      m_folderCountRunning = true;
      m_folderCountCancellable = g_cancellable_new();
      m_runningFolderCountPath = path;
      GTask* task = g_task_new(
          directory,
          m_folderCountCancellable,
          [](GObject*, GAsyncResult* result, gpointer) {
            auto* completed = G_TASK(result);
            const auto* request = static_cast<const Request*>(g_task_get_task_data(completed));
            const std::unique_ptr<std::uint64_t> count(
                static_cast<std::uint64_t*>(g_task_propagate_pointer(completed, nullptr))
            );
            const auto alive = request->alive.lock();
            if (!alive || !*alive)
              return;
            auto* self = request->session;
            GCancellable* taskCancellable = g_task_get_cancellable(completed);
            if (taskCancellable != self->m_folderCountCancellable)
              return;
            g_clear_object(&self->m_folderCountCancellable);
            self->m_folderCountRunning = false;
            self->m_runningFolderCountPath.clear();
            const auto found = self->m_folderCounts.find(request->path.string());
            if (count && found != self->m_folderCounts.end() && found->second.id == request->id) {
              found->second.items = *count;
              if (self->m_callbacks.onEntryChangedAt) {
                if (self->m_search.active()) {
                  const auto visible = self->m_visibleSearchFolders.find(found->first);
                  const auto& entries = self->entries();
                  if (visible != self->m_visibleSearchFolders.end()
                      && visible->second < entries.size()
                      && entries[visible->second].absPath == request->path)
                    self->m_callbacks.onEntryChangedAt(visible->second);
                } else {
                  const auto row =
                      std::ranges::find(self->m_entries, request->path, &FileEntry::absPath);
                  if (row != self->m_entries.end())
                    self->m_callbacks.onEntryChangedAt(
                        static_cast<std::size_t>(row - self->m_entries.begin())
                    );
                }
              }
            }
            self->startNextFolderCount();
          },
          nullptr
      );
      if (m_search.active())
        g_task_set_priority(task, G_PRIORITY_LOW);
      g_task_set_task_data(
          task,
          new Request{this, m_alive, std::filesystem::path(std::move(path)), id},
          [](gpointer data) { delete static_cast<Request*>(data); }
      );
      g_task_run_in_thread(
          task,
          [](GTask* worker, gpointer source, gpointer, GCancellable* cancellable) {
            const auto count = filemanager::countImmediateFolderItems(G_FILE(source), cancellable);
            g_task_return_pointer(
                worker,
                count ? new std::uint64_t(*count) : nullptr,
                [](gpointer data) { delete static_cast<std::uint64_t*>(data); }
            );
          }
      );
      g_object_unref(task);
      return;
    }
  }

  void DirectorySession::clearFolderCounts() {
    if (m_folderCountCancellable) {
      g_cancellable_cancel(m_folderCountCancellable);
      g_clear_object(&m_folderCountCancellable);
    }
    if (m_activePrivilegedFolderCountRequestId != kInvalidAdminRequestId
        && m_privilegedBackend.cancelRequest) {
      m_privilegedBackend.cancelRequest(
          std::exchange(m_activePrivilegedFolderCountRequestId, kInvalidAdminRequestId)
      );
    }
    m_folderCountRunning = false;
    m_visibleSearchFolders.clear();
    m_runningFolderCountPath.clear();
    m_pendingFolderCounts.clear();
    m_folderCounts.clear();
  }

  void DirectorySession::cancelEnumeration() {
    m_privilegedListingId = kInvalidAdminRequestId;
    if (m_enumerationCancellable != nullptr) {
      g_cancellable_cancel(m_enumerationCancellable);
      g_clear_object(&m_enumerationCancellable);
    }
    if (m_activePrivilegedEnumRequestId != kInvalidAdminRequestId
        && m_privilegedBackend.cancelRequest) {
      m_privilegedBackend.cancelRequest(
          std::exchange(m_activePrivilegedEnumRequestId, kInvalidAdminRequestId)
      );
    }
  }

  void DirectorySession::discardPrivilegedListing(bool administratorModeDisabled) {
    m_listingAfterAdministratorDisabled = administratorModeDisabled;
    cancelEnumeration();
    ++m_enumerationGeneration;
    clearFolderCounts();
    cancelDirectoryWritableQuery();
    m_entries.clear();
    m_loadingEntries.clear();
    m_loading = true;
  }

  void DirectorySession::configureSearchBackend(std::string executable, SearchMode defaultMode) {
    const bool backendChanged = m_fzfExecutable != executable;
    m_fzfExecutable = std::move(executable);
    m_defaultSearchMode = defaultMode;
    if (!m_search.active())
      m_selectedSearchMode = defaultMode;
    else if (backendChanged)
      setSearchQuery(m_search.query());
  }

  void DirectorySession::setSearchMode(SearchMode mode) {
    m_selectedSearchMode = mode;
    if (m_search.active() && !manualSearchMode(m_search.query()))
      setSearchQuery(m_search.query());
  }

  SearchMode DirectorySession::searchMode() const {
    return manualSearchMode(m_search.query()).value_or(m_selectedSearchMode);
  }

  void DirectorySession::configureSearchScope(
      SearchSelection selection,
      std::optional<CustomSearch> profile,
      SearchLocations excluded,
      SearchOptions standard,
      GlobalSearchPolicy globalPolicy
  ) {
    const bool changed = selection != m_searchSelection
        || profile != m_searchProfile
        || excluded != m_globalSearchExclusions
        || globalPolicy != m_globalSearchPolicy
        || (!profile && standard != m_standardSearchOptions);
    m_standardSearchOptions = standard;
    m_globalSearchPolicy = globalPolicy;
    if (!changed)
      return;
    m_searchSelection = std::move(selection);
    m_searchProfile = std::move(profile);
    m_globalSearchExclusions = std::move(excluded);
    if (m_search.active())
      setSearchQuery(m_search.query());
  }

  void DirectorySession::setSearchQuery(std::string query) {
    if (!m_searchOpen || !canSearch())
      return;
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    auto filters = resolveSearchFilters(m_searchFilters, now);
    const auto manual = m_fzfExecutable.empty() ? std::nullopt : manualSearchMode(query);
    const FzfSearch backend{
        m_fzfExecutable,
        manual.value_or(m_selectedSearchMode),
        manual.has_value()
    };
    clearFolderCounts();
    const auto options = searchOptions();
    clearColumnMetadata();
    m_search.edit(
        m_path,
        std::move(query),
        options.showHidden,
        fileOrder(true),
        [this](bool complete) {
          if (complete) {
            if (m_callbacks.onEntriesLoaded)
              m_callbacks.onEntriesLoaded(false);
            if (m_callbacks.onAfterEntriesLoaded)
              m_callbacks.onAfterEntriesLoaded();
          } else if (m_callbacks.onEntriesChanged) {
            m_callbacks.onEntriesChanged();
          }
        },
        [this] {
          if (m_callbacks.isRenaming && m_callbacks.isRenaming())
            return false;
          if (m_active && m_callbacks.onReorderSearchResults)
            m_callbacks.onReorderSearchResults();
          return true;
        },
        backend,
        [current = m_path,
         selection = m_searchSelection,
         profile = m_searchProfile,
         excluded = m_globalSearchExclusions,
         options,
         globalPolicy = m_globalSearchPolicy] {
          return resolveSearchScope(
              selection,
              current,
              g_get_home_dir(),
              profile ? &*profile : nullptr,
              excluded,
              discoverSearchMounts(),
              options.followSymlinks,
              globalPolicy
          );
        },
        std::move(filters)
    );
    if (m_callbacks.onEntriesChanged)
      m_callbacks.onEntriesChanged();
  }

  void DirectorySession::closeSearch() {
    if (!m_searchOpen)
      return;
    const bool wasActive = m_search.active();
    m_searchOpen = false;
    m_searchFilters = {};
    m_searchFiltersExpanded = false;
    m_searchSelection = {};
    m_searchProfile.reset();
    m_selectedSearchMode = m_defaultSearchMode;
    m_search.cancel();
    if (wasActive)
      clearFolderCounts();
    if (m_callbacks.onEntriesChanged)
      m_callbacks.onEntriesChanged();
  }

  void DirectorySession::refreshPreservingSelection(bool refreshSearch) {
    m_chooseFirstAfterLoad = false;
    enumerate(m_path, refreshSearch);
  }

  void DirectorySession::reloadArchive() {
    m_archiveCatalogue.reset();
    m_archiveCredentials.reset();
    refreshPreservingSelection();
  }

  void DirectorySession::enumerate(const std::filesystem::path& path, bool refreshSearch) {
    if (m_active)
      FileIcon::invalidateDirectoryMetadata();
    if (m_active && m_callbacks.onCancelFileGesture)
      m_callbacks.onCancelFileGesture();
    if (m_callbacks.isRenaming && m_callbacks.isRenaming()) {
      if (m_callbacks.onDeferRefreshDuringRename)
        m_callbacks.onDeferRefreshDuringRename();
      return;
    }
    if (!canSearch() || path != m_path)
      closeSearch();
    else if (
        refreshSearch
        && m_search.active()
        && m_search.status() != FileSearchSession::Status::Cancelled
    )
      setSearchQuery(m_search.query());
    closeMonitor();
    cancelEnumeration();
    if (path != m_path || isPrivilegedBackendActive())
      m_listingAfterAdministratorDisabled = false;
    m_path = path;
    const bool userInitiated = std::exchange(m_nextEnumerateUserInitiated, false);
    const bool admin = isPrivilegedBackendActive();
    m_userMount = admin
        && m_privilegedBackend.requiresUserAccess
        && m_privilegedBackend.requiresUserAccess(path);
    const bool privileged = admin && !m_userMount && m_privilegedBackend.enumerateDirectory;
    if (!browsingArchive()
        && !m_browsingTrash
        && !m_browsingRecent
        && !m_browsingNetwork
        && !m_browsingSmbServer
        && (!privileged || static_cast<bool>(m_directoryWritableQueryHook))) {
      queryDirectoryWritableAsync(path);
    } else {
      cancelDirectoryWritableQuery();
    }
    clearFolderCounts();
    m_enumerationCancellable = g_cancellable_new();
    clearColumnMetadata();
    const auto generation = ++m_enumerationGeneration;
    m_administratorAccessDenied = false;
    m_pendingMonitorQueries = 0;
    m_loading = true;
    m_loadingEntries.clear();
    m_pendingMonitorChanges.clear();
    if (m_callbacks.onEnumerateStarted)
      m_callbacks.onEnumerateStarted(m_path, m_browsingTrash);
    kLog.debug("Opening directory '{}'", m_path.string());

    if (m_browsingNetwork) {
      m_loading = false;
      m_entries.clear();
      const bool chooseFirst = m_chooseFirstAfterLoad;
      m_chooseFirstAfterLoad = false;
      if (m_callbacks.onEnumerateCompletedStatus)
        m_callbacks.onEnumerateCompletedStatus(true);
      if (m_callbacks.onEntriesLoaded)
        m_callbacks.onEntriesLoaded(chooseFirst);
      if (m_callbacks.onAfterEntriesLoaded)
        m_callbacks.onAfterEntriesLoaded();
      return;
    }

    if (m_browsingSmbServer) {
      auto finish = [this,
                     alive = std::weak_ptr<bool>(m_alive),
                     generation](std::vector<FileEntry> entries, std::string error) {
        const auto life = alive.lock();
        if (!life || !*life || generation != m_enumerationGeneration)
          return;
        m_loading = false;
        m_entries = std::move(entries);
        sortFileEntries(m_entries);
        const bool chooseFirst = std::exchange(m_chooseFirstAfterLoad, false);
        if (!error.empty()) {
          kLog.warn("Failed to list SMB shares: {}", error);
          if (m_callbacks.onEnumerateFailed)
            m_callbacks.onEnumerateFailed(std::move(error));
        } else {
          kLog.debug("Listed {} SMB shares", m_entries.size());
          if (m_callbacks.onEnumerateCompletedStatus)
            m_callbacks.onEnumerateCompletedStatus(m_entries.empty());
        }
        if (m_callbacks.onEntriesLoaded)
          m_callbacks.onEntriesLoaded(chooseFirst);
        if (m_callbacks.onAfterEntriesLoaded)
          m_callbacks.onAfterEntriesLoaded();
      };
      if (m_callbacks.browseSmbServer)
        m_callbacks.browseSmbServer(m_path.native(), m_enumerationCancellable, std::move(finish));
      else
        finish({}, "SMB browsing is unavailable");
      return;
    }

    if (m_browsingRecent) {
      if (m_callbacks.recentItems) {
        const auto items = m_callbacks.recentItems();
        for (const auto& item : items) {
          std::error_code statusEc;
          const auto status = std::filesystem::symlink_status(item.path, statusEc);
          if (statusEc || !std::filesystem::exists(status))
            continue;
          FileEntry entry;
          entry.absPath = item.path;
          entry.name = item.path.filename().string();
          if (entry.name.empty())
            entry.name = item.path.string();
          entry.isSymlink = std::filesystem::is_symlink(status);
          entry.isDir = item.isDirectory || std::filesystem::is_directory(item.path, statusEc);
          if (!entry.isDir) {
            entry.size = std::filesystem::file_size(item.path, statusEc);
            if (statusEc)
              entry.size = 0;
            g_autofree gchar* type = g_content_type_guess(entry.name.c_str(), nullptr, 0, nullptr);
            entry.type = type != nullptr ? type : "";
          } else {
            entry.type = "inode/directory";
          }
          entry.mtime = std::filesystem::file_time_type::clock::from_sys(
              std::chrono::sys_seconds(std::chrono::seconds(item.timestampSec))
          );
          m_loadingEntries.push_back(std::move(entry));
        }
      }
      m_loading = false;
      m_entries = std::move(m_loadingEntries);
      kLog.debug("Enumerated '{}' ({} entries)", m_path.string(), m_entries.size());
      const bool chooseFirst = m_chooseFirstAfterLoad;
      m_chooseFirstAfterLoad = false;
      if (m_callbacks.onEnumerateCompletedStatus)
        m_callbacks.onEnumerateCompletedStatus(m_entries.empty());
      if (m_callbacks.onEntriesLoaded)
        m_callbacks.onEntriesLoaded(chooseFirst);
      if (m_callbacks.onAfterEntriesLoaded)
        m_callbacks.onAfterEntriesLoaded();
      return;
    }

    if (browsingArchive()) {
      enumerateArchive();
      return;
    }

    if (privileged) {
      std::weak_ptr<bool> weakAlive = m_alive;
      const std::filesystem::path enumPath = m_path;
      m_activePrivilegedEnumRequestId = m_privilegedBackend.enumerateDirectory(
          enumPath,
          userInitiated,
          [this, weakAlive, generation, enumPath](const std::vector<AdminDirEntryRecord>& batch) {
            const auto locked = weakAlive.lock();
            if (!locked || !*locked || generation != m_enumerationGeneration || m_path != enumPath)
              return;
            for (const auto& rec : batch) {
              if (rec.name.empty() || hideEntry(rec.name))
                continue;
              m_loadingEntries.push_back(makeFileEntryFromAdminRecord(rec, enumPath));
            }
          },
          [this,
           weakAlive,
           generation,
           enumPath](bool ok, bool writable, const std::string& errorDetail) {
            const auto locked = weakAlive.lock();
            if (!locked || !*locked || generation != m_enumerationGeneration || m_path != enumPath)
              return;
            const auto listingId =
                std::exchange(m_activePrivilegedEnumRequestId, kInvalidAdminRequestId);
            if (!ok) {
              m_loading = false;
              m_loadingEntries.clear();
              const std::string detail =
                  errorDetail.empty() ? "Unable to open this folder" : errorDetail;
              kLog.warn("Failed to enumerate '{}' (privileged): {}", enumPath.string(), detail);
              if (m_callbacks.onEnumerateFailed)
                m_callbacks.onEnumerateFailed(detail);
              return;
            }
            m_privilegedListingId = listingId;
            if (!m_directoryWritableQueryHook) {
              m_directoryWritablePath = enumPath;
              m_directoryWritable = writable;
            }
            m_loading = false;
            m_entries = std::move(m_loadingEntries);
            sortFileEntries(m_entries);
            kLog.debug(
                "Enumerated '{}' ({} entries, privileged)",
                enumPath.string(),
                m_entries.size()
            );
            const bool chooseFirst = m_chooseFirstAfterLoad;
            m_chooseFirstAfterLoad = false;
            if (m_callbacks.onEnumerateCompletedStatus)
              m_callbacks.onEnumerateCompletedStatus(m_entries.empty());
            if (m_callbacks.onEntriesLoaded)
              m_callbacks.onEntriesLoaded(chooseFirst);
            if (m_callbacks.onAfterEntriesLoaded)
              m_callbacks.onAfterEntriesLoaded();
          }
      );
      if (m_activePrivilegedEnumRequestId == kInvalidAdminRequestId && m_loading) {
        m_loading = false;
        m_loadingEntries.clear();
        if (m_callbacks.onEnumerateFailed)
          m_callbacks.onEnumerateFailed("Unable to open this folder");
      }
      return;
    }

    if (m_browsingTrash && wastebin_fallback::productionWastebinForbidden()) {
      m_loading = false;
      m_loadingEntries.clear();
      if (m_callbacks.onEnumerateFailed)
        m_callbacks.onEnumerateFailed(
            "Production Wastebin enumeration is disabled in test isolation mode."
        );
      applyPendingMonitorChanges();
      return;
    }

    m_useFastContentType = false;
    monitorDirectory();

    const bool useFastContentType = m_userMount
        || (!m_browsingTrash
            && (m_callbacks.isRemoteFilesystem ? m_callbacks.isRemoteFilesystem(m_path)
                                               : isRemoteDirectoryPath(m_path)));
    m_useFastContentType = useFastContentType;

    struct EnumerateRequest {
      DirectorySession* session;
      std::weak_ptr<bool> alive;
      std::uint64_t generation;
      bool useFastContentType;
    };
    GFile* file = browsingFile();
    g_file_enumerate_children_async(
        file,
        useFastContentType ? kFastEnumerateAttributes : kEnumerateAttributes,
        G_FILE_QUERY_INFO_NONE,
        G_PRIORITY_DEFAULT,
        m_enumerationCancellable,
        [](GObject* source, GAsyncResult* result, gpointer data) {
          std::unique_ptr<EnumerateRequest> request(static_cast<EnumerateRequest*>(data));
          GError* error = nullptr;
          GFileEnumerator* enumerator =
              g_file_enumerate_children_finish(G_FILE(source), result, &error);
          const auto locked = request->alive.lock();
          if (!locked
              || !*locked
              || request->generation != request->session->m_enumerationGeneration) {
            if (enumerator != nullptr)
              g_object_unref(enumerator);
            g_clear_error(&error);
            return;
          }
          auto* self = request->session;
          const auto requestGeneration = request->generation;
          if (enumerator == nullptr) {
            self->m_loading = false;
            self->m_loadingEntries.clear();
            const bool cancelled =
                g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED) != FALSE;
            const std::string detail = self->unprivilegedEnumerationError(error);
            if (!cancelled)
              kLog.warn("Failed to enumerate '{}': {}", self->m_path.string(), detail);
            g_clear_error(&error);
            if (self->m_callbacks.onEnumerateFailed)
              self->m_callbacks.onEnumerateFailed(detail);
            self->applyPendingMonitorChanges();
            return;
          }
          g_clear_error(&error);
          self->fetchNext(enumerator, requestGeneration, request->useFastContentType);
          g_object_unref(enumerator);
        },
        new EnumerateRequest{this, m_alive, generation, useFastContentType}
    );
    g_object_unref(file);
  }

  std::string DirectorySession::unprivilegedEnumerationError(const GError* error) {
    m_administratorAccessDenied = m_listingAfterAdministratorDisabled
        && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);
    if (m_administratorAccessDenied)
      return std::string(kAdministratorAccessDeniedMessage);
    return error ? error->message : "Unable to open this folder";
  }

  void DirectorySession::fetchNext(
      GFileEnumerator* enumerator,
      std::uint64_t generation,
      bool useFastContentType
  ) {
    struct FetchNextRequest {
      DirectorySession* session;
      std::weak_ptr<bool> alive;
      GFileEnumerator* enumerator;
      std::uint64_t generation;
      bool useFastContentType;
    };
    g_file_enumerator_next_files_async(
        enumerator,
        128,
        G_PRIORITY_DEFAULT,
        m_enumerationCancellable,
        [](GObject* source, GAsyncResult* result, gpointer data) {
          std::unique_ptr<FetchNextRequest> state(static_cast<FetchNextRequest*>(data));
          GError* error = nullptr;
          GList* infos =
              g_file_enumerator_next_files_finish(G_FILE_ENUMERATOR(source), result, &error);
          const auto locked = state->alive.lock();
          if (!locked || !*locked || state->generation != state->session->m_enumerationGeneration) {
            g_list_free_full(infos, g_object_unref);
            g_clear_error(&error);
            g_object_unref(state->enumerator);
            return;
          }
          auto* self = state->session;
          auto* activeEnumerator = state->enumerator;
          const auto requestGeneration = state->generation;
          if (error != nullptr) {
            self->m_loading = false;
            self->m_loadingEntries.clear();
            const bool cancelled =
                g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED) != FALSE;
            const std::string detail = self->unprivilegedEnumerationError(error);
            if (!cancelled)
              kLog.warn("Failed to enumerate '{}': {}", self->m_path.string(), detail);
            g_clear_error(&error);
            g_list_free_full(infos, g_object_unref);
            g_object_unref(activeEnumerator);
            if (self->m_callbacks.onEnumerateFailed)
              self->m_callbacks.onEnumerateFailed(detail);
            self->applyPendingMonitorChanges();
            return;
          }
          const char* contentTypeAttr = state->useFastContentType
              ? G_FILE_ATTRIBUTE_STANDARD_FAST_CONTENT_TYPE
              : G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE;
          for (GList* node = infos; node != nullptr; node = node->next) {
            auto* info = G_FILE_INFO(node->data);
            const char* name = g_file_info_get_name(info);
            if (name == nullptr || self->hideEntry(name))
              continue;
            auto entry = makeFileEntry(info, self->m_path / name, contentTypeAttr);
            if (self->m_browsingTrash) {
              GFile* child = g_file_enumerator_get_child(activeEnumerator, info);
              char* uri = g_file_get_uri(child);
              if (uri != nullptr)
                self->m_trashUris[entry.absPath.string()] = uri;
              const char* original =
                  g_file_info_get_attribute_byte_string(info, G_FILE_ATTRIBUTE_TRASH_ORIG_PATH);
              if (original != nullptr)
                self->m_trashOriginalPaths[entry.absPath.string()] = original;
              const char* displayName = g_file_info_get_display_name(info);
              if (displayName != nullptr)
                entry.name = displayName;
              g_free(uri);
              g_object_unref(child);
            }
            self->m_loadingEntries.push_back(std::move(entry));
          }
          g_list_free_full(infos, g_object_unref);
          if (infos == nullptr) {
            g_object_unref(activeEnumerator);
            if (self->m_browsingTrash && self->m_path == "trash:/")
              self->loadSmbWastebin(requestGeneration);
            else
              self->finishEnumeration();
            return;
          }
          self->fetchNext(activeEnumerator, requestGeneration, state->useFastContentType);
          g_object_unref(activeEnumerator);
        },
        new FetchNextRequest{
            this,
            m_alive,
            G_FILE_ENUMERATOR(g_object_ref(enumerator)),
            generation,
            useFastContentType
        }
    );
  }

  void DirectorySession::finishEnumeration() {
    m_loading = false;
    m_entries = std::move(m_loadingEntries);
    sortFileEntries(m_entries);
    kLog.debug("Enumerated '{}' ({} entries)", m_path.string(), m_entries.size());
    const bool chooseFirst = std::exchange(m_chooseFirstAfterLoad, false);
    if (m_callbacks.onEnumerateCompletedStatus)
      m_callbacks.onEnumerateCompletedStatus(m_entries.empty());
    if (!m_search.active() && m_callbacks.onEntriesLoaded)
      m_callbacks.onEntriesLoaded(chooseFirst);
    applyPendingMonitorChanges();
    if (m_callbacks.onAfterEntriesLoaded)
      m_callbacks.onAfterEntriesLoaded();
  }

  void DirectorySession::loadSmbWastebin(std::uint64_t generation) {
    using Entries = std::vector<wastebin_operations::SmbTrashEntry>;
    struct Request {
      DirectorySession* session;
      std::weak_ptr<bool> alive;
      std::uint64_t generation;
    };
    g_autoptr(GTask) task = g_task_new(
        nullptr,
        m_enumerationCancellable,
        +[](GObject*, GAsyncResult* result, gpointer data) {
          const std::unique_ptr<Request> request(static_cast<Request*>(data));
          std::unique_ptr<Entries> entries(
              static_cast<Entries*>(g_task_propagate_pointer(G_TASK(result), nullptr))
          );
          const auto life = request->alive.lock();
          auto* session = request->session;
          if (!entries
              || !life
              || !*life
              || request->generation != session->m_enumerationGeneration)
            return;
          session->m_smbTrashRoots.clear();
          for (const auto& item : *entries) {
            const auto id =
                wastebin_operations::smbTrashItemId(g_file_info_get_name(item.info.get()));
            if (!id.empty()) {
              // GVfs includes the native mount path in its top-level Trash
              // keys. The unique leaf identifies the same payload over NFS.
              std::erase_if(session->m_loadingEntries, [&](const FileEntry& entry) {
                if (wastebin_operations::smbTrashItemId(entry.absPath.filename().native()) != id)
                  return false;
                session->m_trashUris.erase(entry.absPath.native());
                session->m_trashOriginalPaths.erase(entry.absPath.native());
                return true;
              });
            }
            g_autofree char* key =
                g_compute_checksum_for_string(G_CHECKSUM_SHA256, item.uri.c_str(), -1);
            const auto path = session->m_path / (std::string("smb-wastebin-") + key);
            auto entry = makeFileEntry(item.info.get(), path);
            entry.name = std::filesystem::path(item.originalPath).filename().string();
            session->m_trashUris[path.native()] = item.uri;
            session->m_trashOriginalPaths[path.native()] = item.originalPath;
            session->m_smbTrashRoots[path.filename().native()] =
                {.uri = item.uri, .label = entry.name, .itemId = id, .isDirectory = entry.isDir};
            session->m_loadingEntries.push_back(std::move(entry));
          }
          session->finishEnumeration();
        },
        new Request{this, m_alive, generation}
    );
    g_task_run_in_thread(
        task,
        +[](GTask* worker, gpointer, gpointer, GCancellable* cancellable) {
          auto entries = wastebin_operations::listSmbTrashEntries(cancellable);
          g_task_return_pointer(
              worker,
              new Entries(std::move(entries)),
              +[](gpointer data) { delete static_cast<Entries*>(data); }
          );
        }
    );
  }

  void DirectorySession::sortEntries(bool includeBrowsing) {
    if (m_search.active()) {
      if (includeBrowsing)
        sortFileEntries(m_entries);
      m_search.setOrder(fileOrder(true));
      return;
    }
    if (m_active && m_callbacks.onCancelFileGesture)
      m_callbacks.onCancelFileGesture();
    sortFileEntries(m_entries);
  }

  FileSearchSession::Order DirectorySession::fileOrder(bool search) const {
    const auto& field = search ? m_callbacks.searchSortField : m_callbacks.sortField;
    const auto& order = search ? m_callbacks.searchSortOrder : m_callbacks.sortOrder;
    return {
        field ? field() : FileDialogSortField::Name,
        order ? order() : FileDialogSortOrder::Ascending,
        m_foldersFirst,
        m_hiddenLast,
    };
  }

  const MetadataValues* DirectorySession::columnMetadata(const std::filesystem::path& path) const {
    const auto found = m_columnMetadata.find(path);
    return found == m_columnMetadata.end() ? nullptr : &found->second;
  }

  void
  DirectorySession::setColumnMetadata(const std::filesystem::path& path, MetadataValues values) {
    m_columnMetadata.insert_or_assign(path, std::move(values));
  }

  void DirectorySession::clearColumnMetadata() {
    m_columnMetadata.clear();
    ++m_metadataRevision;
    cancelMetadataSort();
  }

  void DirectorySession::cancelMetadataSort() { ++m_metadataSortSerial; }

  void
  DirectorySession::sortMetadata(std::function<bool()> canApply, std::function<void()> applied) {
    struct Work {
      DirectorySession* session;
      std::weak_ptr<bool> alive;
      std::uint64_t serial;
      std::uint64_t revision;
      FileSearchSession::Order order;
      bool search;
      std::vector<FileEntry> entries;
      std::unordered_map<std::filesystem::path, MetadataValues> metadata;
      std::function<bool()> canApply;
      std::function<void()> applied;
    };
    const bool searching = m_search.active();
    g_autoptr(GTask) task = g_task_new(
        nullptr,
        nullptr,
        [](GObject*, GAsyncResult* result, gpointer) {
          auto* finished = G_TASK(result);
          auto& work = *static_cast<Work*>(g_task_get_task_data(finished));
          const auto alive = work.alive.lock();
          if (!g_task_propagate_boolean(finished, nullptr) || !alive || !*alive)
            return;
          auto& session = *work.session;
          if (session.m_metadataSortSerial != work.serial
              || session.metadataRevision() != work.revision
              || session.m_search.active() != work.search
              || session.fileOrder(work.search) != work.order
              || session.entries().size() != work.entries.size()
              || !work.canApply())
            return;
          session.entries().swap(work.entries);
          work.applied();
        },
        nullptr
    );
    g_task_set_priority(task, G_PRIORITY_DEFAULT_IDLE);
    g_task_set_task_data(
        task,
        new Work{
            this,
            m_alive,
            ++m_metadataSortSerial,
            m_metadataRevision,
            fileOrder(searching),
            searching,
            entries(),
            m_columnMetadata,
            std::move(canApply),
            std::move(applied)
        },
        [](gpointer data) { delete static_cast<Work*>(data); }
    );
    g_task_run_in_thread(task, [](GTask* worker, gpointer, gpointer data, GCancellable*) {
      auto& work = *static_cast<Work*>(data);
      const auto lookup = [&](const auto& path) -> const MetadataValues* {
        const auto found = work.metadata.find(path);
        return found == work.metadata.end() ? nullptr : &found->second;
      };
      const auto order = work.order;
      std::ranges::stable_sort(work.entries, [&](const FileEntry& lhs, const FileEntry& rhs) {
        return fileEntryLess(
            lhs,
            rhs,
            order.field,
            order.direction,
            order.foldersFirst,
            order.hiddenLast,
            lookup(lhs.absPath),
            lookup(rhs.absPath)
        );
      });
      g_task_return_boolean(worker, true);
    });
  }

  void DirectorySession::sortFileEntries(std::vector<FileEntry>& entries) {
    const auto order = fileOrder();
    // Missing values use the existing deterministic fallback until the asynchronous sort can run.
    std::ranges::stable_sort(entries, [order](const FileEntry& lhs, const FileEntry& rhs) {
      return fileEntryLess(
          lhs,
          rhs,
          order.field,
          order.direction,
          order.foldersFirst,
          order.hiddenLast
      );
    });
  }

  void DirectorySession::cancelDirectoryWritableQuery() {
    ++m_directoryWritableGeneration;
    if (m_directoryWritableCancellable != nullptr) {
      g_cancellable_cancel(m_directoryWritableCancellable);
      g_clear_object(&m_directoryWritableCancellable);
    }
    if (m_activePrivilegedWritableRequestId != kInvalidAdminRequestId
        && m_privilegedBackend.cancelRequest) {
      m_privilegedBackend.cancelRequest(
          std::exchange(m_activePrivilegedWritableRequestId, kInvalidAdminRequestId)
      );
    }
    m_directoryWritablePath.clear();
    m_directoryWritable.reset();
  }

  void DirectorySession::queryDirectoryWritableAsync(const std::filesystem::path& path) {
    cancelDirectoryWritableQuery();
    if (path.empty() || path.string().starts_with("trash:"))
      return;
    const auto generation = m_directoryWritableGeneration;
    m_directoryWritablePath = path;
    std::weak_ptr<bool> alive = m_alive;
    if (m_directoryWritableQueryHook) {
      auto complete = [this, alive, generation, path](bool writable) {
        const auto locked = alive.lock();
        if (!locked || !*locked || m_directoryWritableGeneration != generation || m_path != path)
          return;
        m_directoryWritable = writable;
      };
      if (m_directoryWritableQueryHook(path, std::move(complete)))
        return;
    }
    if (!m_userMount && isPrivilegedBackendActive() && m_privilegedBackend.queryWritable) {
      m_activePrivilegedWritableRequestId =
          m_privilegedBackend.queryWritable(path, [this, alive, generation, path](bool writable) {
            const auto locked = alive.lock();
            if (!locked
                || !*locked
                || m_directoryWritableGeneration != generation
                || m_path != path)
              return;
            m_activePrivilegedWritableRequestId = kInvalidAdminRequestId;
            m_directoryWritable = writable;
          });
      return;
    }

    struct WritableRequest {
      DirectorySession* session;
      std::weak_ptr<bool> alive;
      std::uint64_t generation;
      std::filesystem::path path;
      bool queriedLocalMount = false;

      static void complete(GObject* source, GAsyncResult* result, gpointer data) {
        std::unique_ptr<WritableRequest> request(static_cast<WritableRequest*>(data));
        g_autoptr(GError) error = nullptr;
        g_autoptr(GFileInfo) info = g_file_query_info_finish(G_FILE(source), result, &error);
        const auto life = request->alive.lock();
        auto* session = request->session;
        if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)
            || !life
            || !*life
            || session->m_directoryWritableGeneration != request->generation
            || session->m_path != request->path)
          return;

        if (info != nullptr
            && !g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE)
            && !request->queriedLocalMount
            && !smbGvfsMountRoot(request->path).empty()) {
          // The SMB backend can omit access::can-write. Query the mounted
          // filesystem through the local VFS for the effective access check.
          request->queriedLocalMount = true;
          g_autoptr(GFile) local =
              g_vfs_get_file_for_path(g_vfs_get_local(), request->path.c_str());
          g_file_query_info_async(
              local,
              G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE,
              G_FILE_QUERY_INFO_NONE,
              G_PRIORITY_DEFAULT,
              session->m_directoryWritableCancellable,
              complete,
              request.release()
          );
          return;
        }
        session->m_directoryWritable = info != nullptr
            && g_file_info_get_attribute_boolean(info, G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE);
      }
    };
    m_directoryWritableCancellable = g_cancellable_new();
    g_autoptr(GFile) file = g_file_new_for_path(path.c_str());
    g_file_query_info_async(
        file,
        G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE,
        G_FILE_QUERY_INFO_NONE,
        G_PRIORITY_DEFAULT,
        m_directoryWritableCancellable,
        WritableRequest::complete,
        new WritableRequest{this, alive, generation, path}
    );
  }

  bool DirectorySession::currentDirectoryWritable() const {
    if (m_browsingTrash || browsingArchive())
      return false;
    return m_directoryWritable.has_value()
        && m_directoryWritablePath == m_path
        && *m_directoryWritable;
  }

  GFile* DirectorySession::browsingFile() const {
    return m_browsingTrash ? wastebinFile(m_path) : g_file_new_for_path(m_path.c_str());
  }

  GFile* DirectorySession::wastebinFile(const std::filesystem::path& path) const {
    const auto relative = path.lexically_relative("trash:/");
    if (!relative.empty()) {
      auto part = relative.begin();
      if (const auto smb = m_smbTrashRoots.find(part->native()); smb != m_smbTrashRoots.end()) {
        GFile* file = g_file_new_for_uri(smb->second.uri.c_str());
        while (++part != relative.end()) {
          GFile* next = g_file_get_child(file, part->c_str());
          g_object_unref(file);
          file = next;
        }
        return file;
      }
    }
    GFile* file = g_file_new_for_uri("trash:///");
    for (const auto& part : path) {
      if (part == "trash:" || part == "/" || part == ".")
        continue;
      GFile* child = g_file_get_child(file, part.c_str());
      g_object_unref(file);
      file = child;
    }
    return file;
  }

  void DirectorySession::monitorDirectory() {
    closeMonitor();
    // Trash is a GIO virtual namespace. Never monitor a filesystem path bearing
    // its URI token; explicit refresh enumerates the backend again.
    if (m_browsingTrash || (!m_userMount && isPrivilegedBackendActive()))
      return;
    GFile* file = g_file_new_for_path(m_path.c_str());
    GError* error = nullptr;
    m_monitor = g_file_monitor_directory(file, G_FILE_MONITOR_WATCH_MOVES, nullptr, &error);
    g_object_unref(file);
    if (m_monitor != nullptr) {
      g_signal_connect(
          m_monitor,
          "changed",
          G_CALLBACK(+[](GFileMonitor* monitor,
                         GFile* changedFile,
                         GFile* otherFile,
                         GFileMonitorEvent event,
                         gpointer data) {
            auto* self = static_cast<DirectorySession*>(data);
            if (monitor == self->m_monitor)
              self->handleMonitorEvent(changedFile, otherFile, event);
          }),
          this
      );
    }
    g_clear_error(&error);
  }

  void
  DirectorySession::handleMonitorEvent(GFile* file, GFile* otherFile, GFileMonitorEvent event) {
    if (file == nullptr)
      return;
    char* rawPath = g_file_get_path(file);
    char* rawOtherPath = otherFile == nullptr ? nullptr : g_file_get_path(otherFile);
    if (rawPath == nullptr) {
      g_free(rawOtherPath);
      return;
    }
    PendingMonitorChange change{
        .event = event,
        .path = std::filesystem::path(rawPath).lexically_normal(),
        .otherPath = rawOtherPath == nullptr
            ? std::filesystem::path{}
            : std::filesystem::path(rawOtherPath).lexically_normal(),
    };
    g_free(rawPath);
    g_free(rawOtherPath);
    if (!m_active) {
      if (change.event == G_FILE_MONITOR_EVENT_PRE_UNMOUNT
          || change.event == G_FILE_MONITOR_EVENT_UNMOUNTED) {
        if (m_callbacks.onStatus)
          m_callbacks.onStatus("This folder is no longer available");
        if (m_callbacks.onBackgroundMonitorDirty)
          m_callbacks.onBackgroundMonitorDirty();
        return;
      }
      if (change.path != m_path && change.path.parent_path() != m_path)
        return;
      if (change.path == m_path && change.event != G_FILE_MONITOR_EVENT_DELETED)
        return;
      if (m_callbacks.onBackgroundMonitorDirty)
        m_callbacks.onBackgroundMonitorDirty();
      return;
    }
    if (change.path == m_path || change.path.parent_path() != m_path)
      return;
    if (m_loading || (m_callbacks.isRenaming && m_callbacks.isRenaming())) {
      m_pendingMonitorChanges.push_back(std::move(change));
      return;
    }

    switch (change.event) {
    case G_FILE_MONITOR_EVENT_DELETED:
    case G_FILE_MONITOR_EVENT_MOVED_OUT:
      removeMonitoredFile(change.path);
      break;
    case G_FILE_MONITOR_EVENT_RENAMED:
    case G_FILE_MONITOR_EVENT_MOVED:
      if (!change.otherPath.empty() && change.otherPath.parent_path() == m_path)
        queryMonitoredFile(change.otherPath, change.path);
      else
        removeMonitoredFile(change.path);
      break;
    case G_FILE_MONITOR_EVENT_CREATED:
    case G_FILE_MONITOR_EVENT_MOVED_IN:
    case G_FILE_MONITOR_EVENT_CHANGED:
    case G_FILE_MONITOR_EVENT_CHANGES_DONE_HINT:
    case G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED:
      queryMonitoredFile(change.path);
      break;
    case G_FILE_MONITOR_EVENT_PRE_UNMOUNT:
    case G_FILE_MONITOR_EVENT_UNMOUNTED:
      if (m_callbacks.onStatus)
        m_callbacks.onStatus("This folder is no longer available");
      break;
    }
  }

  void DirectorySession::applyPendingMonitorChanges() {
    auto changes = std::move(m_pendingMonitorChanges);
    m_pendingMonitorChanges.clear();
    for (const auto& change : changes) {
      GFile* file = g_file_new_for_path(change.path.c_str());
      GFile* otherFile =
          change.otherPath.empty() ? nullptr : g_file_new_for_path(change.otherPath.c_str());
      handleMonitorEvent(file, otherFile, change.event);
      g_object_unref(file);
      if (otherFile != nullptr)
        g_object_unref(otherFile);
    }
  }

  void DirectorySession::queryMonitoredFile(
      const std::filesystem::path& path,
      const std::filesystem::path& replacedPath
  ) {
    clearColumnMetadata();
    ++m_pendingMonitorQueries;
    if (m_enumerationCancellable == nullptr)
      m_enumerationCancellable = g_cancellable_new();
    const bool useFastContentType = m_useFastContentType;
    GFile* file = g_file_new_for_path(path.c_str());
    g_file_query_info_async(
        file,
        useFastContentType ? kFastMonitorAttributes : kMonitorAttributes,
        G_FILE_QUERY_INFO_NONE,
        G_PRIORITY_DEFAULT,
        m_enumerationCancellable,
        [](GObject* source, GAsyncResult* result, gpointer data) {
          std::unique_ptr<MonitoredFileQuery> query(static_cast<MonitoredFileQuery*>(data));
          GError* error = nullptr;
          GFileInfo* info = g_file_query_info_finish(G_FILE(source), result, &error);
          const auto locked = query->alive.lock();
          if (!locked || !*locked) {
            if (info != nullptr)
              g_object_unref(info);
            g_clear_error(&error);
            return;
          }
          auto* self = query->session;
          if (query->generation == self->m_enumerationGeneration) {
            --self->m_pendingMonitorQueries;
            if (self->m_callbacks.onMonitorQueryCompleted)
              self->m_callbacks.onMonitorQueryCompleted();
          }
          if (query->generation != self->m_enumerationGeneration
              || query->path.parent_path() != self->m_path) {
            if (info != nullptr)
              g_object_unref(info);
            g_clear_error(&error);
            return;
          }
          if (info == nullptr) {
            g_clear_error(&error);
            self->removeMonitoredFile(
                query->replacedPath.empty() ? query->path : query->replacedPath
            );
            return;
          }
          g_clear_error(&error);
          const char* name = g_file_info_get_name(info);
          if (name == nullptr || self->hideEntry(name)) {
            g_object_unref(info);
            self->removeMonitoredFile(
                query->replacedPath.empty() ? query->path : query->replacedPath
            );
            return;
          }

          FileEntry entry = makeFileEntry(
              info,
              query->path,
              query->useFastContentType ? G_FILE_ATTRIBUTE_STANDARD_FAST_CONTENT_TYPE
                                        : G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE
          );
          g_object_unref(info);
          auto oldEntry = std::ranges::find(self->m_entries, query->path, &FileEntry::absPath);
          const auto replacedEntry = query->replacedPath.empty()
              ? self->m_entries.end()
              : std::ranges::find(self->m_entries, query->replacedPath, &FileEntry::absPath);
          if (query->replacedPath.empty()
              && oldEntry != self->m_entries.end()
              && sameEntry(*oldEntry, entry))
            return;
          self->m_folderCounts.erase(query->path.string());
          if (!query->replacedPath.empty()) {
            self->m_folderCounts.erase(query->replacedPath.string());
            if (self->m_callbacks.onConfirmedRename
                && replacedEntry != self->m_entries.end()
                && replacedEntry->hasIdentity
                && entry.hasIdentity
                && replacedEntry->device == entry.device
                && replacedEntry->inode == entry.inode)
              self->m_callbacks.onConfirmedRename(query->replacedPath, query->path);
            if (!self->m_search.active() && self->m_callbacks.onEntryMonitoredRenamed)
              self->m_callbacks.onEntryMonitoredRenamed(query->replacedPath, query->path);
          }
          if (replacedEntry != self->m_entries.end())
            self->m_entries.erase(replacedEntry);
          oldEntry = std::ranges::find(self->m_entries, query->path, &FileEntry::absPath);
          if (oldEntry != self->m_entries.end())
            *oldEntry = std::move(entry);
          else
            self->m_entries.push_back(std::move(entry));

          self->sortFileEntries(self->m_entries);
          if (self->m_search.active())
            return;
          if (self->m_callbacks.onEntriesChanged)
            self->m_callbacks.onEntriesChanged();
          if (self->m_callbacks.onStatus)
            self->m_callbacks.onStatus("");
        },
        new MonitoredFileQuery{
            this,
            m_alive,
            m_enumerationGeneration,
            path,
            replacedPath,
            useFastContentType
        }
    );
    g_object_unref(file);
  }

  void DirectorySession::removeMonitoredFile(const std::filesystem::path& path) {
    if (path.empty())
      return;
    clearColumnMetadata();
    const auto oldSize = m_entries.size();
    std::erase_if(m_entries, [&path](const FileEntry& entry) { return entry.absPath == path; });
    if (oldSize == m_entries.size())
      return;
    m_folderCounts.erase(path.string());
    if (m_search.active())
      return;
    if (m_callbacks.onEntryMonitoredRemoved)
      m_callbacks.onEntryMonitoredRemoved(path);
    if (m_callbacks.onEntriesChanged)
      m_callbacks.onEntriesChanged();
    if (m_callbacks.onStatus)
      m_callbacks.onStatus(m_entries.empty() ? "This folder is empty" : "");
  }

  void DirectorySession::closeMonitor() {
    if (m_monitor != nullptr) {
      g_signal_handlers_disconnect_by_data(m_monitor, this);
      g_file_monitor_cancel(m_monitor);
      g_object_unref(m_monitor);
      m_monitor = nullptr;
    }
  }

} // namespace filemanager

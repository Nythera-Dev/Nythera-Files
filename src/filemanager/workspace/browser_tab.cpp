#include "filemanager/workspace/browser_tab.h"

#include "ui/dialogs/file_artwork.h"

#include <algorithm>
#include <gio/gunixmounts.h>
#include <unistd.h>
#include <utility>

namespace filemanager {

  namespace {
    // A private FUSE mount can reject even root. Resolve directory aliases before
    // asking GLib, which otherwise reports the symlink's parent filesystem.
    bool requiresUserAccess(const std::filesystem::path& path) {
      std::error_code error;
      const auto resolved = std::filesystem::canonical(path, error);
      if (error)
        return false;
      g_autoptr(GUnixMountEntry) mount = g_unix_mount_entry_for(resolved.c_str(), nullptr);
      if (!mount || g_strcmp0(g_unix_mount_entry_get_fs_type(mount), "fuse.rclone") != 0)
        return false;
      const auto* options = g_unix_mount_entry_get_options(mount);
      if (!options)
        return false;
      g_auto(GStrv) fields = g_strsplit(options, ",", -1);
      const auto owner = "user_id=" + std::to_string(getuid());
      return g_strv_contains(fields, owner.c_str())
          && !g_strv_contains(fields, "allow_other")
          && !g_strv_contains(fields, "allow_root");
    }
  } // namespace

  BrowserTab::BrowserTab(
      TabId tabId,
      std::filesystem::path initialPath,
      TabViewState initialViewState,
      DirectorySession::Callbacks sessionCallbacks,
      std::function<void(TabId)> onStatusInfoChanged
  )
      : id(tabId),
        session(std::move(initialPath), std::move(sessionCallbacks)),
        adminSession(tabId, alive),
        viewState(initialViewState),
        m_onStatusInfoChanged(std::move(onStatusInfoChanged)) {
    applyBrowsingViewOptions();
    session.setPrivilegedBackend(
        DirectorySession::PrivilegedBackend{
            .isActive = [this] { return adminSession.isActive(); },
            .requiresUserAccess = requiresUserAccess,
            .enumerateDirectory =
                [this](
                    const std::filesystem::path& path,
                    bool userInitiated,
                    std::function<void(const std::vector<AdminDirEntryRecord>&)> onBatch,
                    std::function<void(bool ok, bool writable, const std::string& errorDetail)>
                        onComplete
                ) {
                  return adminSession.listDirectoryAsync(
                      path,
                      userInitiated,
                      kAdminDefaultDirBatchEntries,
                      std::move(onBatch),
                      [onComplete = std::move(onComplete)](
                          bool ok,
                          bool writable,
                          std::uint64_t,
                          AdminStatusCode,
                          const std::string& detail
                      ) {
                        if (onComplete)
                          onComplete(ok, writable, detail);
                      }
                  );
                },
            .queryWritable =
                [this](
                    const std::filesystem::path& path,
                    std::function<void(bool writable)> onComplete
                ) {
                  return adminSession.statInfoAsync(
                      path,
                      false,
                      [onComplete = std::move(onComplete)](
                          bool ok,
                          const AdminStatRecord& rec,
                          AdminStatusCode,
                          const std::string&
                      ) {
                        if (onComplete)
                          onComplete(ok && rec.exists && rec.writable);
                      }
                  );
                },
            .countFolderItems =
                [this](
                    const std::filesystem::path& path,
                    std::function<void(std::optional<std::uint64_t>)> onComplete
                ) {
                  return adminSession.countDirectoryItemsAsync(
                      path,
                      [onComplete = std::move(
                           onComplete
                       )](bool ok, std::uint64_t count, AdminStatusCode, const std::string&) {
                        if (onComplete)
                          onComplete(ok ? std::optional<std::uint64_t>(count) : std::nullopt);
                      }
                  );
                },
            .cancelRequest =
                [this](AdminRequestId reqId) {
                  if (adminSession.isActive() && reqId != kInvalidAdminRequestId)
                    (void)adminSession.cancelRequestAsync(reqId);
                },
        }
    );
  }

  BrowserTab::~BrowserTab() { shutdown(); }

  void BrowserTab::shutdown() {
    if (alive)
      *alive = false;
    cancelSelectionInfoQuery();
    cancelStatusFreeSpaceQuery();
    session.shutdown();
    if (adminSession.isActive())
      adminSession.stopSession(true);
    adminSession.shutdown();
  }

  void BrowserTab::leaveAdministratorMode(bool modeDisabled) {
    administratorBrowsing = false;
    session.discardPrivilegedListing(modeDisabled);
    cancelSelectionInfoQuery();
    cancelStatusFreeSpaceQuery();
    adminSession.stopSession(true, /*finishOperations=*/modeDisabled);
    clearSelection();
    pendingPasteSelection.reset();
    identityCheckedPaths.clear();
    pendingPasteRevealPath.reset();
    pendingDropScrollGeneration.reset();
    pendingRevealOnActivate = false;
  }

  TabCapabilities BrowserTab::capabilities() const noexcept {
    if (session.browsingArchive()) {
      auto caps = TabCapabilities::forLocal(false);
      caps.canRunExternalTools = false;
      caps.canGenerateThumbnails = false;
      caps.canChecksum = false;
      caps.canPinToPlaces = false;
      caps.canUndo = false;
      return caps;
    }
    if (session.browsingNetwork() || session.browsingSmbServer())
      return TabCapabilities::forNetwork();
    if (session.browsingTrash())
      return TabCapabilities::forWastebin();
    if (hasActiveAdminSession() || administratorBrowsing) {
      return TabCapabilities::forAdministrator(
          hasActiveAdminSession() && session.currentDirectoryWritable() && !session.loading()
      );
    }
    return TabCapabilities::forLocal(session.currentDirectoryWritable());
  }

  const char* BrowserTab::mutationUnavailableMessage() const noexcept {
    if (hasActiveAdminSession() || administratorBrowsing)
      return "This action is unavailable in Administrator Mode";
    if (session.browsingArchive()
        || session.browsingTrash()
        || session.browsingNetwork()
        || session.browsingSmbServer())
      return "This action is unavailable in this view";
    return "This action requires a writable folder";
  }

  std::vector<std::string> BrowserTab::selectedPathsOrdered() const {
    std::vector<std::string> paths;
    paths.reserve(m_selectedPaths.size());
    for (const auto& entry : session.entries()) {
      if (m_selectedPaths.contains(entry.absPath.string()))
        paths.push_back(entry.absPath.string());
    }
    return paths;
  }

  std::optional<std::pair<std::filesystem::path, bool>> BrowserTab::symlinkSelection() const {
    if (session.browsingTrash()
        || session.browsingArchive()
        || session.loading()
        || m_selectedPaths.size() != 1)
      return std::nullopt;
    const auto selected = std::ranges::find_if(session.entries(), [this](const auto& entry) {
      return m_selectedPaths.contains(entry.absPath.string());
    });
    if (selected == session.entries().end() || (administratorBrowsing && selected->isSymlink))
      return std::nullopt;
    if (m_selectionInfo && m_selectionInfo->path == selected->absPath && m_selectionInfo->symlink)
      return std::nullopt;
    return std::pair{selected->absPath, selected->isDir};
  }

  void BrowserTab::clearSelection() {
    m_selectedPath.reset();
    m_selectedPaths.clear();
    m_selectionAnchor.reset();
  }

  void BrowserTab::selectSingle(const std::filesystem::path& path, bool updateAnchor) {
    m_selectedPaths.clear();
    m_selectedPaths.insert(path.string());
    m_selectedPath = path;
    if (updateAnchor)
      m_selectionAnchor = path;
  }

  void BrowserTab::applyPatternSelection() {
    if (!canSelectByPattern())
      return;
    patternSelection.syncListing(m_selectedPaths, session.search().active());
    if (!patternSelection.canApply())
      return;

    PatternSelection::Paths paths;
    std::optional<std::filesystem::path> first;
    for (const auto& entry : session.entries()) {
      auto path = entry.absPath.string();
      if (!patternSelection.selects(path, entry.name))
        continue;
      paths.insert(std::move(path));
      if (!first)
        first = entry.absPath;
    }
    session.clearChooseFirstAfterLoad();
    if (paths == m_selectedPaths)
      return;

    auto primary = m_selectedPath;
    if (!primary || !paths.contains(primary->string()))
      primary = std::move(first);
    auto anchor = m_selectionAnchor;
    if (!anchor || !paths.contains(anchor->string()))
      anchor = primary;
    setSelection(std::move(paths), std::move(primary), std::move(anchor));
  }

  void BrowserTab::setSelection(
      std::unordered_set<std::string> paths,
      std::optional<std::filesystem::path> primary,
      std::optional<std::filesystem::path> anchor
  ) {
    m_selectedPaths = std::move(paths);
    m_selectedPath = std::move(primary);
    m_selectionAnchor = std::move(anchor);
  }

  void BrowserTab::setSelectionWithAnchor(
      std::unordered_set<std::string> paths,
      std::optional<std::filesystem::path> primary
  ) {
    m_selectedPaths = std::move(paths);
    m_selectedPath = std::move(primary);
    m_selectionAnchor = m_selectedPath;
  }

  void BrowserTab::toggleSelection(const std::filesystem::path& path) {
    const std::string key = path.string();
    if (!m_selectedPaths.erase(key))
      m_selectedPaths.insert(key);
    m_selectedPath = path;
    m_selectionAnchor = path;
  }

  void BrowserTab::selectRange(
      std::size_t targetIndex,
      bool keepExisting,
      const std::optional<std::filesystem::path>& fallbackAnchor
  ) {
    const auto& entries = session.entries();
    if (targetIndex >= entries.size())
      return;
    if (!m_selectionAnchor)
      m_selectionAnchor = fallbackAnchor ? *fallbackAnchor : entries[targetIndex].absPath;
    const auto anchor = std::ranges::find(entries, *m_selectionAnchor, &FileEntry::absPath);
    if (anchor != entries.end()) {
      const auto anchorIndex = static_cast<std::size_t>(anchor - entries.begin());
      const auto first = std::min(anchorIndex, targetIndex);
      const auto last = std::max(anchorIndex, targetIndex);
      if (!keepExisting)
        m_selectedPaths.clear();
      for (auto idx = first; idx <= last; ++idx)
        m_selectedPaths.insert(entries[idx].absPath.string());
    } else if (!keepExisting) {
      m_selectedPaths = {entries[targetIndex].absPath.string()};
      m_selectionAnchor = entries[targetIndex].absPath;
    } else {
      m_selectedPaths.insert(entries[targetIndex].absPath.string());
    }
    m_selectedPath = entries[targetIndex].absPath;
  }

  void BrowserTab::moveSelectionFocus(const std::filesystem::path& path) { m_selectedPath = path; }

  void BrowserTab::renameSelectedPath(
      const std::filesystem::path& oldPath,
      const std::filesystem::path& newPath
  ) {
    if (m_selectedPath == oldPath)
      m_selectedPath = newPath;
    if (m_selectionAnchor == oldPath)
      m_selectionAnchor = newPath;
    patternSelection.renamePath(oldPath.string(), newPath.string());
    if (m_selectedPaths.erase(oldPath.string()))
      m_selectedPaths.insert(newPath.string());
  }

  void BrowserTab::eraseSelectedPath(const std::filesystem::path& path) {
    if (m_selectedPath == path)
      m_selectedPath.reset();
    m_selectedPaths.erase(path.string());
    if (m_selectionAnchor == path)
      m_selectionAnchor.reset();
  }

  void BrowserTab::reconcileSelectionWithEntries() {
    if (!m_selectedPaths.empty()) {
      const auto selected = selectedPathsOrdered();
      m_selectedPaths = std::unordered_set<std::string>(selected.begin(), selected.end());
    }
    if (m_selectedPath
        && std::ranges::find(session.entries(), *m_selectedPath, &FileEntry::absPath)
            == session.entries().end()) {
      m_selectedPath.reset();
    }
    if (m_selectionAnchor
        && std::ranges::find(session.entries(), *m_selectionAnchor, &FileEntry::absPath)
            == session.entries().end()) {
      m_selectionAnchor.reset();
    }
  }

  void BrowserTab::saveBrowsingSelection() {
    m_browsingSelection = BrowsingSelection{
        std::move(m_selectedPath),
        std::move(m_selectedPaths),
        std::move(m_selectionAnchor),
    };
  }

  bool BrowserTab::restoreBrowsingSelection() {
    if (!m_browsingSelection)
      return false;
    m_selectedPath = std::move(m_browsingSelection->path);
    m_selectedPaths = std::move(m_browsingSelection->paths);
    m_selectionAnchor = std::move(m_browsingSelection->anchor);
    m_browsingSelection.reset();
    return true;
  }

  void BrowserTab::clearBrowsingSelection() { m_browsingSelection.reset(); }

  void BrowserTab::cancelStatusFreeSpaceQuery() {
    ++m_statusFreeSpaceGeneration;
    if (m_statusFreeSpaceCancellable != nullptr) {
      g_cancellable_cancel(m_statusFreeSpaceCancellable);
      g_clear_object(&m_statusFreeSpaceCancellable);
    }
    if (m_statusFreeSpaceAdminReqId != kInvalidAdminRequestId && adminSession.isActive()) {
      (void)adminSession.cancelRequestAsync(
          std::exchange(m_statusFreeSpaceAdminReqId, kInvalidAdminRequestId)
      );
    } else {
      m_statusFreeSpaceAdminReqId = kInvalidAdminRequestId;
    }
    m_statusFreeSpacePath.clear();
    m_statusFreeSpaceBytes.reset();
  }

  void BrowserTab::queryStatusFreeSpaceAsync(const std::filesystem::path& path) {
    cancelStatusFreeSpaceQuery();
    if (session.browsingArchive() || path.empty() || isTrashTabPath(path))
      return;
    const auto generation = m_statusFreeSpaceGeneration;
    m_statusFreeSpacePath = path;
    std::weak_ptr<bool> weakAlive = alive;
    if (m_freeSpaceQueryHook) {
      auto complete = [this, weakAlive, generation, path](std::optional<std::uint64_t> freeBytes) {
        const auto locked = weakAlive.lock();
        if (!locked
            || !*locked
            || m_statusFreeSpaceGeneration != generation
            || session.path() != path)
          return;
        m_statusFreeSpaceBytes = freeBytes;
        if (m_onStatusInfoChanged)
          m_onStatusInfoChanged(id);
      };
      if (m_freeSpaceQueryHook(path, std::move(complete)))
        return;
    }

    if (hasActiveAdminSession() && !session.usesUserMount()) {
      m_statusFreeSpaceAdminReqId = adminSession.statVfsAsync(
          path,
          [this,
           weakAlive,
           generation,
           path](bool ok, const AdminStatVfsRecord& rec, AdminStatusCode, const std::string&) {
            const auto locked = weakAlive.lock();
            if (!locked
                || !*locked
                || m_statusFreeSpaceGeneration != generation
                || session.path() != path)
              return;
            m_statusFreeSpaceAdminReqId = kInvalidAdminRequestId;
            if (ok)
              m_statusFreeSpaceBytes = rec.freeBytes != 0 ? rec.freeBytes : rec.availableBytes;
            else
              m_statusFreeSpaceBytes.reset();
            if (m_onStatusInfoChanged)
              m_onStatusInfoChanged(id);
          }
      );
      return;
    }

    struct FreeSpaceRequest {
      BrowserTab* tab;
      std::weak_ptr<bool> alive;
      std::uint64_t generation;
      std::filesystem::path path;
    };
    m_statusFreeSpaceCancellable = g_cancellable_new();
    GFile* file = g_file_new_for_path(path.c_str());
    g_file_query_filesystem_info_async(
        file,
        G_FILE_ATTRIBUTE_FILESYSTEM_FREE,
        G_PRIORITY_DEFAULT,
        m_statusFreeSpaceCancellable,
        [](GObject* source, GAsyncResult* result, gpointer data) {
          std::unique_ptr<FreeSpaceRequest> req(static_cast<FreeSpaceRequest*>(data));
          GError* error = nullptr;
          GFileInfo* info = g_file_query_filesystem_info_finish(G_FILE(source), result, &error);
          const bool cancelled = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED) != FALSE;
          g_clear_error(&error);
          const auto locked = req->alive.lock();
          if (cancelled
              || !locked
              || !*locked
              || req->tab->m_statusFreeSpaceGeneration != req->generation
              || req->tab->session.path() != req->path) {
            g_clear_object(&info);
            return;
          }
          std::optional<std::uint64_t> freeBytes;
          if (info != nullptr && g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE))
            freeBytes = g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE);
          g_clear_object(&info);
          req->tab->m_statusFreeSpaceBytes = freeBytes;
          if (req->tab->m_onStatusInfoChanged)
            req->tab->m_onStatusInfoChanged(req->tab->id);
        },
        new FreeSpaceRequest{this, weakAlive, generation, path}
    );
    g_object_unref(file);
  }

  void BrowserTab::cancelSelectionInfoQuery() {
    ++m_selectionInfoGeneration;
    if (m_selectionInfoCancellable != nullptr) {
      g_cancellable_cancel(m_selectionInfoCancellable);
      g_clear_object(&m_selectionInfoCancellable);
    }
    if (m_selectionInfoAdminReqId != kInvalidAdminRequestId && adminSession.isActive()) {
      (void)adminSession.cancelRequestAsync(
          std::exchange(m_selectionInfoAdminReqId, kInvalidAdminRequestId)
      );
    } else {
      m_selectionInfoAdminReqId = kInvalidAdminRequestId;
    }
    m_selectionInfoPendingPath.clear();
    m_selectionInfo.reset();
  }

  void BrowserTab::querySelectionInfoAsync(const std::filesystem::path& path) {
    cancelSelectionInfoQuery();
    if (session.browsingArchive() || path.empty())
      return;
    const auto generation = m_selectionInfoGeneration;
    m_selectionInfoPendingPath = path;
    std::weak_ptr<bool> weakAlive = alive;
    if (m_selectionInfoQueryHook) {
      auto complete = [this, weakAlive, generation, path](std::optional<SelectionInfo> info) {
        const auto locked = weakAlive.lock();
        if (!locked
            || !*locked
            || m_selectionInfoGeneration != generation
            || m_selectedPaths.size() != 1
            || *m_selectedPaths.begin() != path.string()) {
          return;
        }
        m_selectionInfo = std::move(info);
        if (m_onStatusInfoChanged)
          m_onStatusInfoChanged(id);
      };
      if (m_selectionInfoQueryHook(path, std::move(complete)))
        return;
    }

    if (hasActiveAdminSession() && !session.usesUserMount()) {
      m_selectionInfoAdminReqId = adminSession.statInfoAsync(
          path,
          false,
          [this,
           weakAlive,
           generation,
           path](bool ok, const AdminStatRecord& rec, AdminStatusCode, const std::string&) {
            const auto locked = weakAlive.lock();
            if (!locked
                || !*locked
                || m_selectionInfoGeneration != generation
                || m_selectedPaths.size() != 1
                || *m_selectedPaths.begin() != path.string()) {
              return;
            }
            m_selectionInfoAdminReqId = kInvalidAdminRequestId;
            if (!ok || !rec.exists)
              return;
            std::string mime = rec.contentType;
            if (mime.empty() && !rec.isDir) {
              if (gchar* guessed =
                      g_content_type_guess(path.filename().c_str(), nullptr, 0, nullptr)) {
                mime = guessed;
                g_free(guessed);
              }
            }
            gchar* typeName = mime.empty() ? nullptr : g_content_type_get_description(mime.c_str());
            std::string description;
            if (rec.isSymlink && rec.brokenSymlink) {
              description = "Broken symbolic link";
            } else if (rec.isDir) {
              description = "Folder";
            } else if (typeName != nullptr) {
              description = typeName;
            } else {
              description = "File";
            }
            g_free(typeName);
            if (rec.isSymlink)
              description += " (symbolic link)";
            m_selectionInfo = SelectionInfo{
                .path = path,
                .type = std::move(description),
                .target = rec.symlinkTarget,
                .symlink = rec.isSymlink,
                .hasSize = rec.hasSize,
                .size = rec.size,
            };
            if (m_onStatusInfoChanged)
              m_onStatusInfoChanged(id);
          }
      );
      return;
    }

    struct SelectionInfoRequest {
      BrowserTab* tab;
      std::weak_ptr<bool> alive;
      std::uint64_t generation;
      std::filesystem::path path;
      std::shared_ptr<GCancellable> cancel;
      bool useFastType;
      bool symlink = false;
      std::string target;
      bool hasSize = false;
      std::uint64_t size = 0;
    };
    auto cancel = std::shared_ptr<GCancellable>(g_cancellable_new(), g_object_unref);
    m_selectionInfoCancellable = G_CANCELLABLE(g_object_ref(cancel.get()));
    GFile* file =
        isTrashTabPath(path) ? g_file_new_for_uri(path.c_str()) : g_file_new_for_path(path.c_str());
    const bool useFastType = session.search().active();
    const char* attributes = useFastType ? "standard::type,standard::is-symlink,standard::symlink-"
                                           "target,standard::fast-content-type,standard::size"
                                         : "standard::type,standard::is-symlink,standard::symlink-"
                                           "target,standard::content-type,standard::size";
    auto* initialReq =
        new SelectionInfoRequest{this, weakAlive, generation, path, std::move(cancel), useFastType};
    g_file_query_info_async(
        file,
        attributes,
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
        G_PRIORITY_DEFAULT,
        initialReq->cancel.get(),
        [](GObject* source, GAsyncResult* result, gpointer data) {
          std::unique_ptr<SelectionInfoRequest> req(static_cast<SelectionInfoRequest*>(data));
          GError* error = nullptr;
          GFileInfo* info = g_file_query_info_finish(G_FILE(source), result, &error);
          const bool cancelled = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED) != FALSE;
          g_clear_error(&error);
          const auto locked = req->alive.lock();
          if (cancelled
              || !locked
              || !*locked
              || req->tab->m_selectionInfoGeneration != req->generation
              || req->tab->m_selectedPaths.size() != 1
              || *req->tab->m_selectedPaths.begin() != req->path.string()) {
            g_clear_object(&info);
            return;
          }
          const bool symlink = info != nullptr
              && g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_IS_SYMLINK)
              && g_file_info_get_is_symlink(info);
          if (info != nullptr && g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_SIZE)) {
            const auto fileType = gFileInfoTypeOrUnknown(info);
            if (symlink || fileType == G_FILE_TYPE_REGULAR) {
              req->hasSize = true;
              req->size = static_cast<std::uint64_t>(g_file_info_get_size(info));
            }
          }
          if (!symlink) {
            std::string description = "File";
            if (info != nullptr) {
              const char* contentType = g_file_info_get_attribute_string(
                  info,
                  req->useFastType ? G_FILE_ATTRIBUTE_STANDARD_FAST_CONTENT_TYPE
                                   : G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE
              );
              gchar* typeName =
                  contentType == nullptr ? nullptr : g_content_type_get_description(contentType);
              description = gFileInfoTypeOrUnknown(info) == G_FILE_TYPE_DIRECTORY ? "Folder"
                  : typeName != nullptr                                           ? typeName
                                                                                  : "File";
              g_free(typeName);
            }
            g_clear_object(&info);
            req->tab->m_selectionInfo = SelectionInfo{
                .path = req->path,
                .type = std::move(description),
                .target = {},
                .symlink = false,
                .hasSize = req->hasSize,
                .size = req->size,
            };
            if (req->tab->m_onStatusInfoChanged)
              req->tab->m_onStatusInfoChanged(req->tab->id);
            return;
          }

          req->symlink = true;
          if (const char* value = g_file_info_get_symlink_target(info);
              value != nullptr && *value != '\0') {
            const std::filesystem::path raw(value);
            req->target = (raw.is_absolute() ? raw : req->path.parent_path() / raw)
                              .lexically_normal()
                              .string();
          }
          g_clear_object(&info);
          auto* followReq = req.release();
          g_file_query_info_async(
              G_FILE(source),
              followReq->useFastType ? "standard::type,standard::fast-content-type"
                                     : "standard::type,standard::content-type",
              G_FILE_QUERY_INFO_NONE,
              G_PRIORITY_DEFAULT,
              followReq->cancel.get(),
              [](GObject* followSource, GAsyncResult* followResult, gpointer followData) {
                std::unique_ptr<SelectionInfoRequest> follow(
                    static_cast<SelectionInfoRequest*>(followData)
                );
                GError* followError = nullptr;
                GFileInfo* targetInfo =
                    g_file_query_info_finish(G_FILE(followSource), followResult, &followError);
                const bool followCancelled =
                    g_error_matches(followError, G_IO_ERROR, G_IO_ERROR_CANCELLED) != FALSE;
                g_clear_error(&followError);
                const auto followLocked = follow->alive.lock();
                if (followCancelled
                    || !followLocked
                    || !*followLocked
                    || follow->tab->m_selectionInfoGeneration != follow->generation
                    || follow->tab->m_selectedPaths.size() != 1
                    || *follow->tab->m_selectedPaths.begin() != follow->path.string()) {
                  g_clear_object(&targetInfo);
                  return;
                }
                const bool broken = targetInfo == nullptr
                    || gFileInfoTypeOrUnknown(targetInfo) == G_FILE_TYPE_SYMBOLIC_LINK;
                std::string description = broken ? "Broken symbolic link" : "File";
                if (targetInfo != nullptr && !broken) {
                  const char* contentType = g_file_info_get_attribute_string(
                      targetInfo,
                      follow->useFastType ? G_FILE_ATTRIBUTE_STANDARD_FAST_CONTENT_TYPE
                                          : G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE
                  );
                  gchar* typeName = contentType == nullptr
                      ? nullptr
                      : g_content_type_get_description(contentType);
                  description = gFileInfoTypeOrUnknown(targetInfo) == G_FILE_TYPE_DIRECTORY
                      ? "Folder"
                      : typeName != nullptr ? typeName
                                            : "File";
                  g_free(typeName);
                }
                g_clear_object(&targetInfo);
                description += " (symbolic link)";
                follow->tab->m_selectionInfo = SelectionInfo{
                    .path = follow->path,
                    .type = std::move(description),
                    .target = std::move(follow->target),
                    .symlink = true,
                    .hasSize = follow->hasSize,
                    .size = follow->size,
                };
                if (follow->tab->m_onStatusInfoChanged)
                  follow->tab->m_onStatusInfoChanged(follow->tab->id);
              },
              followReq
          );
        },
        initialReq
    );
    g_object_unref(file);
  }

  std::optional<FileOperationManager::AdminOperationContext>
  adminOperationContext(BrowserTab* tab) {
    if (!tab)
      return std::nullopt;
    return FileOperationManager::AdminOperationContext{
        {tab->id,
         tab->adminSession.sessionGeneration(),
         tab->session.navigationGeneration(),
         tab->session.path()},
        tab->adminSession,
        tab->hasActiveAdminSession(),
        tab->capabilities().canMutate
    };
  }

} // namespace filemanager

#include "filemanager/operations/file_operation_engine.h"

#include "filemanager/admin/protected_file_operations.h"
#include "filemanager/checksum/checksum.h"
#include "filemanager/gio_file_size.h"
#include "filemanager/interaction/file_interaction.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <glib/gstdio.h>
#include <limits>
#include <map>
#include <ranges>
#include <sys/stat.h>
#include <unistd.h>

namespace filemanager::file_operation_engine {
  namespace {
    ConflictItemMetadata queryConflictItem(GFile* file, GFileType type, GCancellable* cancellable) {
      ConflictItemMetadata item{.type = type};
      GFileInfo* info = g_file_query_info(
          file,
          "standard::size,standard::content-type,time::modified",
          G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
          cancellable,
          nullptr
      );
      if (info != nullptr) {
        item.inspected = true;
        if (const char* contentType = g_file_info_get_content_type(info))
          item.contentType = contentType;
        if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_SIZE))
          item.size = g_file_info_get_size(info);
        if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_TIME_MODIFIED))
          item.modified = g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_TIME_MODIFIED);
        g_object_unref(info);
      }
      return item;
    }

    bool isCopy(Kind kind) { return kind == Kind::Copy || kind == Kind::Duplicate; }
    bool isTransfer(Kind kind) { return isCopy(kind) || kind == Kind::Move; }

    std::uint64_t saturatingAdd(std::uint64_t a, std::uint64_t b) noexcept {
      constexpr auto kMax = std::numeric_limits<std::uint64_t>::max();
      return a > kMax - b ? kMax : a + b;
    }

    std::uint64_t requiredDestinationBytes(
        const Request& request,
        std::size_t currentIndex,
        const std::vector<TransferMeasure>& measures,
        const std::vector<std::string>& destinationParents,
        const std::filesystem::path& targetDir,
        bool replaceExisting
    ) {
      std::uint64_t required = currentIndex < measures.size() ? measures[currentIndex].bytes : 0;
      if (replaceExisting)
        return required;
      struct stat targetDirStat{};
      if (::stat(targetDir.c_str(), &targetDirStat) != 0)
        return required;

      const std::size_t limit = std::min(request.sources.size(), measures.size());
      for (std::size_t j = currentIndex + 1; j < limit; ++j) {
        std::filesystem::path planned;
        std::filesystem::path parent;
        if (j < request.retryTargets.size() && request.kind != Kind::Duplicate) {
          planned = request.retryTargets[j];
          parent = planned.parent_path();
        } else {
          parent = j < request.retryTargets.size()
              ? std::filesystem::path(request.retryTargets[j]).parent_path()
              : std::filesystem::path(destinationParents[j]);
          planned = parent / std::filesystem::path(request.sources[j]).filename();
        }
        struct stat parentStat{};
        if (::stat(parent.c_str(), &parentStat) != 0 || parentStat.st_dev != targetDirStat.st_dev)
          continue;

        if (request.kind == Kind::Duplicate) {
          required = saturatingAdd(required, measures[j].bytes);
          continue;
        }
        struct stat dstStat{};
        if (::lstat(planned.c_str(), &dstStat) == 0 || errno != ENOENT)
          continue;
        if (request.kind == Kind::Copy) {
          required = saturatingAdd(required, measures[j].bytes);
        } else if (request.kind == Kind::Move) {
          struct stat srcStat{};
          if (::lstat(request.sources[j].c_str(), &srcStat) == 0
              && srcStat.st_dev != targetDirStat.st_dev)
            required = saturatingAdd(required, measures[j].bytes);
        }
      }
      return required;
    }

    std::string numberedName(
        const std::string& stem,
        const std::string& extension,
        unsigned suffix,
        bool copyStyle
    ) {
      if (!copyStyle)
        return stem + (suffix == 1 ? std::string{} : "-" + std::to_string(suffix)) + extension;
      return stem
          + " (copy"
          + (suffix == 1 ? std::string{} : " " + std::to_string(suffix))
          + ")"
          + extension;
    }

    std::string duplicatePath(const std::filesystem::path& path, bool directory, unsigned suffix) {
      const auto name = path.filename();
      const auto stem = directory ? name.string() : name.stem().string();
      const auto extension = directory ? std::string{} : name.extension().string();
      return (path.parent_path() / numberedName(stem, extension, suffix, true)).string();
    }

    bool
    isSameOrDescendant(const std::filesystem::path& parent, const std::filesystem::path& child) {
      std::error_code ec;
      auto p = std::filesystem::weakly_canonical(parent, ec);
      if (ec)
        return true;
      auto c = std::filesystem::weakly_canonical(child, ec);
      if (ec)
        return true;
      auto pi = p.begin();
      auto ci = c.begin();
      for (; pi != p.end(); ++pi, ++ci)
        if (ci == c.end() || *pi != *ci)
          return false;
      return true;
    }

    void ensureWritableDirectoriesForCleanup(const std::string& path) {
      int fd = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      if (fd < 0) {
        if (errno == EACCES) {
          struct stat state{};
          if (lstat(path.c_str(), &state) == 0 && S_ISDIR(state.st_mode))
            (void)chmod(path.c_str(), (state.st_mode & 07777) | S_IRWXU);
          fd = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        }
        if (fd < 0)
          return;
      }
      struct stat state{};
      if (fstat(fd, &state) != 0 || !S_ISDIR(state.st_mode)) {
        close(fd);
        return;
      }
      if ((state.st_mode & S_IRWXU) != S_IRWXU)
        (void)fchmod(fd, (state.st_mode & 07777) | S_IRWXU);
      DIR* dir = fdopendir(fd);
      if (dir == nullptr) {
        close(fd);
        return;
      }
      while (struct dirent* entry = readdir(dir)) {
        if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0)
          continue;
        ensureWritableDirectoriesForCleanup(path + "/" + entry->d_name);
      }
      closedir(dir);
    }

    using ReplaceTargetSnapshot = fs_compat::EntryIdentity;

    std::optional<ReplaceTargetSnapshot> queryReplaceTargetSnapshot(const char* targetPath) {
      return fs_compat::queryEntryIdentity(targetPath);
    }

    bool allocateReplacementBackup(
        GFile* target,
        const std::optional<ReplaceTargetSnapshot>& expected,
        std::optional<fs_compat::ReplacementBackup>& backup,
        std::string& message,
        GError** error
    ) {
      g_autofree char* targetPath = g_file_get_path(target);
      if (targetPath == nullptr) {
        g_set_error_literal(
            error,
            G_IO_ERROR,
            G_IO_ERROR_NOT_SUPPORTED,
            "Replacement requires a local path."
        );
        return false;
      }
      return fs_compat::allocateReplacementBackup(targetPath, expected, backup, message, error);
    }

    constexpr std::size_t kMaxUndoTemplateBytes = 1024ULL * 1024ULL;

    struct ScopedFd {
      int fd = -1;
      ~ScopedFd() {
        if (fd >= 0)
          close(fd);
      }
    };

    bool readBoundedTemplateFile(
        const std::string& path,
        std::size_t maxBytes,
        std::vector<std::uint8_t>& out,
        bool& exceededLimit,
        ScopedFd& source,
        std::string& pinnedPath,
        GCancellable* cancellable,
        GError** error
    ) {
      out.clear();
      exceededLimit = false;
      if (g_cancellable_set_error_if_cancelled(cancellable, error))
        return false;
      const auto ioError = [&](const char* action, int savedErrno) {
        if (!g_cancellable_set_error_if_cancelled(cancellable, error))
          g_set_error(
              error,
              G_IO_ERROR,
              g_io_error_from_errno(savedErrno),
              "%s: %s",
              action,
              g_strerror(savedErrno)
          );
        return false;
      };

      // Pin and inspect the resolved inode without opening a FIFO or device for I/O.
      source.fd = open(path.c_str(), O_PATH | O_CLOEXEC);
      if (source.fd < 0)
        return ioError("Could not open template source", errno);
      struct stat state{};
      if (fstat(source.fd, &state) != 0)
        return ioError("Could not inspect template source", errno);
      if (g_cancellable_set_error_if_cancelled(cancellable, error))
        return false;
      if (!S_ISREG(state.st_mode)) {
        g_set_error_literal(
            error,
            G_IO_ERROR,
            S_ISDIR(state.st_mode) ? G_IO_ERROR_IS_DIRECTORY : G_IO_ERROR_NOT_SUPPORTED,
            "Template source must be a regular file."
        );
        return false;
      }

      pinnedPath = "/proc/self/fd/" + std::to_string(source.fd);
      ScopedFd input{open(pinnedPath.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC)};
      if (input.fd < 0)
        return ioError("Could not open template source for reading", errno);
      std::array<std::uint8_t, 16384> buffer{};
      while (true) {
        if (g_cancellable_set_error_if_cancelled(cancellable, error))
          return false;
        const ssize_t count = read(input.fd, buffer.data(), buffer.size());
        if (count < 0) {
          if (errno == EINTR)
            continue;
          return ioError("Could not read template source", errno);
        }
        if (count == 0)
          return g_close(std::exchange(input.fd, -1), error);
        if (out.size() + static_cast<std::size_t>(count) > maxBytes) {
          exceededLimit = true;
          out.clear();
          return true;
        }
        out.insert(out.end(), buffer.begin(), buffer.begin() + count);
      }
    }

  } // namespace

  void FileTransferPauseState::pause() {
    std::scoped_lock lock(m_mutex);
    m_requested = true;
  }
  void FileTransferPauseState::resume() {
    std::scoped_lock lock(m_mutex);
    m_requested = false;
    m_changed.notify_all();
  }
  void FileTransferPauseState::cancel() {
    std::scoped_lock lock(m_mutex);
    m_cancelled = true;
    m_changed.notify_all();
  }
  bool FileTransferPauseState::requested() const {
    std::scoped_lock lock(m_mutex);
    return m_requested;
  }
  std::chrono::steady_clock::duration FileTransferPauseState::pausedTime() const {
    std::scoped_lock lock(m_mutex);
    return m_pausedTime;
  }
  bool FileTransferPauseState::checkpoint(
      GCancellable* cancellable,
      const std::function<void(bool)>& acknowledge
  ) {
    std::unique_lock lock(m_mutex);
    if (m_requested && !m_cancelled && !g_cancellable_is_cancelled(cancellable)) {
      const auto started = std::chrono::steady_clock::now();
      lock.unlock();
      if (acknowledge)
        acknowledge(true);
      lock.lock();
      m_changed.wait(lock, [&] {
        return !m_requested || m_cancelled || g_cancellable_is_cancelled(cancellable);
      });
      m_pausedTime += std::chrono::steady_clock::now() - started;
      lock.unlock();
      if (acknowledge)
        acknowledge(false);
      lock.lock();
    }
    return !m_cancelled && !g_cancellable_is_cancelled(cancellable);
  }

  bool
  measureTree(GFile* file, GCancellable* cancellable, TransferMeasure& measure, GError** error) {
    GFileInfo* info = g_file_query_info(
        file,
        G_FILE_ATTRIBUTE_STANDARD_TYPE "," G_FILE_ATTRIBUTE_STANDARD_SIZE,
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
        cancellable,
        error
    );
    if (info == nullptr)
      return false;
    const auto type = g_file_info_get_file_type(info);
    if (type != G_FILE_TYPE_DIRECTORY) {
      const auto size = gioFileSize(info).value_or(0);
      if (size > std::numeric_limits<std::uint64_t>::max() - measure.bytes) {
        g_set_error_literal(
            error,
            G_IO_ERROR,
            G_IO_ERROR_FAILED,
            "Transfer size exceeds the supported range"
        );
        g_object_unref(info);
        return false;
      }
      measure.bytes += size;
      ++measure.items;
      g_object_unref(info);
      return true;
    }
    g_object_unref(info);
    GFileEnumerator* entries = g_file_enumerate_children(
        file,
        G_FILE_ATTRIBUTE_STANDARD_NAME,
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
        cancellable,
        error
    );
    if (entries == nullptr)
      return false;
    while (GFileInfo* child = g_file_enumerator_next_file(entries, cancellable, error)) {
      GFile* next = g_file_get_child(file, g_file_info_get_name(child));
      const bool ok = measureTree(next, cancellable, measure, error);
      g_object_unref(next);
      g_object_unref(child);
      if (!ok) {
        g_object_unref(entries);
        return false;
      }
    }
    const bool ok = error == nullptr || *error == nullptr;
    g_object_unref(entries);
    return ok;
  }

  void publishProgress(TransferProgress& context, std::uint64_t currentBytes, bool force) {
    const auto now = std::chrono::steady_clock::now();
    const auto paused =
        context.pause ? context.pause->pausedTime() : std::chrono::steady_clock::duration{};
    const auto activeElapsed = now - context.lastReport - (paused - context.reportedPause);
    if (!force && activeElapsed < std::chrono::milliseconds(100))
      return;
    const std::uint64_t total = std::max(context.progressedBytes, context.baseBytes + currentBytes);
    const double seconds = std::chrono::duration<double>(activeElapsed).count();
    const std::uint64_t speed = seconds > 0.0 && total >= context.lastBytes
        ? static_cast<std::uint64_t>(static_cast<double>(total - context.lastBytes) / seconds)
        : 0;
    context.lastReport = now;
    context.reportedPause = paused;
    context.lastBytes = total;
    if (context.callbacks.report)
      context.callbacks
          .report(total, context.totalBytes, context.completedItems, context.totalItems, speed);
    context.progressedBytes = total;
  }

  bool transferCheckpoint(TransferProgress* progress, std::uint64_t currentBytes) {
    if (!progress || !progress->pause)
      return true;
    if (progress->callbacks.boundary)
      progress->callbacks.boundary(progress->baseBytes + currentBytes);
    if (progress->pause->requested())
      publishProgress(*progress, currentBytes, true);
    return progress->pause->checkpoint(progress->cancellable, progress->callbacks.acknowledgePause);
  }

  bool removeTree(GFile* file, GCancellable* cancellable, GError** error, bool* mutated) {
    if (cancellable != nullptr && g_cancellable_set_error_if_cancelled(cancellable, error))
      return false;
    GFileInfo* info = g_file_query_info(
        file,
        G_FILE_ATTRIBUTE_STANDARD_TYPE,
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
        cancellable,
        error
    );
    if (info == nullptr)
      return false;
    const auto type = g_file_info_get_file_type(info);
    g_object_unref(info);
    if (type == G_FILE_TYPE_DIRECTORY) {
      GFileEnumerator* entries = g_file_enumerate_children(
          file,
          G_FILE_ATTRIBUTE_STANDARD_NAME,
          G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
          cancellable,
          error
      );
      if (entries == nullptr)
        return false;
      while (GFileInfo* child = g_file_enumerator_next_file(entries, cancellable, error)) {
        const char* name = g_file_info_get_name(child);
        GFile* childFile = g_file_get_child(file, name);
        const bool ok = removeTree(childFile, cancellable, error, mutated);
        g_object_unref(childFile);
        g_object_unref(child);
        if (!ok) {
          g_object_unref(entries);
          return false;
        }
      }
      if (error != nullptr && *error != nullptr) {
        g_object_unref(entries);
        return false;
      }
      g_object_unref(entries);
    }
    if (fs_compat::removeEntryHookActive()) {
      if (g_autofree char* path = g_file_get_path(file); path != nullptr) {
        if (const int injectedErrno = fs_compat::invokeRemoveEntryHook(path); injectedErrno != 0) {
          g_set_error_literal(
              error,
              G_IO_ERROR,
              g_io_error_from_errno(injectedErrno),
              g_strerror(injectedErrno)
          );
          return false;
        }
      }
    }
    const bool removed = g_file_delete(file, cancellable, error);
    if (removed && mutated)
      *mutated = true;
    return removed;
  }

  bool entryExistsNoFollow(GFile* file) {
    if (file == nullptr)
      return false;
    GFileInfo* info = g_file_query_info(
        file,
        G_FILE_ATTRIBUTE_STANDARD_TYPE,
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
        nullptr,
        nullptr
    );
    if (info == nullptr)
      return false;
    g_object_unref(info);
    return true;
  }

  void cleanupStagedTree(GFile* file) {
    if (file == nullptr)
      return;
    if (g_autofree char* path = g_file_get_path(file); path != nullptr)
      ensureWritableDirectoriesForCleanup(path);
    GError* cleanupError = nullptr;
    removeTree(file, nullptr, &cleanupError);
    g_clear_error(&cleanupError);
  }

  fs_compat::EntryIdentity toCompatIdentity(const Revision& rev) {
    return {
        .device = rev.device,
        .inode = rev.inode,
        .mode = rev.mode,
        .links = rev.links,
    };
  }

  bool reject(GError** error, const char* message) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, message);
    return false;
  }

  void setErrorFromPublishOutcome(const fs_compat::PublishOutcome& outcome, GError** error) {
    if (error == nullptr)
      return;
    const int err = outcome.savedErrno ? outcome.savedErrno : EIO;
    const GIOErrorEnum code = err == EXDEV ? G_IO_ERROR_NOT_SUPPORTED : g_io_error_from_errno(err);
    const char* msg = outcome.message.empty() ? g_strerror(err) : outcome.message.c_str();
    g_set_error_literal(error, G_IO_ERROR, code, msg);
  }

  namespace {
    bool applyTransferMetadata(
        GFile* destination,
        GFileInfo* sourceInfo,
        CopyMetadata metadata,
        GError** error
    ) {
      g_autofree char* path = g_file_get_path(destination);
      if (path == nullptr)
        return reject(error, "Transfer metadata requires a local destination.");

      struct stat state{};
      const auto failMetadata = [&] {
        const int saved = errno;
        g_set_error(
            error,
            G_IO_ERROR,
            g_io_error_from_errno(saved),
            "Could not set transfer metadata: %s",
            g_strerror(saved)
        );
        return false;
      };
      if (lstat(path, &state) != 0)
        return failMetadata();

      constexpr mode_t permissions = S_IRWXU | S_IRWXG | S_IRWXO | S_ISUID | S_ISGID | S_ISVTX;
      if (metadata == CopyMetadata::Copy) {
        // A new file keeps its ordinary access bits without inheriting set-ID.
        constexpr mode_t setId = S_ISUID | S_ISGID;
        if (!S_ISREG(state.st_mode) || (state.st_mode & setId) == 0)
          return true;
        if (chmod(path, state.st_mode & permissions & ~setId) != 0 || lstat(path, &state) != 0)
          return failMetadata();
        return (state.st_mode & setId) == 0
            || reject(error, "Could not clear set-ID permissions on the copied file.");
      }

      const auto uid = g_file_info_get_attribute_uint32(sourceInfo, G_FILE_ATTRIBUTE_UNIX_UID);
      const auto gid = g_file_info_get_attribute_uint32(sourceInfo, G_FILE_ATTRIBUTE_UNIX_GID);
      const auto mode =
          g_file_info_get_attribute_uint32(sourceInfo, G_FILE_ATTRIBUTE_UNIX_MODE) & permissions;
      // Re-read the mode after changing ownership because lchown can clear set-ID bits.
      if ((state.st_uid != uid || state.st_gid != gid)
          && (lchown(path, uid, gid) != 0 || lstat(path, &state) != 0))
        return failMetadata();

      if (!S_ISLNK(state.st_mode)
          && (state.st_mode & permissions) != mode
          && chmod(path, mode) != 0)
        return failMetadata();
      if (lstat(path, &state) != 0)
        return failMetadata();
      if (state.st_uid != uid || state.st_gid != gid || (state.st_mode & permissions) != mode)
        return reject(
            error,
            "The destination filesystem could not preserve the moved item's owner, group or mode."
        );
      return true;
    }
  } // namespace

  namespace {
    namespace hashes = nythera::util::checksum;

    Revision revisionFromStat(const struct stat& state) {
      return {
          state.st_dev,
          state.st_ino,
          state.st_nlink,
          state.st_mode,
          state.st_size,
          {state.st_mtim.tv_sec, state.st_mtim.tv_nsec},
          {state.st_ctim.tv_sec, state.st_ctim.tv_nsec}
      };
    }

    struct TransferVerification {
      struct Snapshot {
        std::string source;
        std::string destination;
        Revision revision;
      };

      std::optional<hashes::Algorithm> algorithm;
      std::vector<VerificationResult>& results;
      std::vector<Snapshot> snapshots;
      struct StagedSnapshot {
        std::string path;
        std::string source;
        std::string destination;
        Revision revision;
      };
      std::vector<StagedSnapshot> stagedFiles;

      bool fail(VerificationResult entry, GError** error) const {
        if (error && *error && g_error_matches(*error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
          entry.outcome = VerificationOutcome::Cancelled;
        if (error && *error)
          entry.detail = (*error)->message;
        if (entry.detail.empty())
          entry.detail = verificationOutcomeText(entry.outcome);
        if (!error || !*error)
          g_set_error_literal(
              error,
              G_IO_ERROR,
              entry.outcome == VerificationOutcome::Cancelled ? G_IO_ERROR_CANCELLED
                                                              : G_IO_ERROR_FAILED,
              entry.detail.c_str()
          );
        results.push_back(std::move(entry));
        return false;
      }

      bool checkSources(GError** error) const {
        for (const auto& entry : snapshots) {
          if (revision(entry.source) != entry.revision)
            return fail(
                {VerificationOutcome::SourceModified, entry.source, entry.destination},
                error
            );
        }
        return true;
      }

      bool checkStagedFiles(GError** error) const {
        for (const auto& entry : stagedFiles) {
          if (revision(entry.path) != entry.revision)
            return fail(
                {.outcome = VerificationOutcome::Error,
                 .source = entry.source,
                 .destination = entry.destination,
                 .detail = "Staged file changed after verification."},
                error
            );
        }
        return true;
      }

      bool removeSources(GCancellable* cancellable, GError** error, bool& mutated) const {
        // Only remove entries observed during staging. A file added while cleanup
        // is in flight leaves its directory nonempty and remains at the source.
        std::map<FileIdentity, Revision> remainingLinks;
        for (const auto& entry : std::views::reverse(snapshots)) {
          if (g_cancellable_set_error_if_cancelled(cancellable, error))
            return false;
          if (const int injected = fs_compat::invokeRemoveEntryHook(entry.source.c_str());
              injected != 0) {
            g_set_error_literal(
                error,
                G_IO_ERROR,
                g_io_error_from_errno(injected),
                g_strerror(injected)
            );
            return false;
          }
          const FileIdentity identity{entry.revision.device, entry.revision.inode};
          const auto current = revision(entry.source);
          const bool directory = S_ISDIR(entry.revision.mode);
          const auto updated = remainingLinks.find(identity);
          const auto& expected = updated == remainingLinks.end() ? entry.revision : updated->second;
          const bool matches = directory ? current
                  && current->device == expected.device
                  && current->inode == expected.inode
                  && current->mode == expected.mode
                                         : current == expected;
          if (!matches)
            return fail(
                {VerificationOutcome::SourceModified, entry.source, entry.destination},
                error
            );
          const ScopedFd hardlink(
              !directory && expected.links > 1
                  ? open(entry.source.c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC)
                  : -1
          );
          struct stat linked{};
          if (!directory
              && expected.links > 1
              && (hardlink.fd < 0
                  || fstat(hardlink.fd, &linked) != 0
                  || revisionFromStat(linked) != expected))
            return fail(
                {VerificationOutcome::SourceModified, entry.source, entry.destination},
                error
            );
          g_autoptr(GFile) source = g_file_new_for_path(entry.source.c_str());
          if (!g_file_delete(source, cancellable, error))
            return false;
          mutated = true;
          if (hardlink.fd >= 0 && fstat(hardlink.fd, &linked) == 0) {
            const auto changed = revisionFromStat(linked);
            auto afterUnlink = expected;
            --afterUnlink.links;
            afterUnlink.changed = changed.changed;
            if (changed == afterUnlink)
              remainingLinks.insert_or_assign(identity, changed);
          }
        }
        return true;
      }
    };

    bool copyChecksummed(
        GFile* source,
        GFile* staged,
        const std::string& destination,
        const Revision& before,
        GCancellable* cancellable,
        GError** error,
        TransferProgress* progress,
        TransferVerification& verification
    ) {
      g_autofree char* sourcePath = g_file_get_path(source);
      g_autofree char* stagePath = g_file_get_path(staged);
      VerificationResult entry{VerificationOutcome::Error, sourcePath, destination};
      const auto fail = [&] {
        if (revision(sourcePath) != before)
          entry.outcome = VerificationOutcome::SourceModified;
        return verification.fail(std::move(entry), error);
      };

      const auto copyProgress = [&](std::uint64_t bytes, std::uint64_t) {
        if (transferCheckpoint(progress, bytes))
          publishProgress(*progress, bytes);
      };
      struct stat allocation{};
      const bool useOptimisedCopy = lstat(sourcePath, &allocation) == 0
          && allocation.st_size > 0
          && allocation.st_blocks < (allocation.st_size - 1) / 512 + 1;
      if (useOptimisedCopy) {
        auto onCopy = copyProgress;
        using ProgressCallback = decltype(onCopy);
        if (!g_file_copy(
                source,
                staged,
                G_FILE_COPY_NOFOLLOW_SYMLINKS,
                cancellable,
                [](goffset done, goffset total, gpointer data) {
                  (*static_cast<ProgressCallback*>(data))(
                      static_cast<std::uint64_t>(std::max<goffset>(0, done)),
                      static_cast<std::uint64_t>(std::max<goffset>(0, total))
                  );
                },
                &onCopy,
                error
            ))
          return fail();
      } else {
        g_autoptr(GFileOutputStream) output =
            g_file_create(staged, G_FILE_CREATE_PRIVATE, cancellable, error);
        if (!output)
          return fail();
        hashes::Hasher sourceHash(*verification.algorithm);
        if (!hashes::readRegular(
                sourcePath,
                cancellable,
                error,
                copyProgress,
                [&](std::string_view chunk) {
                  if (!g_output_stream_write_all(
                          G_OUTPUT_STREAM(output),
                          chunk.data(),
                          chunk.size(),
                          nullptr,
                          cancellable,
                          error
                      ))
                    return false;
                  sourceHash.update(chunk);
                  return true;
                }
            )
            || !g_output_stream_close(G_OUTPUT_STREAM(output), cancellable, error))
          return fail();
        entry.expected = sourceHash.finish();
      }
      if (revision(sourcePath) != before)
        return fail();

      const auto& report = progress->callbacks.verificationProgress;
      const auto total = static_cast<std::uint64_t>(before.size);
      const auto verificationTotal = useOptimisedCopy ? total * 2 : total;
      auto lastReport = std::chrono::steady_clock::time_point{};
      const auto verifyProgress = [&](std::uint64_t bytes, std::uint64_t) {
        const auto now = std::chrono::steady_clock::now();
        if (report
            && (bytes == 0
                || bytes == verificationTotal
                || now - lastReport >= std::chrono::milliseconds(100))) {
          report(true, bytes, verificationTotal);
          lastReport = now;
        }
        (void)transferCheckpoint(progress, total);
      };
      verifyProgress(0, total);
      const auto stagedRevision = revision(stagePath);
      if (!stagedRevision || !S_ISREG(stagedRevision->mode)) {
        if (report)
          report(false, 0, 0);
        return fail();
      }
      if (stagedRevision->size != before.size) {
        if (report)
          report(false, 0, 0);
        entry.outcome = VerificationOutcome::SizeMismatch;
        return fail();
      }
      hashes::Result expected, actual;
      const bool sourceHashed = !useOptimisedCopy
          || hashes::calculate(
              sourcePath,
              *verification.algorithm,
              cancellable,
              expected,
              error,
              verifyProgress
          );
      if (useOptimisedCopy && sourceHashed)
        entry.expected = std::move(expected.hash);
      const bool calculated = sourceHashed
          && hashes::calculate(stagePath,
                               *verification.algorithm,
                               cancellable,
                               actual,
                               error,
                               [&](auto bytes, auto size) {
                                 verifyProgress(bytes + (useOptimisedCopy ? total : 0), size);
                               });
      if (report)
        report(false, 0, 0);
      if (!calculated || revision(sourcePath) != before)
        return fail();
      entry.actual = std::move(actual.hash);
      if (actual.bytes != total) {
        entry.outcome = VerificationOutcome::SizeMismatch;
        return fail();
      }
      if (!hashes::matches(entry.expected, entry.actual)) {
        entry.outcome = VerificationOutcome::ChecksumMismatch;
        return fail();
      }
      if (!useOptimisedCopy) {
        g_autofree char* attributes =
            g_file_build_attribute_list_for_copy(staged, G_FILE_COPY_NONE, cancellable, error);
        if (!attributes)
          return fail();
        g_autoptr(GFileInfo) info = g_file_query_info(
            source,
            attributes,
            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
            cancellable,
            error
        );
        if (!info)
          return fail();
        // GIO includes standard::size in the copy attributes on some versions.
        // The staged payload already has its verified size. The other copy
        // attributes use the same best-effort behaviour as g_file_copy.
        g_file_info_remove_attribute(info, G_FILE_ATTRIBUTE_STANDARD_SIZE);
        (void)g_file_set_attributes_from_info(
            staged,
            info,
            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
            cancellable,
            nullptr
        );
        if (g_cancellable_set_error_if_cancelled(cancellable, error))
          return fail();
      }
      entry.outcome = VerificationOutcome::Verified;
      verification.results.push_back(std::move(entry));
      return true;
    }

    bool copyTreeImpl(
        GFile* source,
        GFile* destination,
        GCancellable* cancellable,
        GError** error,
        TransferProgress* progress,
        CopyMetadata metadata,
        TransferVerification* verification,
        const std::string& publishedPath
    );
  } // namespace

  bool copyTree(
      GFile* source,
      GFile* destination,
      GCancellable* cancellable,
      GError** error,
      TransferProgress* progress,
      CopyMetadata metadata
  ) {
    return copyTreeImpl(source, destination, cancellable, error, progress, metadata, nullptr, {});
  }

  namespace {
    std::string transferDisplayFilename(GFile* file) {
      if (file == nullptr)
        return {};
      g_autofree char* path = g_file_get_path(file);
      if (path != nullptr) {
        const auto name = std::filesystem::path(path).filename().string();
        if (!name.empty())
          return name;
      }
      g_autofree char* base = g_file_get_basename(file);
      return base != nullptr ? std::string(base) : std::string{};
    }

    void reportCurrentTransferItem(TransferProgress* progress, GFile* file) {
      if (progress == nullptr || !progress->callbacks.currentItem)
        return;
      std::string item = transferDisplayFilename(file);
      if (item.empty() || item == progress->currentItem)
        return;
      progress->currentItem = item;
      progress->callbacks.currentItem(std::move(item));
    }

    bool copyTreeImpl(
        GFile* source,
        GFile* destination,
        GCancellable* cancellable,
        GError** error,
        TransferProgress* progress,
        CopyMetadata metadata,
        TransferVerification* verification,
        const std::string& publishedPath
    ) {
      if (!transferCheckpoint(progress)
          || (cancellable != nullptr && g_cancellable_is_cancelled(cancellable))) {
        g_cancellable_set_error_if_cancelled(cancellable, error);
        return false;
      }
      g_autoptr(GFileInfo) info = g_file_query_info(
          source,
          metadata == CopyMetadata::Move ? "standard::type,unix::uid,unix::gid,unix::mode"
                                         : G_FILE_ATTRIBUTE_STANDARD_TYPE,
          G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
          cancellable,
          error
      );
      if (info == nullptr)
        return false;
      const auto type = g_file_info_get_file_type(info);
      g_autofree char* sourcePath = g_file_get_path(source);
      const auto before = sourcePath ? revision(sourcePath) : std::nullopt;
      if (verification) {
        if (!before)
          return verification->fail(
              {VerificationOutcome::SourceModified, sourcePath, publishedPath},
              error
          );
        verification->snapshots.push_back({sourcePath, publishedPath, *before});
      }
      if (metadata == CopyMetadata::Move
          && (!g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_UNIX_UID)
              || !g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_UNIX_GID)
              || !g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_UNIX_MODE)))
        return reject(error, "Could not read the ownership or permissions of the item to move.");
      if (type != G_FILE_TYPE_DIRECTORY) {
        reportCurrentTransferItem(progress, source);
        if (progress != nullptr)
          progress->baseBytes = progress->progressedBytes;
        const bool checksummed =
            type == G_FILE_TYPE_REGULAR && verification && verification->algorithm;
        const bool copied = checksummed
          ? copyChecksummed(source, destination, publishedPath, *before, cancellable, error, progress, *verification)
          : g_file_copy(source, destination, G_FILE_COPY_NOFOLLOW_SYMLINKS, cancellable,
          progress == nullptr ? nullptr : [](goffset current, goffset, gpointer data) {
            auto* context = static_cast<TransferProgress*>(data);
            const auto bytes = static_cast<std::uint64_t>(std::max<goffset>(0, current));
            if (transferCheckpoint(context, bytes)) publishProgress(*context, bytes);
          }, progress, error);
        if (!copied) {
          if (!checksummed && verification && revision(sourcePath) != before)
            return verification->fail(
                {VerificationOutcome::SourceModified, sourcePath, publishedPath},
                error
            );
          return false;
        }
        if (fs_compat::copyWriteHookActive()) {
          g_autofree char* dstPath = g_file_get_path(destination);
          if (const int injected = fs_compat::invokeCopyWriteHook(sourcePath, dstPath);
              injected != 0) {
            g_set_error_literal(
                error,
                G_IO_ERROR,
                g_io_error_from_errno(injected),
                g_strerror(injected)
            );
            if (verification)
              return verification->fail(
                  {VerificationOutcome::Error, sourcePath, publishedPath},
                  error
              );
            return false;
          }
        }
        g_autofree char* stagedPath =
            type == G_FILE_TYPE_REGULAR ? g_file_get_path(destination) : nullptr;
        if (!checksummed && type == G_FILE_TYPE_REGULAR) {
          const auto staged = stagedPath ? revision(stagedPath) : std::nullopt;
          if (!before || !staged || !S_ISREG(staged->mode)) {
            if (verification)
              return verification->fail(
                  {VerificationOutcome::Error, sourcePath, publishedPath},
                  error
              );
            return reject(error, "Could not verify the size of the staged file.");
          }
          if (staged->size != before->size) {
            if (verification)
              return verification->fail(
                  {.outcome = VerificationOutcome::SizeMismatch,
                   .source = sourcePath,
                   .destination = publishedPath,
                   .detail = "Copied size does not match source size. Expected "
                       + std::to_string(before->size)
                       + " bytes, found "
                       + std::to_string(staged->size)
                       + "."},
                  error
              );
            return reject(error, "Copied size does not match source size.");
          }
        }
        if (metadata != CopyMetadata::DirectoryModeAndTimes
            && !applyTransferMetadata(destination, info, metadata, error))
          return false;
        if (verification && stagedPath) {
          const auto staged = revision(stagedPath);
          if (!staged || !S_ISREG(staged->mode) || staged->size != before->size)
            return verification->fail(
                {VerificationOutcome::Error, sourcePath, publishedPath},
                error
            );
          verification->stagedFiles.push_back({stagedPath, sourcePath, publishedPath, *staged});
        }
        return true;
      }
      if (!g_file_make_directory(destination, cancellable, error))
        return false;
      GFileEnumerator* entries = g_file_enumerate_children(
          source,
          G_FILE_ATTRIBUTE_STANDARD_NAME "," G_FILE_ATTRIBUTE_STANDARD_TYPE,
          G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
          cancellable,
          error
      );
      if (entries == nullptr)
        return false;
      while (GFileInfo* child = g_file_enumerator_next_file(entries, cancellable, error)) {
        const char* name = g_file_info_get_name(child);
        GFile* from = g_file_get_child(source, name);
        GFile* to = g_file_get_child(destination, name);
        const bool ok = copyTreeImpl(
            from,
            to,
            cancellable,
            error,
            progress,
            metadata,
            verification,
            verification ? (std::filesystem::path(publishedPath) / name).string() : std::string{}
        );
        g_object_unref(from);
        g_object_unref(to);
        g_object_unref(child);
        if (!ok) {
          g_object_unref(entries);
          return false;
        }
      }
      if (error != nullptr && *error != nullptr) {
        g_object_unref(entries);
        return false;
      }
      g_object_unref(entries);
      if (metadata != CopyMetadata::Copy) {
        // Finalise after children are written, so restrictive directory modes and
        // ownership cannot interfere with traversal.
        g_autoptr(GFileInfo) attributes = g_file_query_info(
            source,
            metadata == CopyMetadata::Move
                ? "time::modified,time::modified-usec,time::access,time::access-usec"
                : "unix::mode,time::modified,time::modified-usec,time::access,time::access-usec",
            G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
            cancellable,
            error
        );
        if (attributes == nullptr)
          return false;
        return g_file_set_attributes_from_info(
                   destination,
                   attributes,
                   G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                   cancellable,
                   error
               )
            && (metadata == CopyMetadata::DirectoryModeAndTimes
                || applyTransferMetadata(destination, info, metadata, error));
      }
      return true;
    }

  } // namespace

  FileIdentity parentIdentity(const std::string& path) {
    const auto parent = std::filesystem::path(path).parent_path();
    struct stat state{};
    if (parent.empty() || stat(parent.c_str(), &state) != 0 || !S_ISDIR(state.st_mode))
      return {};
    return {state.st_dev, state.st_ino};
  }

  std::optional<Revision> revision(const std::string& path) {
    struct stat state{};
    if (lstat(path.c_str(), &state) != 0)
      return std::nullopt;
    return revisionFromStat(state);
  }

  bool createItem(
      Kind kind,
      GFile* target,
      const std::string& link,
      const std::optional<std::vector<std::uint8_t>>& content,
      const std::string& pinnedTemplatePath,
      GCancellable* cancellable,
      GError** error,
      bool& created
  ) {
    if (kind == Kind::CreateSymlink)
      return created = g_file_make_symbolic_link(target, link.c_str(), cancellable, error);
    if (kind == Kind::CreateFolder)
      return created = g_file_make_directory(target, cancellable, error);
    if (kind == Kind::CreateFile && !content && !pinnedTemplatePath.empty()) {
      // Follow the descriptor link to the regular file validated by the reader.
      GFile* source = g_file_new_for_path(pinnedTemplatePath.c_str());
      const bool copied = g_file_copy(
          source,
          target,
          G_FILE_COPY_TARGET_DEFAULT_PERMS,
          cancellable,
          nullptr,
          nullptr,
          error
      );
      g_object_unref(source);
      if (copied)
        created = true;
      return copied;
    }
    if (g_autofree char* targetPath = g_file_get_path(target); targetPath != nullptr) {
      return fs_compat::writeBufferToNewFileExclusive(
          targetPath,
          content ? content->data() : nullptr,
          content ? content->size() : 0,
          cancellable,
          created,
          error
      );
    }
    GFileOutputStream* stream = g_file_create(target, G_FILE_CREATE_NONE, cancellable, error);
    if (!stream)
      return false;
    created = true;
    bool ok = true;
    if (content && !content->empty()) {
      gsize written = 0;
      ok = g_output_stream_write_all(
               G_OUTPUT_STREAM(stream),
               content->data(),
               content->size(),
               &written,
               cancellable,
               error
           )
          != FALSE;
    }
    const bool closed =
        g_output_stream_close(G_OUTPUT_STREAM(stream), cancellable, ok ? error : nullptr) != FALSE;
    g_object_unref(stream);
    return ok && closed;
  }

  PrivateStaging::PrivateStaging(const std::string& sibling, std::string_view nameTemplate)
      : directory((std::filesystem::path(sibling).parent_path() / nameTemplate).string()) {
    if (!g_mkdtemp(directory.data()))
      directory.clear();
  }

  PrivateStaging::~PrivateStaging() {
    if (!directory.empty())
      rmdir(directory.c_str());
  }

  ConflictMetadata queryConflictMetadata(
      GFile* incoming,
      GFile* existing,
      GFileType incomingType,
      GFileType existingType,
      GCancellable* cancellable
  ) {
    return {
        .incoming = queryConflictItem(incoming, incomingType, cancellable),
        .existing = queryConflictItem(existing, existingType, cancellable),
        .sameItem = g_file_equal(incoming, existing) != FALSE,
    };
  }

  namespace {

    Result
    executeCreateItem(Request& request, GCancellable* cancellable, const Callbacks& callbacks) {
      Result result;
      const auto remember = [&](const std::string& source,
                                const std::string& destination,
                                const std::optional<Revision>& sourceRevision,
                                const std::optional<Revision>& resultRevision,
                                FileIdentity sourceParent,
                                FileIdentity destinationParent,
                                std::string linkTarget = {},
                                std::optional<std::vector<std::uint8_t>> createdContent =
                                    std::nullopt) {
        if (callbacks.recordChange)
          callbacks.recordChange(
              source,
              destination,
              sourceRevision,
              resultRevision,
              sourceParent,
              destinationParent,
              std::move(linkTarget),
              std::move(createdContent)
          );
      };
      GError* error = nullptr;
      auto fail = [&](const char* fallback) {
        result.ok = false;
        result.message = error == nullptr ? fallback : error->message;
        result.cancelled =
            error != nullptr && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
        g_clear_error(&error);
      };
      const bool symlink = request.kind == Kind::CreateSymlink;
      auto destination = std::filesystem::path(request.destination);
      const auto link = symlink ? request.sources.front() : std::string{};
      const auto templateSource = request.kind == Kind::CreateFile && !request.sources.empty()
          ? request.sources.front()
          : std::string{};
      ScopedFd pinnedTemplate;
      std::string pinnedTemplatePath;
      std::optional<std::vector<std::uint8_t>> templateSnapshot;
      bool templateTooLargeForHistory = false;
      bool templateReadFailed = false;
      if (!templateSource.empty()) {
        std::vector<std::uint8_t> bytes;
        if (!readBoundedTemplateFile(
                templateSource,
                kMaxUndoTemplateBytes,
                bytes,
                templateTooLargeForHistory,
                pinnedTemplate,
                pinnedTemplatePath,
                cancellable,
                &error
            )) {
          templateReadFailed = true;
        } else if (!templateTooLargeForHistory) {
          templateSnapshot = std::move(bytes);
        }
      }
      const auto parent = parentIdentity(request.destination);
      const auto source = request.keepBoth && std::filesystem::path(link).is_absolute()
          ? revision(link)
          : std::nullopt;
      const auto nameError = symlink
          ? filemanager::invalidFileNameReason(destination.filename().string())
          : std::string_view{};
      if (templateReadFailed) {
        // Preserve GError set by readBoundedTemplateFile.
      } else if (!nameError.empty()) {
        reject(&error, nameError.data());
      } else if (symlink && (parent == FileIdentity{} || link.empty() || link.contains('\0'))) {
        reject(&error, "Enter a valid name and target path.");
      } else if (
          symlink
          && request.keepBoth
          && (!source || (!S_ISREG(source->mode) && !S_ISDIR(source->mode)))
      ) {
        reject(&error, "The selected file or folder is no longer available.");
      } else {
        const auto filename = destination.filename().string();
        const auto extension = (source && S_ISREG(source->mode)) || request.kind == Kind::CreateFile
            ? filename.find('.', 1)
            : std::string::npos;
        const auto stem = filename.substr(0, extension);
        const auto suffix =
            extension == std::string::npos ? std::string{} : filename.substr(extension);
        const auto directory = destination.parent_path();
        const auto caps = fs_compat::probeCapabilities(directory);
        const bool directExclusiveFolder = request.kind == Kind::CreateFolder
            && caps.renameNoReplace == fs_compat::CapabilitySupport::Unsupported;
        std::optional<PrivateStaging> staging;
        std::string staged;
        std::optional<Revision> stagedState;
        bool useDirectCreate = directExclusiveFolder;
        if (!useDirectCreate) {
          staging.emplace(request.destination);
          staged = staging->directory + "/item";
          useDirectCreate = staging->directory.empty();
        }
        if (!useDirectCreate) {
          GFile* target = g_file_new_for_path(staged.c_str());
          bool created = false;
          if (createItem(
                  request.kind,
                  target,
                  link,
                  templateSnapshot,
                  pinnedTemplatePath,
                  cancellable,
                  &error,
                  created
              ))
            stagedState = revision(staged);
          g_object_unref(target);
        }
        for (unsigned number = 1; (stagedState || useDirectCreate) && number < 10000; ++number) {
          auto candidateName = symlink ? numberedName(stem, suffix, number, false) : stem;
          if (!symlink) {
            if (number != 1)
              candidateName.append(" ").append(std::to_string(number));
            candidateName.append(suffix);
          }
          destination = directory / candidateName;
          if (g_cancellable_set_error_if_cancelled(cancellable, &error))
            break;
          if (symlink && request.keepBoth) {
            const auto current = revision(link);
            if (!current
                || current->device != source->device
                || current->inode != source->inode
                || (current->mode & S_IFMT) != (source->mode & S_IFMT)) {
              reject(&error, "The selected item was replaced before the link could be created.");
              break;
            }
          }
          if (stagedState && !useDirectCreate) {
            const auto dstStr = destination.string();
            const auto outcome = request.kind == Kind::CreateFolder
                ? fs_compat::moveOrPublishDirectoryOptionA(
                      staged.c_str(),
                      dstStr.c_str(),
                      true,
                      toCompatIdentity(*stagedState)
                  )
                : fs_compat::moveOrPublishNonDirectory(
                      staged.c_str(),
                      dstStr.c_str(),
                      true,
                      toCompatIdentity(*stagedState),
                      symlink
                  );
            result.ok = outcome.ok;
            result.mutated |= outcome.destinationCommitted;
            if (!outcome.ok) {
              if (outcome.splitState) {
                result.message = outcome.message;
                result.customDescription = outcome.message;
                setErrorFromPublishOutcome(outcome, &error);
                break;
              }
              setErrorFromPublishOutcome(outcome, &error);
            }
            useDirectCreate = !result.ok && outcome.unsupported;
            if (useDirectCreate)
              g_clear_error(&error);
          }
          if (useDirectCreate) {
            // Preserve creation on providers without native no-replace rename.
            if (request.kind == Kind::CreateFolder) {
              int mkdirErrno = 0;
              const auto dstStr = destination.string();
              result.ok =
                  fs_compat::createDirectoryExclusive(dstStr.c_str(), 0777, mkdirErrno, &error);
              result.mutated |= result.ok;
            } else {
              GFile* target = g_file_new_for_path(destination.c_str());
              result.ok = createItem(
                  request.kind,
                  target,
                  link,
                  templateSnapshot,
                  pinnedTemplatePath,
                  cancellable,
                  &error,
                  result.mutated
              );
              g_object_unref(target);
            }
          }
          if (result.ok
              || !request.keepBoth
              || !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_EXISTS))
            break;
          g_clear_error(&error);
        }
        if (staging && !staging->directory.empty()) {
          if (request.kind == Kind::CreateFolder)
            rmdir(staged.c_str());
          else
            unlink(staged.c_str());
        }
        if (result.ok) {
          result.mutated = true;
          request.destination = destination.string();
          const auto created = revision(request.destination);
          if (created && stagedState && !useDirectCreate) {
            stagedState->changed = created->changed;
            if (created == stagedState && !templateTooLargeForHistory) {
              remember(
                  {},
                  request.destination,
                  {},
                  created,
                  {},
                  parent,
                  link,
                  std::move(templateSnapshot)
              );
              if (symlink)
                result.completedEntries.push_back(
                    {request.destination, created->device, created->inode}
                );
            }
          } else if (created && useDirectCreate && !templateTooLargeForHistory) {
            remember(
                {},
                request.destination,
                {},
                created,
                {},
                parent,
                link,
                std::move(templateSnapshot)
            );
            if (symlink && S_ISLNK(created->mode))
              result.completedEntries.push_back(
                  {request.destination, created->device, created->inode}
              );
          } else if (symlink && created && S_ISLNK(created->mode)) {
            std::error_code linkError;
            if (std::filesystem::read_symlink(destination, linkError).native() == link
                && !linkError
                && revision(request.destination) == created)
              result.completedEntries.push_back(
                  {request.destination, created->device, created->inode}
              );
          }
        }
      }
      if (!result.ok)
        fail(
            symlink ? "Could not create symlink or find an available name."
                    : "Could not create item."
        );
      return result;
    }

    Result executeDelete(
        Request& request,
        GCancellable* cancellable,
        FileTransferPauseState* pause,
        const Callbacks& callbacks
    ) {
      Result result;
      TransferProgress progress{
          .callbacks = callbacks.transfer,
          .pause = pause,
          .cancellable = cancellable
      };
      progress.lastReport = std::chrono::steady_clock::now();
      if (pause)
        progress.reportedPause = pause->pausedTime();
      const auto count = request.sources.size();
      for (std::size_t i = 0; i < count; ++i) {
        transferCheckpoint(&progress);
        g_autoptr(GError) error = nullptr;
        if (g_cancellable_set_error_if_cancelled(cancellable, &error)) {
          result.ok = false;
          result.cancelled = true;
          result.message = error->message;
          return result;
        }
        g_autoptr(GFile) source = g_file_new_for_path(request.sources[i].c_str());
        if (!removeTree(source, cancellable, &error, &result.mutated)) {
          result.ok = false;
          result.cancelled = error && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
          result.message = error ? error->message : "Operation failed";
          return result;
        }
        if (callbacks.transfer.report)
          callbacks.transfer.report(
              0,
              0,
              static_cast<std::uint64_t>(i + 1),
              static_cast<std::uint64_t>(count),
              0
          );
      }
      result.ok = true;
      return result;
    }

    void executeRename(
        const Request& request,
        const std::string& sourcePath,
        const std::optional<Revision>& sourceBefore,
        FileIdentity sourceParent,
        GFile* target,
        bool replaceExisting,
        const std::optional<ReplaceTargetSnapshot>& existingTargetBefore,
        Result& result,
        const auto& remember,
        GError** error
    ) {
      g_autofree char* targetPath = g_file_get_path(target);
      const auto targetParent = targetPath ? parentIdentity(targetPath) : FileIdentity{};
      std::optional<fs_compat::ReplacementBackup> backup;
      bool preserveBackup = false;
      result.ok = true;
      if (request.renameIdentity) {
        struct stat state{};
        if (lstat(request.sources.front().c_str(), &state) != 0
            || static_cast<std::uint64_t>(state.st_dev) != request.renameIdentity->first
            || state.st_ino != request.renameIdentity->second) {
          result.ok = false;
          g_set_error_literal(
              error,
              G_IO_ERROR,
              G_IO_ERROR_FAILED,
              "The source item was replaced before rename."
          );
        }
      }
      if (result.ok && replaceExisting) {
        result.ok =
            allocateReplacementBackup(target, existingTargetBefore, backup, result.message, error);
        result.mutated |= result.ok || !result.message.empty();
      }
      if (result.ok) {
        const bool isSymlink = sourceBefore && S_ISLNK(sourceBefore->mode);
        const auto outcome = fs_compat::moveOrPublishEntryNoReplace(
            sourcePath.c_str(),
            targetPath == nullptr ? "" : targetPath,
            false,
            sourceBefore ? std::optional<fs_compat::EntryIdentity>(toCompatIdentity(*sourceBefore))
                         : std::nullopt,
            isSymlink
        );
        result.ok = outcome.ok;
        result.mutated |= outcome.destinationCommitted;
        if (outcome.ok && targetPath)
          result.committedMoves.push_back({sourcePath, targetPath});
        if (!outcome.ok) {
          if (outcome.splitState) {
            preserveBackup = backup.has_value();
            result.message = outcome.message
                + (backup
                       ? "; previous destination backup remains at " + backup->backupPath.string()
                       : std::string{});
            result.customDescription = result.message;
          }
          setErrorFromPublishOutcome(outcome, error);
        }
      }
      if (result.ok && !replaceExisting && sourceBefore && targetPath) {
        const auto moved = revision(targetPath);
        if (moved) {
          auto expected = *sourceBefore;
          expected.changed = moved->changed;
          if (moved == expected)
            remember(sourcePath, targetPath, sourceBefore, moved, sourceParent, targetParent);
        }
      }
      if (!result.ok && backup && !preserveBackup) {
        fs_compat::restoreOrReportBackup(*backup, "Rename failed", *error, result.message);
      } else if (result.ok && backup) {
        result.ok = fs_compat::removeOrReportBackup(
            *backup,
            "Renamed item, but could not remove the replaced destination backup: ",
            result.message
        );
      }
    }

    // Rename shares target conflict resolution with copy, move and duplicate.
    Result executeTransfer(
        Request& request,
        GCancellable* cancellable,
        FileTransferPauseState* pause,
        const Callbacks& callbacks
    ) {
      Result result;
      std::vector<TransferMeasure> measures;
      TransferProgress progress{
          .callbacks = callbacks.transfer,
          .pause = pause,
          .cancellable = cancellable
      };
      const auto remember = [&](const std::string& source,
                                const std::string& destination,
                                const std::optional<Revision>& sourceRevision,
                                const std::optional<Revision>& resultRevision,
                                FileIdentity sourceParent,
                                FileIdentity destinationParent,
                                std::string linkTarget = {},
                                std::optional<std::vector<std::uint8_t>> createdContent =
                                    std::nullopt) {
        if (callbacks.recordChange)
          callbacks.recordChange(
              source,
              destination,
              sourceRevision,
              resultRevision,
              sourceParent,
              destinationParent,
              std::move(linkTarget),
              std::move(createdContent)
          );
      };
      if (request.renameIdentity) {
        struct stat state{};
        const auto& path = request.sources.front();
        const auto destination = std::filesystem::path(request.destination);
        if (const auto reason = filemanager::invalidFileNameReason(destination.filename().string());
            !reason.empty()) {
          result.message = reason;
          return result;
        }
        if (destination.parent_path() != std::filesystem::path(path).parent_path()
            || lstat(path.c_str(), &state) != 0
            || static_cast<std::uint64_t>(state.st_dev) != request.renameIdentity->first
            || state.st_ino != request.renameIdentity->second) {
          result.message = "The item changed or the destination folder differs. Reopen Properties "
                           "if the item was replaced.";
          return result;
        }
      }
      GError* error = nullptr;
      auto fail = [&](const char* fallback) {
        result.ok = false;
        result.message = error == nullptr ? fallback : error->message;
        result.cancelled =
            error != nullptr && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
        g_clear_error(&error);
      };
      std::string verificationFailure;
      auto count = request.sources.size();
      std::vector<std::size_t> reportRoots(count);
      for (std::size_t i = 0; i < count; ++i)
        reportRoots[i] = i;
      std::vector<std::string> reportPaths(count);
      std::vector<bool> reportPathSet(count, false);
      std::vector<bool> reportTransferred(count, false);
      std::vector<bool> reportFailed(count, false);
      std::vector<std::optional<CompletedEntry>> reportEntries(count);
      std::vector<std::string> destinationParents(count, request.destination);
      if (!request.retryTargets.empty()
          && (request.retryTargets.size() != count || !isTransfer(request.kind))) {
        result.message = "Invalid retry destinations";
        return result;
      }
      std::vector<CommittedPathMove> mergedMoveDirectories;
      std::vector<std::size_t> mergedMoveRoots;
      std::optional<ConflictAction> applyConflictToAll;
      std::optional<GFileType> applyConflictItemType;
      std::optional<GFileType> applyConflictDestinationType;
      if (isTransfer(request.kind)) {
        measures.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
          if (!transferCheckpoint(&progress)) {
            g_cancellable_set_error_if_cancelled(cancellable, &error);
            fail("Cancelled");
            break;
          }
          GFile* source = g_file_new_for_path(request.sources[i].c_str());
          const bool measured = measureTree(source, cancellable, measures[i], &error);
          g_object_unref(source);
          if (!measured) {
            fail("Could not calculate transfer size");
            break;
          }
          if (measures[i].bytes
              > std::numeric_limits<std::uint64_t>::max() - result.totalMeasure.bytes) {
            fail("Transfer size exceeds the supported range");
            break;
          }
          result.totalMeasure.bytes += measures[i].bytes;
          result.totalMeasure.items += measures[i].items;
        }
        if (result.message.empty() && callbacks.transfer.report)
          callbacks.transfer.report(0, result.totalMeasure.bytes, 0, result.totalMeasure.items, 0);
      }
      std::uint64_t completedBytes = 0;
      std::uint64_t completedItems = 0;
      progress.totalBytes = result.totalMeasure.bytes;
      progress.totalItems = result.totalMeasure.items;
      progress.lastReport = std::chrono::steady_clock::now();
      if (progress.pause)
        progress.reportedPause = progress.pause->pausedTime();
      for (std::size_t i = 0; i < count && result.message.empty(); ++i) {
        transferCheckpoint(&progress);
        if (g_cancellable_set_error_if_cancelled(cancellable, &error)) {
          if (isTransfer(request.kind) && i < reportRoots.size())
            reportFailed[reportRoots[i]] = true;
          fail("Cancelled");
          break;
        }
        const std::size_t reportRoot = reportRoots[i];
        const auto sourcePath = request.sources[i];
        const auto sourceBefore = isTransfer(request.kind) || request.kind == Kind::Rename
            ? revision(sourcePath)
            : std::nullopt;
        const auto sourceParent = sourceBefore ? parentIdentity(sourcePath) : FileIdentity{};
        GFile* source = g_file_new_for_path(request.sources[i].c_str());
        GFile* target = nullptr;
        if (i < request.retryTargets.size() && request.kind != Kind::Duplicate) {
          target = g_file_new_for_path(request.retryTargets[i].c_str());
        } else if (isTransfer(request.kind)) {
          const auto parentPath = i < request.retryTargets.size()
              ? std::filesystem::path(request.retryTargets[i]).parent_path().string()
              : destinationParents[i];
          GFile* parent = g_file_new_for_path(parentPath.c_str());
          target = g_file_get_child(
              parent,
              std::filesystem::path(request.sources[i]).filename().string().c_str()
          );
          g_object_unref(parent);
        } else if (request.kind == Kind::Rename)
          target = g_file_new_for_path(request.destination.c_str());
        if (isTransfer(request.kind) && target != nullptr) {
          const bool sameItem = g_file_equal(source, target);
          if (sameItem && request.kind == Kind::Move)
            result.message = "Cannot move an item onto itself";
          if (request.kind == Kind::Duplicate && !sameItem)
            result.message = "Duplicate requires a source in the displayed folder";
          GFileInfo* sourceInfo = g_file_query_info(
              source,
              G_FILE_ATTRIBUTE_STANDARD_TYPE,
              G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
              cancellable,
              &error
          );
          if (sourceInfo == nullptr) {
            fail("Could not inspect source");
          } else {
            const bool directory = g_file_info_get_file_type(sourceInfo) == G_FILE_TYPE_DIRECTORY;
            g_object_unref(sourceInfo);
            char* targetPath = g_file_get_path(target);
            if (directory
                && !sameItem
                && targetPath != nullptr
                && isSameOrDescendant(request.sources[i], targetPath))
              result.message = "Cannot copy a directory into itself or one of its descendants";
            g_free(targetPath);
          }
        }
        if (!result.message.empty()) {
          result.ok = false;
          if (isTransfer(request.kind))
            reportFailed[reportRoot] = true;
          if (target != nullptr)
            g_object_unref(target);
          g_object_unref(source);
          break;
        }
        if (request.renameIdentity && target) {
          GFileInfo* existing = g_file_query_info(
              target,
              G_FILE_ATTRIBUTE_STANDARD_TYPE,
              G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
              cancellable,
              nullptr
          );
          if (existing) {
            g_object_unref(existing);
            result.message = "An item with that name already exists.";
            g_object_unref(target);
            g_object_unref(source);
            break;
          }
        }
        bool replaceExisting = false;
        bool skipped = false;
        bool merge = false;
        std::optional<ReplaceTargetSnapshot> existingTargetBefore;
        if (request.kind != Kind::Duplicate
            && (isTransfer(request.kind) || request.kind == Kind::Rename)
            && target != nullptr
            && g_file_query_exists(target, cancellable)) {
          g_autofree char* initialTargetPath = g_file_get_path(target);
          existingTargetBefore = queryReplaceTargetSnapshot(initialTargetPath);
          const bool sameItem = request.kind != Kind::Rename && g_file_equal(source, target);
          GFileInfo* incomingInfo = g_file_query_info(
              source,
              G_FILE_ATTRIBUTE_STANDARD_TYPE,
              G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
              cancellable,
              nullptr
          );
          const auto incomingType = incomingInfo == nullptr
              ? G_FILE_TYPE_UNKNOWN
              : g_file_info_get_file_type(incomingInfo);
          if (incomingInfo != nullptr)
            g_object_unref(incomingInfo);
          const auto existingType =
              g_file_query_file_type(target, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancellable);
          bool compatibleBatchConflict = true;
          if (applyConflictToAll) {
            GFileInfo* existingInfo = g_file_query_info(
                target,
                G_FILE_ATTRIBUTE_STANDARD_TYPE,
                G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                cancellable,
                nullptr
            );
            compatibleBatchConflict = !sameItem
                && incomingType != G_FILE_TYPE_UNKNOWN
                && existingInfo != nullptr
                && incomingType == g_file_info_get_file_type(existingInfo)
                && applyConflictItemType == incomingType
                && applyConflictDestinationType == existingType;
            if (existingInfo != nullptr)
              g_object_unref(existingInfo);
          }
          ConflictDecision decision{.action = ConflictAction::Cancel};
          if (applyConflictToAll && compatibleBatchConflict)
            decision.action = *applyConflictToAll;
          else if (callbacks.resolveConflict && !g_cancellable_is_cancelled(cancellable)) {
            char* destinationPath = g_file_get_path(target);
            const auto metadata =
                queryConflictMetadata(source, target, incomingType, existingType, cancellable);
            decision = callbacks.resolveConflict(
                request.sources[i],
                destinationPath == nullptr ? request.destination : destinationPath,
                i + 1 < count || incomingType == G_FILE_TYPE_DIRECTORY,
                metadata,
                cancellable
            );
            g_free(destinationPath);
          }
          if (decision.applyToAll) {
            applyConflictToAll = decision.action;
            applyConflictItemType = incomingType;
            applyConflictDestinationType = existingType;
          }
          if (decision.action == ConflictAction::Skip)
            skipped = true;
          else if (
              decision.action == ConflictAction::Merge
              && !sameItem
              && incomingType == G_FILE_TYPE_DIRECTORY
              && existingType == G_FILE_TYPE_DIRECTORY
              && isTransfer(request.kind)
          )
            merge = true;
          else if (
              decision.action == ConflictAction::Replace
              && !sameItem
              && incomingType == existingType
              && incomingType != G_FILE_TYPE_DIRECTORY
              && incomingType != G_FILE_TYPE_UNKNOWN
          )
            replaceExisting = true;
          else if (decision.action == ConflictAction::Rename) {
            GFile* parent = g_file_get_parent(target);
            const auto original = std::filesystem::path(request.sources[i]).filename();
            const auto stem = incomingType == G_FILE_TYPE_DIRECTORY ? original.string()
                                                                    : original.stem().string();
            const auto extension = incomingType == G_FILE_TYPE_DIRECTORY
                ? std::string{}
                : original.extension().string();
            std::string candidate;
            if (!decision.alternativeName.empty()) {
              const auto& name = decision.alternativeName;
              if (const auto reason = filemanager::invalidFileNameReason(name); !reason.empty()) {
                result.message = reason;
              } else {
                candidate = name;
                GFile* next = g_file_get_child(parent, candidate.c_str());
                if (g_file_query_exists(next, cancellable)) {
                  result.message = "The alternative name already exists in the destination";
                  g_object_unref(next);
                } else {
                  g_object_unref(target);
                  target = next;
                }
              }
            } else {
              for (unsigned suffix = 1; suffix < 10000; ++suffix) {
                candidate = numberedName(stem, extension, suffix, true);
                GFile* next = g_file_get_child(parent, candidate.c_str());
                const bool exists = g_file_query_exists(next, cancellable);
                if (!exists) {
                  g_object_unref(target);
                  target = next;
                  break;
                }
                g_object_unref(next);
              }
              if (target == nullptr || g_file_query_exists(target, cancellable))
                result.message = "Could not find a free name for the incoming item";
            }
            g_object_unref(parent);
          } else {
            result.message = "Operation cancelled";
            result.cancelled = true;
          }
        }
        if (!result.message.empty()) {
          result.ok = false;
          if (isTransfer(request.kind))
            reportFailed[reportRoot] = true;
          if (target != nullptr)
            g_object_unref(target);
          g_object_unref(source);
          break;
        }
        if (isTransfer(request.kind) && target != nullptr && !reportPathSet[reportRoot]) {
          char* path = g_file_get_path(target);
          if (path != nullptr) {
            reportPaths[reportRoot] = path;
            reportPathSet[reportRoot] = true;
          }
          g_free(path);
        }
        if (merge) {
          // Expand only a pair explicitly approved for merging. Every child still
          // passes through the normal conflict and staged-finalisation path.
          GFileEnumerator* entries = g_file_enumerate_children(
              source,
              G_FILE_ATTRIBUTE_STANDARD_NAME,
              G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
              cancellable,
              &error
          );
          if (entries == nullptr)
            fail("Could not enumerate directory for merging");
          else {
            char* destinationPath = g_file_get_path(target);
            while (GFileInfo* child = g_file_enumerator_next_file(entries, cancellable, &error)) {
              GFile* childFile = g_file_get_child(source, g_file_info_get_name(child));
              char* childPath = g_file_get_path(childFile);
              TransferMeasure measure;
              const bool measured =
                  childPath != nullptr && measureTree(childFile, cancellable, measure, &error);
              if (measured) {
                request.sources.emplace_back(childPath);
                destinationParents.emplace_back(destinationPath);
                measures.push_back(measure);
                reportRoots.push_back(reportRoot);
              }
              g_free(childPath);
              g_object_unref(childFile);
              g_object_unref(child);
              if (!measured)
                break;
            }
            g_object_unref(entries);
            if (error != nullptr)
              fail("Could not enumerate directory for merging");
            else if (request.kind == Kind::Move) {
              mergedMoveDirectories.push_back({sourcePath, destinationPath});
              mergedMoveRoots.push_back(reportRoot);
            }
            g_free(destinationPath);
            count = request.sources.size();
          }
          if (!result.message.empty())
            reportFailed[reportRoot] = true;
          g_object_unref(target);
          g_object_unref(source);
          continue;
        }
        if (skipped) {
          result.ok = true;
          if (isTransfer(request.kind)) {
            ++result.skippedTransferEntries;
            result.totalMeasure.bytes -= measures[i].bytes;
            result.totalMeasure.items -= measures[i].items;
            progress.totalBytes = result.totalMeasure.bytes;
            progress.totalItems = result.totalMeasure.items;
            progress.baseBytes = completedBytes;
            progress.progressedBytes = completedBytes;
            progress.completedItems = completedItems;
            publishProgress(progress, 0, true);
          }
          if (target != nullptr)
            g_object_unref(target);
          g_object_unref(source);
          continue;
        }
        if (request.kind == Kind::Rename) {
          executeRename(
              request,
              sourcePath,
              sourceBefore,
              sourceParent,
              target,
              replaceExisting,
              existingTargetBefore,
              result,
              remember,
              &error
          );
        } else {
          g_autofree char* plannedPath = g_file_get_path(target);
          const auto destinationParent = plannedPath ? parentIdentity(plannedPath) : FileIdentity{};
          const bool sourceIsDir = sourceBefore && S_ISDIR(sourceBefore->mode);
          const bool sourceIsSymlink = sourceBefore && S_ISLNK(sourceBefore->mode);
          const auto firstVerificationResult = result.verification.size();
          bool needStagedTransfer = true;
          if (request.kind == Kind::Move) {
            reportCurrentTransferItem(&progress, source);
            progress.baseBytes = completedBytes;
            progress.progressedBytes = completedBytes;
            progress.completedItems = completedItems;
            if (!transferCheckpoint(&progress)
                || g_cancellable_set_error_if_cancelled(cancellable, &error)) {
              g_cancellable_set_error_if_cancelled(cancellable, &error);
              if (error == nullptr)
                g_set_error_literal(
                    &error,
                    G_IO_ERROR,
                    G_IO_ERROR_CANCELLED,
                    "Operation cancelled"
                );
              result.ok = false;
              needStagedTransfer = false;
            } else if (!replaceExisting) {
              const bool crossDevice = sourceBefore
                  && destinationParent.first != 0
                  && sourceBefore->device != destinationParent.first;
              if (crossDevice) {
                needStagedTransfer = true;
              } else {
                const auto outcome = fs_compat::moveOrPublishEntryNoReplace(
                    sourcePath.c_str(),
                    plannedPath == nullptr ? "" : plannedPath,
                    false,
                    sourceBefore
                        ? std::optional<fs_compat::EntryIdentity>(toCompatIdentity(*sourceBefore))
                        : std::nullopt,
                    sourceIsSymlink
                );
                result.ok = outcome.ok;
                result.mutated |= outcome.destinationCommitted;
                if (outcome.ok) {
                  if (plannedPath)
                    result.committedMoves.push_back({sourcePath, plannedPath});
                  needStagedTransfer = false;
                  if (i == reportRoot && sourceBefore && plannedPath != nullptr) {
                    const auto& committedPath = reportPaths[reportRoot];
                    const auto current = revision(committedPath);
                    if (current) {
                      auto expected = *sourceBefore;
                      expected.changed = current->changed;
                      if (current == expected)
                        remember(
                            sourcePath,
                            committedPath,
                            sourceBefore,
                            current,
                            sourceParent,
                            destinationParent
                        );
                    }
                  }
                  completedBytes += measures[i].bytes;
                  completedItems += measures[i].items;
                  result.completedMeasure.bytes = completedBytes;
                  result.completedMeasure.items = completedItems;
                  progress.baseBytes = completedBytes;
                  progress.progressedBytes = completedBytes;
                  progress.completedItems = completedItems;
                  publishProgress(progress, 0, true);
                } else if (
                    !outcome.splitState && (outcome.savedErrno == EXDEV || outcome.unsupported)
                ) {
                  needStagedTransfer = true;
                } else {
                  needStagedTransfer = false;
                  if (outcome.splitState) {
                    result.message = outcome.message;
                    result.customDescription = outcome.message;
                  }
                  setErrorFromPublishOutcome(outcome, &error);
                }
              }
            } else if (
                sourceBefore
                && destinationParent.first != 0
                && sourceBefore->device == destinationParent.first
            ) {
              std::optional<fs_compat::ReplacementBackup> backup;
              result.ok = allocateReplacementBackup(
                  target,
                  existingTargetBefore,
                  backup,
                  result.message,
                  &error
              );
              result.mutated |= result.ok || !result.message.empty();
              if (!result.ok) {
                needStagedTransfer = false;
              } else {
                const auto outcome = fs_compat::moveOrPublishEntryNoReplace(
                    sourcePath.c_str(),
                    plannedPath == nullptr ? "" : plannedPath,
                    false,
                    sourceBefore
                        ? std::optional<fs_compat::EntryIdentity>(toCompatIdentity(*sourceBefore))
                        : std::nullopt,
                    sourceIsSymlink
                );
                result.ok = outcome.ok;
                result.mutated |= outcome.destinationCommitted;
                if (outcome.ok) {
                  if (plannedPath)
                    result.committedMoves.push_back({sourcePath, plannedPath});
                  needStagedTransfer = false;
                  result.ok = fs_compat::removeOrReportBackup(
                      *backup,
                      "Transferred item, but could not remove the replaced destination backup: ",
                      result.message
                  );
                  if (result.ok) {
                    completedBytes += measures[i].bytes;
                    completedItems += measures[i].items;
                    result.completedMeasure.bytes = completedBytes;
                    result.completedMeasure.items = completedItems;
                    progress.baseBytes = completedBytes;
                    progress.progressedBytes = completedBytes;
                    progress.completedItems = completedItems;
                    publishProgress(progress, 0, true);
                  }
                } else if (
                    !outcome.splitState && (outcome.savedErrno == EXDEV || outcome.unsupported)
                ) {
                  const auto restoreOutcome = fs_compat::moveOrPublishEntryNoReplace(
                      backup->backupPath.c_str(),
                      backup->targetPath.c_str(),
                      true,
                      backup->expectedTarget,
                      true
                  );
                  if (restoreOutcome.ok) {
                    if (backup->usedPrivateContainer && !backup->containerPath.empty())
                      rmdir(backup->containerPath.c_str());
                    g_clear_error(&error);
                    needStagedTransfer = true;
                  } else {
                    setErrorFromPublishOutcome(outcome, &error);
                    needStagedTransfer = false;
                    result.ok = false;
                    result.message =
                        std::string(error == nullptr ? "Operation failed" : error->message)
                        + "; previous destination remains at "
                        + backup->backupPath.string();
                  }
                } else {
                  needStagedTransfer = false;
                  setErrorFromPublishOutcome(outcome, &error);
                  if (outcome.splitState) {
                    result.message = outcome.message
                        + "; previous destination backup remains at "
                        + backup->backupPath.string();
                    result.customDescription = result.message;
                  } else {
                    fs_compat::restoreOrReportBackup(
                        *backup,
                        "Operation failed",
                        error,
                        result.message
                    );
                  }
                }
              }
            }
          }
          if (needStagedTransfer) {
            // Preflight destination capacity and capabilities before transferring potentially large
            // data.
            const auto targetDir = plannedPath != nullptr
                ? std::filesystem::path(plannedPath).parent_path()
                : std::filesystem::path(request.destination);
            const std::uint64_t requiredBytes = requiredDestinationBytes(
                request,
                i,
                measures,
                destinationParents,
                targetDir,
                replaceExisting
            );
            if (!fs_compat::checkDestinationFreeSpace(targetDir, requiredBytes, &error)) {
              result.ok = false;
            } else if (!fs_compat::preflightTransferDestination(
                           targetDir,
                           sourceIsDir,
                           sourceIsSymlink,
                           replaceExisting,
                           &error
                       )) {
              result.ok = false;
            } else {
              // Keep a staged copy private while it may still carry source mode bits,
              // and pin its directory across copy, metadata finalisation and publication.
              PrivateStaging staging((targetDir / ".").string(), ".nythera-partial-XXXXXX");
              const ScopedFd stagingFd{
                  open(staging.directory.c_str(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)
              };
              struct stat stagingState{};
              const auto stagedPath =
                  "/proc/self/fd/" + std::to_string(stagingFd.fd) + "/.nythera-partial-item";
              const auto stagedHookPath = staging.directory + "/.nythera-partial-item";
              GFile* staged = g_file_new_for_path(stagedPath.c_str());
              // Fixed-mode filesystems can expose mkdir(0700) with mount-wide
              // permissions. Ordinary transfers can still use those filesystems.
              const bool stagedWasAbsent = stagingFd.fd >= 0
                  && (geteuid() != 0
                      || (fstat(stagingFd.fd, &stagingState) == 0
                          && stagingState.st_uid == 0
                          && (stagingState.st_mode & (S_IRWXG | S_IRWXO)) == 0))
                  && !entryExistsNoFollow(staged);
              progress.baseBytes = completedBytes;
              progress.progressedBytes = completedBytes;
              progress.completedItems = completedItems;
              std::string verificationDestination = plannedPath ? plannedPath : "";
              if (request.kind == Kind::Duplicate) {
                for (unsigned suffix = 1; suffix < 10000; ++suffix) {
                  verificationDestination = duplicatePath(plannedPath, sourceIsDir, suffix);
                  if (!revision(verificationDestination))
                    break;
                }
              }
              TransferVerification verification{request.verificationAlgorithm, result.verification};
              if (stagedWasAbsent)
                result.ok = copyTreeImpl(
                    source,
                    staged,
                    cancellable,
                    &error,
                    &progress,
                    request.kind == Kind::Move ? CopyMetadata::Move : CopyMetadata::Copy,
                    &verification,
                    verificationDestination
                );
              else {
                g_set_error_literal(
                    &error,
                    G_IO_ERROR,
                    G_IO_ERROR_FAILED,
                    "Could not allocate a private transfer staging directory"
                );
                result.ok = false;
              }
              if (result.ok
                  && (!transferCheckpoint(&progress)
                      || g_cancellable_set_error_if_cancelled(cancellable, &error))) {
                g_cancellable_set_error_if_cancelled(cancellable, &error);
                if (error == nullptr)
                  g_set_error_literal(
                      &error,
                      G_IO_ERROR,
                      G_IO_ERROR_CANCELLED,
                      "Operation cancelled"
                  );
                result.ok = false;
              }
              if (result.ok)
                result.ok = verification.checkSources(&error);
              if (result.ok && revision(sourcePath) != sourceBefore)
                result.ok = verification.fail(
                    {VerificationOutcome::SourceModified, sourcePath, verificationDestination},
                    &error
                );
              g_autofree char* stagePath = g_file_get_path(staged);
              const auto stagedRevision =
                  result.ok && stagePath ? revision(stagePath) : std::nullopt;
              std::optional<fs_compat::ReplacementBackup> backup;
              if (result.ok && replaceExisting) {
                result.ok = allocateReplacementBackup(
                    target,
                    existingTargetBefore,
                    backup,
                    result.message,
                    &error
                );
                result.mutated |= result.ok || !result.message.empty();
              }
              if (result.ok)
                result.ok = verification.checkStagedFiles(&error)
                    && (!replaceExisting || verification.checkSources(&error));
              bool publishSplitState = false;
              bool publishMetadataFailed = false;
              std::string publishSplitMessage;
              if (result.ok && request.kind == Kind::Duplicate) {
                result.ok = false;
                for (unsigned suffix = 1; suffix < 10000; ++suffix) {
                  const auto candidate = duplicatePath(plannedPath, sourceIsDir, suffix);
                  if (!transferCheckpoint(&progress)) {
                    g_cancellable_set_error_if_cancelled(cancellable, &error);
                    if (error == nullptr)
                      g_set_error_literal(
                          &error,
                          G_IO_ERROR,
                          G_IO_ERROR_CANCELLED,
                          "Operation cancelled"
                      );
                    break;
                  }
                  const auto outcome = fs_compat::moveOrPublishEntryNoReplace(
                      stagePath == nullptr ? "" : stagePath,
                      candidate.c_str(),
                      true,
                      stagedRevision ? std::optional<fs_compat::EntryIdentity>(
                                           toCompatIdentity(*stagedRevision)
                                       )
                                     : std::nullopt,
                      sourceIsSymlink,
                      stagedHookPath.c_str()
                  );
                  if (outcome.ok) {
                    reportPaths[reportRoot] = candidate;
                    result.ok = true;
                    break;
                  }
                  if (outcome.splitState) {
                    reportPaths[reportRoot] = candidate;
                    publishSplitState = true;
                    publishMetadataFailed = outcome.metadataFailed;
                    publishSplitMessage = outcome.message;
                    setErrorFromPublishOutcome(outcome, &error);
                    break;
                  }
                  if (outcome.savedErrno != EEXIST) {
                    setErrorFromPublishOutcome(outcome, &error);
                    break;
                  }
                }
                if (!result.ok && !error)
                  reject(&error, "Could not find a free name for the duplicate.");
              } else if (result.ok) {
                const auto outcome = fs_compat::moveOrPublishEntryNoReplace(
                    stagePath == nullptr ? "" : stagePath,
                    plannedPath == nullptr ? "" : plannedPath,
                    true,
                    stagedRevision
                        ? std::optional<fs_compat::EntryIdentity>(toCompatIdentity(*stagedRevision))
                        : std::nullopt,
                    sourceIsSymlink,
                    stagedHookPath.c_str()
                );
                result.ok = outcome.ok;
                if (!outcome.ok) {
                  publishSplitState = outcome.splitState;
                  publishMetadataFailed = outcome.metadataFailed;
                  publishSplitMessage = outcome.message;
                  setErrorFromPublishOutcome(outcome, &error);
                }
              }
              if (request.kind == Kind::Duplicate
                  && (result.ok || publishSplitState)
                  && reportPaths[reportRoot] != verificationDestination) {
                for (std::size_t row = firstVerificationResult; row < result.verification.size();
                     ++row) {
                  auto& path = result.verification[row].destination;
                  path.replace(0, verificationDestination.size(), reportPaths[reportRoot]);
                }
              }
              const bool destinationCommitted = result.ok || publishSplitState;
              result.mutated |= destinationCommitted;
              if (publishSplitState && stagedWasAbsent && entryExistsNoFollow(staged)) {
                cleanupStagedTree(staged);
                if (!publishMetadataFailed && !entryExistsNoFollow(staged)) {
                  // If cleanupStagedTree removed the staged link after linkat succeeded,
                  // the destination is cleanly committed without leftover staging artifacts.
                  result.ok = true;
                  publishSplitState = false;
                  g_clear_error(&error);
                } else {
                  result.message = publishSplitMessage;
                  result.customDescription = publishSplitMessage;
                }
              }
              const bool stableSource = sourceBefore && revision(sourcePath) == sourceBefore;
              bool preserveBackup = publishSplitState && backup.has_value();
              if (result.ok && destinationCommitted && request.kind == Kind::Move) {
                // Check cancellation and remove source before unlinking backup so both
                // copies and any backup stay intact and reportable on partial failure.
                const bool cancelledBeforeCleanup = !transferCheckpoint(&progress)
                    || g_cancellable_set_error_if_cancelled(cancellable, &error);
                if (cancelledBeforeCleanup) {
                  result.ok = false;
                  result.cancelled = true;
                } else {
                  result.ok = verification.checkSources(&error)
                      && verification.removeSources(cancellable, &error, result.mutated);
                  if (result.ok && plannedPath)
                    result.committedMoves.push_back({sourcePath, plannedPath});
                  result.cancelled =
                      error != nullptr && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
                }
                if (!result.ok) {
                  preserveBackup = backup.has_value();
                  const bool sourceStillExists = !sourcePath.empty()
                      ? revision(sourcePath).has_value()
                      : entryExistsNoFollow(source);
                  result.message = std::string("Moved copy remains at ")
                      + (plannedPath == nullptr ? "the destination" : plannedPath)
                      + (sourceStillExists ? "; source still exists at " + sourcePath
                                           : "; source was already removed from " + sourcePath)
                      + (result.cancelled
                             ? " because the move was cancelled before source cleanup finished"
                             : ": "
                                 + std::string(
                                     error == nullptr ? "could not remove source" : error->message
                                 ))
                      + (!backup ? std::string{}
                                 : "; previous destination backup remains at "
                                 + backup->backupPath.string());
                  result.customDescription = result.message;
                }
              }
              if (!result.ok && backup && !preserveBackup) {
                fs_compat::restoreOrReportBackup(
                    *backup,
                    "Operation failed",
                    error,
                    result.message
                );
              } else if (result.ok && backup) {
                result.ok = fs_compat::removeOrReportBackup(
                    *backup,
                    "Transferred item, but could not remove the replaced destination backup: ",
                    result.message
                );
              }
              if (!destinationCommitted && stagedWasAbsent && entryExistsNoFollow(staged)) {
                cleanupStagedTree(staged);
              }
              if (!result.ok
                  && !destinationCommitted
                  && error != nullptr
                  && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE)) {
                const auto available = fs_compat::queryAvailableBytes(targetDir);
                const auto msg =
                    fs_compat::formatInsufficientSpaceMessage(measures[i].bytes, available);
                g_clear_error(&error);
                g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, msg.c_str());
                if (result.verification.size() > firstVerificationResult)
                  result.verification.back().detail = msg;
              }
              if (result.ok) {
                if (!replaceExisting && isCopy(request.kind) && i == reportRoot && stagedRevision) {
                  const auto& committedPath = reportPaths[reportRoot];
                  const auto current = revision(committedPath);
                  auto expected = *stagedRevision;
                  if (current) {
                    expected.changed = current->changed;
                    if (current == expected) {
                      if (stableSource)
                        remember(
                            sourcePath,
                            committedPath,
                            sourceBefore,
                            current,
                            sourceParent,
                            destinationParent
                        );
                      if (request.kind == Kind::Duplicate)
                        reportEntries[reportRoot] =
                            CompletedEntry{committedPath, current->device, current->inode};
                    }
                  }
                }
                completedBytes += measures[i].bytes;
                completedItems += measures[i].items;
                result.completedMeasure.bytes = completedBytes;
                result.completedMeasure.items = completedItems;
                progress.baseBytes = completedBytes;
                progress.progressedBytes = completedBytes;
                progress.completedItems = completedItems;
                publishProgress(progress, 0, true);
              }
              if (!result.ok
                  && !destinationCommitted
                  && result.verification.size() > firstVerificationResult
                  && result.verification.back().outcome != VerificationOutcome::Verified
                  && result.verification.back().outcome != VerificationOutcome::Cancelled) {
                result.failedTransfers.push_back({sourcePath, verificationDestination});
                if (verificationFailure.empty())
                  verificationFailure = result.verification.back().detail;
                g_clear_error(&error);
                reportFailed[reportRoot] = true;
                g_object_unref(staged);
                g_object_unref(target);
                g_object_unref(source);
                continue;
              }
              g_object_unref(staged);
            }
          }
        }
        if (!result.ok) {
          if (result.message.empty())
            fail("Operation failed");
          else {
            result.cancelled |=
                error != nullptr && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
            g_clear_error(&error);
          }
        }
        if (isTransfer(request.kind)) {
          if (result.ok) {
            reportTransferred[reportRoot] = true;
            if (request.kind != Kind::Duplicate
                && !reportEntries[reportRoot]
                && reportPathSet[reportRoot]) {
              struct stat state{};
              if (lstat(reportPaths[reportRoot].c_str(), &state) == 0)
                reportEntries[reportRoot] = CompletedEntry{
                    reportPaths[reportRoot],
                    static_cast<std::uint64_t>(state.st_dev),
                    static_cast<std::uint64_t>(state.st_ino)
                };
            }
          } else
            reportFailed[reportRoot] = true;
        }
        if (target != nullptr)
          g_object_unref(target);
        g_object_unref(source);
      }
      if (result.message.empty() && request.kind == Kind::Move) {
        // Remove only empty merged source directories. Skipped children remain
        // at the source, and cancellation/failure never triggers recursive cleanup.
        for (std::size_t index = mergedMoveDirectories.size(); index > 0; --index) {
          const auto root = mergedMoveRoots[index - 1];
          const auto& merged = mergedMoveDirectories[index - 1];
          GFile* directory = g_file_new_for_path(merged.source.c_str());
          GError* cleanupError = nullptr;
          bool removed = false;
          if (const int injectedErrno = fs_compat::invokeRemoveEntryHook(merged.source.c_str());
              injectedErrno != 0) {
            g_set_error_literal(
                &cleanupError,
                G_IO_ERROR,
                g_io_error_from_errno(injectedErrno),
                g_strerror(injectedErrno)
            );
          } else {
            removed = g_file_delete(directory, cancellable, &cleanupError);
          }
          result.mutated |= removed;
          if (removed)
            result.committedMoves.push_back(merged);
          if (!removed && !g_error_matches(cleanupError, G_IO_ERROR, G_IO_ERROR_NOT_EMPTY)) {
            result.ok = false;
            reportFailed[root] = true;
            const std::string& mergedDestination =
                root < reportPaths.size() && !reportPaths[root].empty() ? reportPaths[root]
                                                                        : request.destination;
            const auto& remainingSource = merged.source;
            result.cancelled |= cleanupError != nullptr
                && g_error_matches(cleanupError, G_IO_ERROR, G_IO_ERROR_CANCELLED);
            result.message = "Merged items remain at ";
            result.message.append(mergedDestination)
                .append("; source directory still exists at ")
                .append(remainingSource)
                .append(": ")
                .append(
                    cleanupError == nullptr ? "could not remove source directory"
                                            : cleanupError->message
                );
            result.customDescription = result.message;
          }
          g_clear_error(&cleanupError);
          g_object_unref(directory);
          if (!result.message.empty())
            break;
        }
      } else if (request.kind == Kind::Move && !mergedMoveRoots.empty()) {
        // A later top-level error/cancellation prevents merged source-directory
        // cleanup, so those merge roots are not fully completed move entries.
        for (const auto root : mergedMoveRoots)
          reportFailed[root] = true;
      }
      if (isTransfer(request.kind)) {
        for (std::size_t root = 0; root < reportPaths.size(); ++root) {
          if (!reportTransferred[root] || reportFailed[root])
            continue;
          if (request.kind == Kind::Move && root < request.sources.size())
            result.movedSources.push_back(request.sources[root]);
          if (!reportEntries[root])
            continue;
          struct stat state{};
          const auto& entry = *reportEntries[root];
          if (lstat(entry.path.c_str(), &state) == 0
              && static_cast<std::uint64_t>(state.st_dev) == entry.device
              && static_cast<std::uint64_t>(state.st_ino) == entry.inode)
            result.completedEntries.push_back(entry);
        }
      }
      if (!verificationFailure.empty() && result.message.empty())
        result.message = std::move(verificationFailure);
      result.ok = result.message.empty();
      return result;
    }
  } // namespace

  Result executeLocalOperation(
      Request& request,
      GCancellable* cancellable,
      FileTransferPauseState* pause,
      const Callbacks& callbacks
  ) {
    Result result;
    if (isProtectedRead(request.kind) || request.kind == Kind::SaveProtectedFile)
      return executeProtectedFile(request, cancellable, pause, callbacks.transfer);
    if (request.kind == Kind::ModifyProperties) {
      if (!request.properties) {
        result.message = "Missing Properties request.";
        return result;
      }
      result.properties = executePropertyRequest(
          *request.properties,
          [cancellable] { return g_cancellable_is_cancelled(cancellable) != FALSE; },
          [&](const PropertyResult& progress) {
            if (callbacks.transfer.report) {
              const auto done = progress.succeeded + progress.failed + progress.skipped;
              callbacks.transfer.report(0, 0, done, done, 0);
            }
          }
      );
      result.ok = result.properties->ok();
      result.cancelled = result.properties->cancelled;
      result.mutated = result.properties->succeeded != 0 || result.properties->ownershipEffects;
      result.message = result.properties->summary();
      return result;
    }
    switch (request.kind) {
    case Kind::CreateFolder:
    case Kind::CreateFile:
    case Kind::CreateSymlink:
      return executeCreateItem(request, cancellable, callbacks);
    case Kind::Delete:
      return executeDelete(request, cancellable, pause, callbacks);
    default:
      return executeTransfer(request, cancellable, pause, callbacks);
    }
  }
} // namespace filemanager::file_operation_engine

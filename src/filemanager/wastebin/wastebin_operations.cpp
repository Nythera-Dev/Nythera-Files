#include "filemanager/wastebin/wastebin_operations.h"

#include "filemanager/config/files_runtime_state.h"
#include "filemanager/config/runtime_file_lock.h"
#include "filemanager/interaction/file_interaction.h"
#include "filemanager/navigation/file_breadcrumbs.h"
#include "filemanager/operations/fs_compat.h"
#include "filemanager/wastebin/wastebin_fallback.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <ranges>
#include <sstream>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <unordered_set>

namespace filemanager::wastebin_operations {
  namespace {
    constexpr std::string_view kSmbTrashPrefix = "nythera-smb-";
  }

  std::string smbTrashItemId(std::string_view leaf) {
    // GVfs escapes the mount path into the native Trash entry's basename.
    if (const auto separator = leaf.find_last_of('\\'); separator != std::string_view::npos)
      leaf.remove_prefix(separator + 1);
    if (!leaf.starts_with(kSmbTrashPrefix))
      return {};
    const std::string id(leaf.substr(kSmbTrashPrefix.size()));
    return g_uuid_string_is_valid(id.c_str()) ? id : std::string{};
  }

  namespace {
    namespace engine = file_operation_engine;
    using Kind = FileOperationKind;
    using engine::cleanupStagedTree;
    using engine::ConflictAction;
    using engine::ConflictDecision;
    using engine::copyTree;
    using engine::entryExistsNoFollow;
    using engine::FileIdentity;
    using engine::FileTransferPauseState;
    using engine::measureTree;
    using engine::parentIdentity;
    using engine::PrivateStaging;
    using engine::publishProgress;
    using engine::reject;
    using engine::removeTree;
    using engine::revision;
    using engine::setErrorFromPublishOutcome;
    using engine::toCompatIdentity;
    using engine::transferCheckpoint;
    using engine::TransferMeasure;
    using engine::TransferProgress;

    using MountAttempt = wastebin_fallback::MountWastebinAttempt;

    std::string mountTrashName() { return ".Trash-" + std::to_string(geteuid()); }

    bool validSharePath(const std::filesystem::path& relative) {
      if (relative.empty() || relative.is_absolute())
        return false;
      for (const auto& part : relative) {
        const auto& name = part.native();
        if (name.empty()
            || name == "."
            || name == ".."
            || name.find_first_of("\\:") != std::string::npos
            || !filemanager::invalidFileNameReason(name).empty())
          return false;
      }
      const auto& first = relative.begin()->native();
      return g_ascii_strcasecmp(first.c_str(), ".Trash") != 0
          && g_ascii_strncasecmp(first.c_str(), ".Trash-", 7) != 0;
    }

    bool isDirectory(GFile* file, GCancellable* cancellable) {
      return g_file_query_file_type(file, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancellable)
          == G_FILE_TYPE_DIRECTORY;
    }

    bool hasSmbTrash(GFile* root, GCancellable* cancellable) {
      if (!g_file_has_uri_scheme(root, "smb"))
        return false;
      g_autoptr(GFile) trash = g_file_get_child(root, mountTrashName().c_str());
      g_autoptr(GFile) files = g_file_get_child(trash, "files");
      g_autoptr(GFile) info = g_file_get_child(trash, "info");
      return isDirectory(trash, cancellable)
          && isDirectory(files, cancellable)
          && isDirectory(info, cancellable);
    }

    GFile* resolveSharePath(GFile* root, const std::filesystem::path& relative) {
      GFile* child = G_FILE(g_object_ref(root));
      for (const auto& part : relative) {
        auto* next = g_file_get_child(child, part.c_str());
        g_object_unref(child);
        child = next;
      }
      return child;
    }

    // Resolve a selected Wastebin URI through the live SMB mount. Do not accept
    // arbitrary SMB paths as trash items, even if a metadata filename is provided.
    std::filesystem::path smbTrashShare(const std::string& uri) {
      if (!uri.starts_with("smb://") || wastebin_fallback::productionWastebinForbidden())
        return {};
      g_autoptr(GFile) item = g_file_new_for_uri(uri.c_str());
      g_autofree char* path = g_file_get_path(item);
      if (!path)
        return {};
      const std::filesystem::path local(path);
      auto root = smbGvfsMountRoot(local);
      if (root.empty()
          || !validSharePath(local.lexically_relative(root / mountTrashName() / "files")))
        return {};
      return root;
    }

    GFile* smbTrashInfo(GFile* root, const std::string& name) {
      g_autoptr(GFile) info =
          resolveSharePath(root, std::filesystem::path(mountTrashName()) / "info");
      return g_file_get_child(info, (name + ".trashinfo").c_str());
    }

    std::string readTrashMetadata(GFile* info, GCancellable* cancellable) {
      if (g_file_query_file_type(info, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, cancellable)
          != G_FILE_TYPE_REGULAR)
        return {};
      g_autoptr(GFileInputStream) stream = g_file_read(info, cancellable, nullptr);
      if (!stream)
        return {};
      std::array<char, 65536> buffer;
      gsize size = 0;
      if (!g_input_stream_read_all(
              G_INPUT_STREAM(stream),
              buffer.data(),
              buffer.size(),
              &size,
              cancellable,
              nullptr
          )
          || size == buffer.size())
        return {};
      return {buffer.data(), size};
    }

    std::filesystem::path trashOriginalFromMetadata(std::string_view metadata) {
      g_autoptr(GKeyFile) record = g_key_file_new();
      if (metadata.empty()
          || !g_key_file_load_from_data(
              record,
              metadata.data(),
              metadata.size(),
              G_KEY_FILE_NONE,
              nullptr
          ))
        return {};
      g_autofree char* encoded = g_key_file_get_value(record, "Trash Info", "Path", nullptr);
      g_autofree char* decoded = encoded ? g_uri_unescape_string(encoded, nullptr) : nullptr;
      if (!decoded || !validSharePath(decoded))
        return {};
      return decoded;
    }

    bool removeSmbTrashTree(GFile* file, GCancellable* cancellable, GError** error, bool& mutated) {
      // As in Nautilus, let GIO try deletion before treating an entry as a
      // directory. GVfs SMB may follow server-side links even during deletion.
      g_autoptr(GError) deleteError = nullptr;
      if (g_file_delete(file, cancellable, &deleteError)) {
        mutated = true;
        return true;
      }
      if (!g_error_matches(deleteError, G_IO_ERROR, G_IO_ERROR_NOT_EMPTY)) {
        g_propagate_error(error, g_steal_pointer(&deleteError));
        return false;
      }

      g_autoptr(GError) enumerateError = nullptr;
      g_autoptr(GFileEnumerator) children = g_file_enumerate_children(
          file,
          G_FILE_ATTRIBUTE_STANDARD_NAME,
          G_FILE_QUERY_INFO_NONE,
          cancellable,
          &enumerateError
      );
      if (children) {
        while (auto* next = g_file_enumerator_next_file(children, cancellable, &enumerateError)) {
          g_autoptr(GFileInfo) info = next;
          g_autoptr(GFile) child = g_file_enumerator_get_child(children, info);
          if (!removeSmbTrashTree(child, cancellable, error, mutated))
            return false;
        }
      }
      if (enumerateError) {
        g_propagate_error(error, g_steal_pointer(&enumerateError));
        return false;
      }
      const bool removed = g_file_delete(file, cancellable, error);
      mutated |= removed;
      return removed;
    }

    MountAttempt trashOnSmb(
        const std::string& path,
        GCancellable* cancellable,
        GError** error,
        std::vector<engine::CompletedEntry>& completed
    ) {
      if (wastebin_fallback::productionWastebinForbidden())
        return MountAttempt::NotApplicable;
      const auto mount = smbGvfsMountRoot(path);
      if (mount.empty())
        return MountAttempt::NotApplicable;
      const auto relative = std::filesystem::path(path).lexically_relative(mount);
      if (!validSharePath(relative))
        return MountAttempt::NotApplicable;
      g_autoptr(GFile) root = g_file_new_for_path(mount.c_str());
      if (!hasSmbTrash(root, cancellable))
        return MountAttempt::Unavailable;

      // A unique basename and exclusive sidecar creation avoid collisions with
      // other SMB clients and the NFS Wastebin's numbered reservations.
      g_autofree char* uuid = g_uuid_string_random();
      const auto leaf = std::string(kSmbTrashPrefix) + uuid;
      g_autoptr(GFile) sidecar = smbTrashInfo(root, leaf);
      g_autoptr(GFile) target =
          resolveSharePath(root, std::filesystem::path(mountTrashName()) / "files" / leaf);
      g_autoptr(GError) reservationError = nullptr;
      g_autoptr(GFileOutputStream) stream =
          g_file_create(sidecar, G_FILE_CREATE_PRIVATE, cancellable, &reservationError);
      if (!stream) {
        if (!g_error_matches(reservationError, G_IO_ERROR, G_IO_ERROR_CANCELLED))
          return MountAttempt::Unavailable;
        g_propagate_error(error, g_steal_pointer(&reservationError));
        return MountAttempt::Failed;
      }

      const auto encoded = wastebin_fallback::encodeTrashInfoPath(relative);
      const auto date = wastebin_fallback::formatTrashDeletionDate(std::time(nullptr));
      const auto metadata = "[Trash Info]\nPath=" + encoded + "\nDeletionDate=" + date + "\n";
      if (!g_output_stream_write_all(
              G_OUTPUT_STREAM(stream),
              metadata.data(),
              metadata.size(),
              nullptr,
              cancellable,
              error
          )
          || !g_output_stream_close(G_OUTPUT_STREAM(stream), cancellable, error)) {
        (void)g_output_stream_close(G_OUTPUT_STREAM(stream), nullptr, nullptr);
        (void)g_file_delete(sidecar, nullptr, nullptr);
        return MountAttempt::Failed;
      }
      g_autoptr(GFile) source = resolveSharePath(root, relative);
      if (g_file_move(
              source,
              target,
              static_cast<GFileCopyFlags>(
                  G_FILE_COPY_NO_FALLBACK_FOR_MOVE | G_FILE_COPY_NOFOLLOW_SYMLINKS
              ),
              cancellable,
              nullptr,
              nullptr,
              error
          )) {
        g_autofree char* published = g_file_get_path(target);
        if (published != nullptr)
          completed.push_back({.path = published});
        return MountAttempt::Moved;
      }

      // On an indeterminate network failure keep the metadata. A later scan
      // will expose the entry if the server completed the rename.
      g_autoptr(GError) checkError = nullptr;
      g_autoptr(GFileInfo) destination = g_file_query_info(
          target,
          G_FILE_ATTRIBUTE_STANDARD_TYPE,
          G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
          nullptr,
          &checkError
      );
      if (!destination && g_error_matches(checkError, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
        (void)g_file_delete(sidecar, nullptr, nullptr);
        if (error
            && (g_error_matches(*error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED)
                || g_error_matches(*error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED)))
          return MountAttempt::Unavailable;
      }
      return MountAttempt::Failed;
    }

    bool operateSmbTrash(
        const std::string& uri,
        const std::filesystem::path& mount,
        bool purge,
        const std::string& destinationDirectory,
        GCancellable* cancellable,
        GError** error,
        bool& mutated
    ) {
      g_autoptr(GFile) root = g_file_new_for_path(mount.c_str());
      g_autoptr(GFile) source = g_file_new_for_uri(uri.c_str());
      if (!hasSmbTrash(root, cancellable))
        return reject(error, "The SMB Wastebin is unavailable.");
      g_autofree char* sourcePath = g_file_get_path(source);
      if (!sourcePath)
        return reject(error, "Invalid SMB Wastebin item.");
      const auto stored =
          std::filesystem::path(sourcePath).lexically_relative(mount / mountTrashName() / "files");
      if (!validSharePath(stored))
        return reject(error, "Invalid SMB Wastebin item.");
      auto part = stored.begin();
      g_autoptr(GFile) info = smbTrashInfo(root, part->string());
      auto relative = trashOriginalFromMetadata(readTrashMetadata(info, cancellable));
      if (relative.empty()) {
        // The same entry may already have been purged through its NFS mount.
        if (purge) {
          g_autoptr(GError) missing = nullptr;
          g_autoptr(GFileInfo) payload = g_file_query_info(
              source,
              G_FILE_ATTRIBUTE_STANDARD_TYPE,
              G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
              cancellable,
              &missing
          );
          if (!payload && g_error_matches(missing, G_IO_ERROR, G_IO_ERROR_NOT_FOUND))
            return true;
        }
        return reject(
            error,
            "Original location metadata is unavailable or invalid for this SMB Wastebin item."
        );
      }
      const bool topLevel = stored == stored.filename();
      while (++part != stored.end())
        relative /= *part;
      if (!purge) {
        g_autoptr(GFile) parent = destinationDirectory.empty()
            ? resolveSharePath(root, relative.parent_path())
            : g_file_new_for_path(destinationDirectory.c_str());
        if (!isDirectory(parent, cancellable))
          return reject(
              error,
              "The original folder is unavailable. Use Restore to… to choose a folder."
          );
        const auto basename = relative.filename();
        const bool isDir = isDirectory(source, cancellable);
        const auto initialRevision = revision(sourcePath);
        if (!initialRevision)
          return reject(error, "Could not verify the SMB Wastebin source before restoring.");
        const auto stem = isDir ? basename.string() : basename.stem().string();
        const auto ext = isDir ? std::string{} : basename.extension().string();
        for (unsigned suffix = 0;; ++suffix) {
          if (suffix == 10000)
            return reject(error, "Could not find an available restore name.");
          auto candidate = basename.string();
          if (suffix != 0) {
            candidate = stem;
            candidate.append(" (").append(std::to_string(suffix)).append(")").append(ext);
          }
          g_autoptr(GFile) target = g_file_get_child(parent, candidate.c_str());
          g_autoptr(GError) copyError = nullptr;
          // The SMB rename path may unlink a concurrently created destination.
          // Copy with exclusive creation, and remove the trash item only after
          // the transfer has completed.
          if (copyTree(
                  source,
                  target,
                  cancellable,
                  &copyError,
                  nullptr,
                  engine::CopyMetadata::Copy
              )) {
            mutated = true;
            if (revision(sourcePath) != initialRevision)
              return reject(
                  error,
                  "The SMB Wastebin item changed during restore; the source was kept."
              );
            break;
          }
          if (g_error_matches(copyError, G_IO_ERROR, G_IO_ERROR_EXISTS))
            continue;
          if (copyError)
            g_propagate_error(error, g_steal_pointer(&copyError));
          else
            reject(error, "Could not copy the SMB Wastebin item to its restore destination.");
          return false;
        }
      }
      if (!removeSmbTrashTree(source, cancellable, error, mutated))
        return false;
      return !topLevel || g_file_delete(info, cancellable, error);
    }

    bool queryTrashOriginalPath(
        GFile* file,
        GCancellable* cancellable,
        std::string& path,
        std::string& queryError
    ) {
      GError* error = nullptr;
      GFileInfo* info = g_file_query_info(
          file,
          "trash::orig-path",
          G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
          cancellable,
          &error
      );
      if (info == nullptr && error != nullptr)
        queryError = error->message;
      g_clear_error(&error);
      if (info == nullptr)
        return false;
      const char* original = g_file_info_get_attribute_byte_string(info, "trash::orig-path");
      if (original != nullptr && original[0] == '/')
        path = original;
      g_object_unref(info);
      return !path.empty();
    }

    bool gioOriginalPath(
        const std::string& uri,
        GCancellable* cancellable,
        std::string& path,
        std::string& message
    ) {
      if (wastebin_fallback::productionWastebinForbidden()) {
        path.clear();
        message = "Production Wastebin metadata access is disabled in test isolation mode.";
        return false;
      }
      GFile* current = g_file_new_for_uri(uri.c_str());
      std::vector<std::string> suffix;
      std::string lastQueryError;
      GFile* trashRoot = g_file_new_for_uri("trash:///");
      while (current != nullptr) {
        path.clear();
        if (queryTrashOriginalPath(current, cancellable, path, lastQueryError)) {
          for (const auto& component : std::views::reverse(suffix))
            path = (std::filesystem::path(path) / component).string();
          g_object_unref(current);
          g_object_unref(trashRoot);
          return true;
        }
        GFile* parent = g_file_get_parent(current);
        if (parent == nullptr)
          break;
        char* name = g_file_get_basename(current);
        if (name != nullptr)
          suffix.emplace_back(name);
        g_free(name);
        g_object_unref(current);
        current = parent;
        if (g_file_equal(current, trashRoot)) {
          g_object_unref(current);
          current = nullptr;
          break;
        }
      }
      if (current != nullptr)
        g_object_unref(current);
      g_object_unref(trashRoot);
      message = lastQueryError.empty()
          ? "Original location metadata is unavailable for this Wastebin item."
          : lastQueryError;
      return false;
    }

    bool gioEnumerateTrash(
        GCancellable* cancellable,
        std::vector<std::string>& uris,
        std::string& message
    ) {
      if (wastebin_fallback::productionWastebinForbidden()) {
        uris.clear();
        message = "Production Wastebin access is disabled in test isolation mode.";
        return false;
      }
      GFile* root = g_file_new_for_uri("trash:///");
      GError* error = nullptr;
      GFileEnumerator* entries = g_file_enumerate_children(
          root,
          G_FILE_ATTRIBUTE_STANDARD_NAME,
          G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
          cancellable,
          &error
      );
      if (entries == nullptr) {
        message = error == nullptr ? "Could not enumerate the Wastebin." : error->message;
        g_clear_error(&error);
        g_object_unref(root);
        return false;
      }
      while (GFileInfo* child = g_file_enumerator_next_file(entries, cancellable, &error)) {
        GFile* item = g_file_get_child(root, g_file_info_get_name(child));
        char* uri = g_file_get_uri(item);
        if (uri != nullptr)
          uris.emplace_back(uri);
        g_free(uri);
        g_object_unref(item);
        g_object_unref(child);
      }
      const bool ok = error == nullptr;
      if (!ok)
        message = error->message;
      g_clear_error(&error);
      g_object_unref(entries);
      g_object_unref(root);
      return ok;
    }

    bool isTrashUri(const std::string& uri) {
      GFile* item = g_file_new_for_uri(uri.c_str());
      char* resolvedUri = g_file_get_uri(item);
      const bool valid = resolvedUri != nullptr && g_str_has_prefix(resolvedUri, "trash:");
      g_free(resolvedUri);
      g_object_unref(item);
      return valid;
    }

    bool isDirectTrashChild(const std::string& uri) {
      GFile* item = g_file_new_for_uri(uri.c_str());
      GFile* parent = g_file_get_parent(item);
      GFile* root = g_file_new_for_uri("trash:///");
      const bool direct = parent != nullptr && g_file_equal(parent, root);
      if (parent != nullptr)
        g_object_unref(parent);
      g_object_unref(root);
      g_object_unref(item);
      return direct;
    }

    bool gioMoveWithBackup(
        GFile* source,
        GFile* target,
        GFileType incomingType,
        bool replace,
        const std::optional<fs_compat::EntryIdentity>& expectedTarget,
        GCancellable* cancellable,
        std::string& message,
        bool& mutated
    ) {
      GError* error = nullptr;
      std::optional<fs_compat::ReplacementBackup> backup;
      bool backupMoved = false;
      bool preserveBackup = false;
      bool ok = true;
      g_autofree char* sourcePath = g_file_get_path(source);
      g_autofree char* targetPath = g_file_get_path(target);
      const bool isDirectory = incomingType == G_FILE_TYPE_DIRECTORY;
      const bool isSymlink = incomingType == G_FILE_TYPE_SYMBOLIC_LINK;
      TransferMeasure copyMeasure{};
      bool hasCopyMeasure = false;

      if (sourcePath == nullptr && targetPath != nullptr) {
        ok = measureTree(source, cancellable, copyMeasure, &error);
        hasCopyMeasure = ok;
        if (ok) {
          ok = fs_compat::checkDestinationFreeSpace(
              std::filesystem::path(targetPath).parent_path(),
              copyMeasure.bytes,
              &error
          );
        }
        if (ok) {
          ok = fs_compat::preflightTransferDestination(
              std::filesystem::path(targetPath).parent_path(),
              isDirectory,
              isSymlink,
              replace,
              &error
          );
        }
      }
      if (ok && replace) {
        ok = fs_compat::allocateReplacementBackup(
            targetPath,
            expectedTarget,
            backup,
            message,
            &error
        );
        backupMoved = ok;
        mutated |= ok || !message.empty();
      }
      if (ok) {
        int directErrno = 0;
        if (sourcePath != nullptr && targetPath != nullptr) {
          const auto outcome = fs_compat::moveOrPublishEntryNoReplace(
              sourcePath,
              targetPath,
              false,
              std::nullopt,
              true
          );
          ok = outcome.ok;
          directErrno = outcome.savedErrno;
          mutated |= outcome.destinationCommitted;
          if (outcome.splitState) {
            preserveBackup = backupMoved;
            message = outcome.message
                + (backupMoved
                       ? "; previous destination backup remains at " + backup->backupPath.string()
                       : std::string{});
          } else if (!ok) {
            setErrorFromPublishOutcome(outcome, &error);
          }
        } else {
          ok = false;
        }
        if (!ok && !preserveBackup && (sourcePath == nullptr || directErrno == EXDEV)) {
          g_clear_error(&error);
          GFile* parent = g_file_get_parent(target);
          if (parent == nullptr) {
            g_set_error_literal(
                &error,
                G_IO_ERROR,
                G_IO_ERROR_FAILED,
                "Could not resolve the destination parent folder."
            );
          } else {
            g_autofree char* parentPath = g_file_get_path(parent);
            std::string parentDir = parentPath != nullptr ? parentPath : std::string{};
            bool preflightOk = parentPath != nullptr;
            if (preflightOk && !hasCopyMeasure) {
              preflightOk = measureTree(source, cancellable, copyMeasure, &error);
              hasCopyMeasure = preflightOk;
            }
            if (preflightOk)
              preflightOk =
                  fs_compat::checkDestinationFreeSpace(parentDir, copyMeasure.bytes, &error);
            if (preflightOk)
              preflightOk = fs_compat::preflightTransferDestination(
                  parentDir,
                  isDirectory,
                  isSymlink,
                  replace,
                  &error
              );
            if (!preflightOk) {
              g_object_unref(parent);
            } else {
              char* uuid = g_uuid_string_random();
              char* leaf = g_strdup_printf(".nythera-restore-%s", uuid);
              GFile* staged = g_file_get_child(parent, leaf);
              g_free(leaf);
              g_free(uuid);
              g_object_unref(parent);
              const bool absent = !g_file_query_exists(staged, cancellable);
              g_autofree char* stagedPath = g_file_get_path(staged);
              bool destinationCommitted = false;
              if (!absent) {
                g_set_error_literal(
                    &error,
                    G_IO_ERROR,
                    G_IO_ERROR_EXISTS,
                    "Could not allocate a temporary restore destination."
                );
              } else if (!copyTree(
                             source,
                             staged,
                             cancellable,
                             &error,
                             nullptr,
                             engine::CopyMetadata::DirectoryModeAndTimes
                         )) {
                // Preserve the source when staging fails.
              } else {
                const auto outcome = fs_compat::moveOrPublishEntryNoReplace(
                    stagedPath,
                    targetPath,
                    true,
                    std::nullopt,
                    true
                );
                destinationCommitted = outcome.destinationCommitted;
                mutated |= destinationCommitted;
                if (outcome.splitState) {
                  preserveBackup = backupMoved;
                  message = outcome.message
                      + "; source remains in Wastebin"
                      + (backupMoved ? "; previous destination backup remains at "
                                 + backup->backupPath.string()
                                     : std::string{});
                } else if (!outcome.ok) {
                  setErrorFromPublishOutcome(outcome, &error);
                } else {
                  // Production sources are trash:// GFiles, so recursive semantics
                  // remain owned by that backend. Local recursion is limited to the
                  // explicit isolated provider seam used by tests.
                  ok = g_file_has_uri_scheme(source, "trash")
                      ? g_file_delete(source, nullptr, &error)
                      : removeTree(source, nullptr, &error);
                  if (!ok && error == nullptr)
                    g_set_error_literal(
                        &error,
                        G_IO_ERROR,
                        G_IO_ERROR_FAILED,
                        "Restored a copy but could not remove the original Wastebin item."
                    );
                  if (!ok) {
                    preserveBackup = backupMoved;
                    message = std::string("A restored copy remains at ")
                        + (targetPath == nullptr ? "the destination" : targetPath)
                        + "; the original could not be removed from Wastebin"
                        + (backupMoved ? "; previous destination backup remains at "
                                   + backup->backupPath.string()
                                       : std::string{});
                  }
                }
              }
              if (!destinationCommitted && absent && g_file_query_exists(staged, nullptr)) {
                cleanupStagedTree(staged);
              }
              if (!ok
                  && !destinationCommitted
                  && error != nullptr
                  && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE)) {
                const auto available = fs_compat::queryAvailableBytes(parentDir);
                const auto formatted =
                    fs_compat::formatInsufficientSpaceMessage(copyMeasure.bytes, available);
                g_clear_error(&error);
                g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, formatted.c_str());
              }
              g_object_unref(staged);
            }
          }
        }
      }
      if (!ok && backupMoved && !preserveBackup && backup) {
        fs_compat::restoreOrReportBackup(*backup, "Restore failed", error, message);
      }
      if (!ok && message.empty())
        message = error == nullptr ? "Could not restore Wastebin item." : error->message;
      g_clear_error(&error);
      if (ok && backup) {
        ok = fs_compat::removeOrReportBackup(
            *backup,
            "Restored item, but could not remove the replaced destination backup: ",
            message
        );
      }
      return ok;
    }

  } // namespace
  std::vector<SmbTrashEntry> listSmbTrashEntries(GCancellable* cancellable) {
    std::vector<SmbTrashEntry> result;
    std::unordered_set<std::string> seenIds;
    if (wastebin_fallback::productionWastebinForbidden())
      return result;

    const auto gvfs = std::filesystem::path(g_get_user_runtime_dir()) / "gvfs";
    std::error_code ec;
    std::filesystem::directory_iterator mount(gvfs, ec), end;
    for (; !ec && mount != end && !g_cancellable_is_cancelled(cancellable); mount.increment(ec)) {
      const auto path = mount->path();
      if (smbGvfsMountRoot(path) != path)
        continue;
      g_autoptr(GFile) root = g_file_new_for_path(path.c_str());
      if (!hasSmbTrash(root, cancellable))
        continue;
      g_autoptr(GFile) files =
          resolveSharePath(root, std::filesystem::path(mountTrashName()) / "files");
      g_autoptr(GFileEnumerator) enumerator = g_file_enumerate_children(
          files,
          "standard::name,standard::type,standard::size,standard::content-type,"
          "time::modified,time::created,time::access",
          G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
          cancellable,
          nullptr
      );
      if (!enumerator)
        continue;
      while (!g_cancellable_is_cancelled(cancellable)) {
        auto* next = g_file_enumerator_next_file(enumerator, cancellable, nullptr);
        if (!next)
          break;
        std::shared_ptr<GFileInfo> info(next, g_object_unref);
        const char* name = g_file_info_get_name(info.get());
        if (!name || !validSharePath(name))
          continue;
        g_autoptr(GFile) sidecar = smbTrashInfo(root, name);
        const auto relative = trashOriginalFromMetadata(readTrashMetadata(sidecar, cancellable));
        if (relative.empty())
          continue;
        if (const auto id = smbTrashItemId(name); !id.empty() && !seenIds.insert(id).second)
          continue;
        g_autoptr(GFile) item = g_file_get_child(files, name);
        g_autofree char* uri = g_file_get_uri(item);
        if (uri)
          result.push_back({uri, (path / relative).string(), std::move(info)});
      }
    }
    return result;
  }

  Result execute(
      FileOperationKind kind,
      const std::vector<std::string>& sources,
      const std::string& destinationDirectory,
      const Backend& backend,
      const file_operation_engine::ConflictResolver& conflictResolver,
      const file_operation_engine::TransferCallbacks& transferCallbacks,
      GCancellable* cancellable,
      file_operation_engine::FileTransferPauseState* pause
  ) {
    Result result;
    GError* error = nullptr;
    const auto fail = [&](const char* fallback) {
      result.ok = false;
      result.message = error == nullptr ? fallback : error->message;
      result.cancelled =
          error != nullptr && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
      g_clear_error(&error);
    };
    TransferProgress progress{
        .callbacks = transferCallbacks,
        .pause = pause,
        .cancellable = cancellable
    };
    if (kind == Kind::Restore || kind == Kind::EmptyWastebin) {
      std::vector<std::string> uris = sources;
      if (kind == Kind::EmptyWastebin && sources.empty()) {
        const bool enumerated = backend.enumerateTopLevel
            ? backend.enumerateTopLevel(cancellable, uris, result.message)
            : gioEnumerateTrash(cancellable, uris, result.message);
        if (!enumerated) {
          result.ok = false;
          result.cancelled = cancellable != nullptr && g_cancellable_is_cancelled(cancellable);
          result.customTitle =
              result.cancelled ? "Empty Wastebin cancelled" : "Empty Wastebin failed";
          result.customDescription = result.message;

          return result;
        }
        if (!backend.enumerateTopLevel) {
          const auto invalid = std::ranges::find_if(uris, [](const std::string& uri) {
            return !isDirectTrashChild(uri);
          });
          if (invalid != uris.end()) {
            result.ok = false;
            result.message = "The Wastebin provider returned an item outside the trash root.";
            result.customTitle = "Empty Wastebin failed";
            result.customDescription = result.message;

            return result;
          }
          const auto smbEntries = listSmbTrashEntries(cancellable);
          std::unordered_set<std::string> smbIds;
          for (const auto& entry : smbEntries) {
            const auto id = smbTrashItemId(g_file_info_get_name(entry.info.get()));
            if (!id.empty())
              smbIds.insert(id);
          }
          std::erase_if(uris, [&](const std::string& uri) {
            g_autoptr(GFile) item = g_file_new_for_uri(uri.c_str());
            g_autofree char* name = g_file_get_basename(item);
            return name && smbIds.contains(smbTrashItemId(name));
          });
          for (const auto& entry : smbEntries)
            uris.push_back(entry.uri);
        }
      }
      const std::size_t requested = uris.size();
      result.requestedCount = requested;
      std::size_t restored = 0;
      std::size_t failed = 0;
      std::size_t skipped = 0;
      std::vector<std::string> failures;
      std::optional<ConflictAction> applyConflictToAll;
      std::optional<std::pair<GFileType, GFileType>> applyConflictTypes;
      auto noteFailure = [&](const std::string& uri, const std::string& detail) {
        ++failed;
        if (failures.size() < 4) {
          GFile* file = g_file_new_for_uri(uri.c_str());
          char* name = g_file_get_basename(file);
          failures.emplace_back(std::string(name == nullptr ? "item" : name) + ": " + detail);
          g_free(name);
          g_object_unref(file);
        }
      };
      for (std::size_t i = 0; i < requested; ++i) {
        if (g_cancellable_set_error_if_cancelled(cancellable, &error)) {
          result.cancelled = true;
          g_clear_error(&error);
          break;
        }
        std::string itemError;
        bool succeeded = false;
        if (const auto smbShare = smbTrashShare(uris[i]); !smbShare.empty()) {
          g_autoptr(GError) smbError = nullptr;
          succeeded = operateSmbTrash(
              uris[i],
              smbShare,
              kind == Kind::EmptyWastebin,
              destinationDirectory,
              cancellable,
              &smbError,
              result.mutated
          );
          if (!succeeded)
            itemError = smbError ? smbError->message : "Could not handle SMB Wastebin item.";
        } else if (kind == Kind::EmptyWastebin) {
          if (!backend.enumerateTopLevel && !isDirectTrashChild(uris[i])) {
            noteFailure(uris[i], "Refused to delete an item outside the Wastebin.");
            continue;
          }
          if (wastebin_fallback::productionWastebinForbidden()
              && (uris[i].starts_with("trash:") || isTrashUri(uris[i]))) {
            succeeded = false;
            itemError = "Production Wastebin deletion is disabled in test isolation mode.";
          } else {
            // The enumerator supplies only the trash backend's direct children.
            // Deletion stays within GIO so the backend owns recursive trash removal.
            GFile* item = g_file_new_for_uri(uris[i].c_str());
            GError* deleteError = nullptr;
            succeeded = g_file_delete(item, cancellable, &deleteError);
            result.mutated |= succeeded;
            if (!succeeded)
              itemError = deleteError == nullptr ? "Could not delete Wastebin entry."
                                                 : deleteError->message;
            g_clear_error(&deleteError);
            g_object_unref(item);
          }
        } else {
          if (!backend.originalPath && !isTrashUri(uris[i])) {
            noteFailure(uris[i], "Restore source is not a GIO trash URI.");
            continue;
          }
          std::string originalPath;
          const bool resolved = backend.originalPath
              ? backend.originalPath(uris[i], cancellable, originalPath, itemError)
              : gioOriginalPath(uris[i], cancellable, originalPath, itemError);
          if (resolved && !originalPath.empty() && originalPath.front() == '/') {
            const auto original = std::filesystem::path(originalPath);
            const std::string filename = original.filename().string();
            std::filesystem::path destination = destinationDirectory.empty()
                ? original
                : std::filesystem::path(destinationDirectory) / filename;
            if (const auto originalNameError = filemanager::invalidFileNameReason(filename);
                !originalNameError.empty())
              itemError = "Invalid original location metadata. " + std::string(originalNameError);
            else if (originalPath.contains('\0'))
              itemError = "The original location contains a NUL character.";
            else if (
                wastebin_fallback::productionWastebinForbidden()
                && (uris[i].starts_with("trash:") || isTrashUri(uris[i]))
            ) {
              itemError = "Production Wastebin restore is disabled in test isolation mode.";
            } else {
              GFile* source = g_file_new_for_uri(uris[i].c_str());
              GFile* target = g_file_new_for_path(destination.string().c_str());
              GError* sourceQueryError = nullptr;
              GFileInfo* incoming = g_file_query_info(
                  source,
                  G_FILE_ATTRIBUTE_STANDARD_TYPE,
                  G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                  cancellable,
                  &sourceQueryError
              );
              GFileInfo* existing = g_file_query_info(
                  target,
                  G_FILE_ATTRIBUTE_STANDARD_TYPE,
                  G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
                  cancellable,
                  nullptr
              );
              const auto existingBefore = existing != nullptr
                  ? fs_compat::queryEntryIdentity(destination.string().c_str())
                  : std::nullopt;
              const auto incomingType =
                  incoming == nullptr ? G_FILE_TYPE_UNKNOWN : g_file_info_get_file_type(incoming);
              bool replace = false;
              bool proceed = true;
              if (incoming == nullptr) {
                itemError = sourceQueryError == nullptr
                    ? "Could not inspect the Wastebin source item."
                    : sourceQueryError->message;
                proceed = false;
              } else if (existing != nullptr) {
                const auto existingType = g_file_info_get_file_type(existing);
                ConflictDecision decision{.action = ConflictAction::Cancel};
                if (applyConflictToAll
                    && applyConflictTypes == std::pair{incomingType, existingType})
                  decision.action = *applyConflictToAll;
                else if (conflictResolver && !g_cancellable_is_cancelled(cancellable)) {
                  const auto metadata = engine::queryConflictMetadata(
                      source,
                      target,
                      incomingType,
                      existingType,
                      cancellable
                  );
                  decision = conflictResolver(
                      uris[i],
                      destination.string(),
                      i + 1 < requested,
                      metadata,
                      cancellable
                  );
                }
                if (decision.applyToAll) {
                  applyConflictToAll = decision.action;
                  applyConflictTypes = std::pair{incomingType, existingType};
                }
                if (decision.action == ConflictAction::Skip) {
                  ++skipped;
                  proceed = false;
                } else if (
                    decision.action == ConflictAction::Replace
                    && incomingType != G_FILE_TYPE_UNKNOWN
                    && incomingType == existingType
                    && incomingType != G_FILE_TYPE_DIRECTORY
                ) {
                  replace = true;
                } else if (decision.action == ConflictAction::Rename) {
                  std::string renamed = decision.alternativeName;
                  if (renamed.empty()) {
                    const auto stem = incomingType == G_FILE_TYPE_DIRECTORY
                        ? original.filename().string()
                        : original.stem().string();
                    const auto extension = incomingType == G_FILE_TYPE_DIRECTORY
                        ? std::string{}
                        : original.extension().string();
                    for (unsigned suffix = 1; suffix < 10000; ++suffix) {
                      auto candidate = stem;
                      candidate.append(" (restored");
                      if (suffix != 1)
                        candidate.append(" ").append(std::to_string(suffix));
                      candidate.append(")").append(extension);
                      GFile* parent = g_file_get_parent(target);
                      GFile* next = g_file_get_child(parent, candidate.c_str());
                      g_object_unref(parent);
                      const bool exists = g_file_query_exists(next, cancellable);
                      if (!exists) {
                        g_object_unref(target);
                        target = next;
                        destination = std::filesystem::path(destination).parent_path() / candidate;
                        renamed = candidate;
                        break;
                      }
                      g_object_unref(next);
                    }
                    if (renamed.empty())
                      itemError = "Could not find an available restore name.";
                  } else if (
                      const auto reason = filemanager::invalidFileNameReason(renamed);
                      !reason.empty()
                  ) {
                    itemError = reason;
                  } else {
                    GFile* parent = g_file_get_parent(target);
                    GFile* next = g_file_get_child(parent, renamed.c_str());
                    g_object_unref(parent);
                    if (g_file_query_exists(next, cancellable))
                      itemError = "The alternative name already exists.";
                    else {
                      g_object_unref(target);
                      target = next;
                      destination = std::filesystem::path(destination).parent_path() / renamed;
                    }
                    if (target != next)
                      g_object_unref(next);
                  }
                } else {
                  proceed = false;
                  result.cancelled = true;
                  itemError = "Restore cancelled at the name conflict.";
                }
              }
              if (proceed && itemError.empty())
                succeeded = gioMoveWithBackup(
                    source,
                    target,
                    incomingType,
                    replace,
                    existingBefore,
                    cancellable,
                    itemError,
                    result.mutated
                );
              g_clear_error(&sourceQueryError);
              if (incoming != nullptr)
                g_object_unref(incoming);
              if (existing != nullptr)
                g_object_unref(existing);
              g_object_unref(source);
              g_object_unref(target);
            }
          } else if (itemError.empty()) {
            itemError =
                "Original location metadata is unavailable or invalid for this Wastebin item.";
          }
        }
        if (succeeded)
          ++restored;
        else if (
            !itemError.empty()
            && (kind != Kind::Restore || itemError != "Restore cancelled at the name conflict.")
        ) {
          noteFailure(uris[i], itemError);
        }
        if (result.cancelled)
          break;
      }
      result.cancelled |= g_cancellable_is_cancelled(cancellable) && restored + skipped < requested;
      result.ok = failed == 0 && !result.cancelled;
      result.customTitle = result.cancelled ? operationName(kind) + std::string(" cancelled")
          : failed == 0                     ? operationName(kind) + std::string(" completed")
          : restored + skipped > 0 ? operationName(kind) + std::string(" partially completed")
                                   : operationName(kind) + std::string(" failed");
      std::string label = kind == Kind::Restore ? "restored" : "deleted";
      result.customDescription =
          std::to_string(restored) + " of " + std::to_string(requested) + " items " + label;
      if (skipped > 0)
        result.customDescription += ", " + std::to_string(skipped) + " skipped";
      if (failed > 0)
        result.customDescription += ", " + std::to_string(failed) + " failed";
      if (result.cancelled)
        result.customDescription += "; operation cancelled";
      for (const auto& failure : failures)
        result.customDescription += "; " + failure;
      if (failed > failures.size())
        result.customDescription += "; additional failures omitted";
      if (requested == 0) {
        result.ok = true;
        result.customTitle = operationName(kind) + std::string(" completed");
        result.customDescription =
            kind == Kind::EmptyWastebin ? "Wastebin is already empty" : "No items to restore";
      }

      return result;
    }
    if (kind == Kind::TrashToHome) {
      const auto count = sources.size();
      std::vector<TransferMeasure> measures(count);
      for (std::size_t i = 0; i < count; ++i) {
        if (!transferCheckpoint(&progress)) {
          g_cancellable_set_error_if_cancelled(cancellable, &error);
          fail("Cancelled");
          break;
        }
        g_autoptr(GFile) source = g_file_new_for_path(sources[i].c_str());
        if (g_file_has_uri_scheme(source, "smb") && isDirectory(source, cancellable)) {
          fail(
              "The SMB folder cannot be moved to the Home Wastebin safely. Open it through NFS to "
              "move it to Wastebin."
          );
          break;
        }
        if (!measureTree(source, cancellable, measures[i], &error)) {
          fail("Could not calculate transfer size");
          break;
        }
        result.totalMeasure.bytes += measures[i].bytes;
        result.totalMeasure.items += measures[i].items;
      }
      std::filesystem::path trashRoot;
      std::filesystem::path infoDir;
      std::filesystem::path filesDir;
      if (result.message.empty()
          && !wastebin_fallback::ensureHomeWastebinDirs(trashRoot, infoDir, filesDir, &error)) {
        fail("Could not prepare Home Wastebin directories.");
      }
      if (result.message.empty()) {
        if (const auto available =
                wastebin_fallback::queryAvailableBytes(filesDir, backend.availableSpace);
            available.has_value() && *available < result.totalMeasure.bytes) {
          result.ok = false;
          result.message = fs_compat::formatInsufficientSpaceMessage(
              result.totalMeasure.bytes,
              available,
              "in Home Wastebin"
          );
          result.customDescription = result.message;
        }
      }
      if (result.message.empty()) {
        transferCallbacks.report(0, result.totalMeasure.bytes, 0, result.totalMeasure.items, 0);
      }
      std::uint64_t completedBytes = 0;
      std::uint64_t completedItems = 0;
      progress.totalBytes = result.totalMeasure.bytes;
      progress.totalItems = result.totalMeasure.items;
      progress.lastReport = std::chrono::steady_clock::now();
      if (progress.pause)
        progress.reportedPause = progress.pause->pausedTime();

      struct stat filesDirStat{};
      const std::uint64_t filesDirDevice = lstat(filesDir.c_str(), &filesDirStat) == 0
          ? static_cast<std::uint64_t>(filesDirStat.st_dev)
          : 0;

      for (std::size_t i = 0; i < count && result.message.empty(); ++i) {
        if (!transferCheckpoint(&progress)
            || g_cancellable_set_error_if_cancelled(cancellable, &error)) {
          g_cancellable_set_error_if_cancelled(cancellable, &error);
          fail("Cancelled");
          break;
        }
        const auto& sourcePath = sources[i];
        const auto sourceBefore = revision(sourcePath);
        if (!sourceBefore) {
          result.ok = false;
          result.message = "The source item is missing or could not be inspected: " + sourcePath;
          break;
        }
        const bool sourceIsDir = S_ISDIR(sourceBefore->mode);
        const bool sourceIsSymlink = S_ISLNK(sourceBefore->mode);
        if (!fs_compat::preflightTransferDestination(
                filesDir,
                sourceIsDir,
                sourceIsSymlink,
                false,
                &error
            )) {
          fail("Home Wastebin filesystem does not support safe file publication.");
          break;
        }
        std::error_code absEc;
        std::filesystem::path absSource =
            std::filesystem::absolute(sourcePath, absEc).lexically_normal();
        if (absEc || absSource.empty())
          absSource = sourcePath;

        wastebin_fallback::ReservedTrashEntry reserved;
        if (!wastebin_fallback::reserveHomeTrashEntry(absSource, reserved, &error)) {
          fail("Could not reserve Home Wastebin entry.");
          break;
        }

        bool committedToHomeTrash = false;
        bool removedSourceDirectly = false;
        if (filesDirDevice != 0 && sourceBefore->device == filesDirDevice) {
          const auto directOutcome = fs_compat::moveOrPublishEntryNoReplace(
              sourcePath.c_str(),
              reserved.filesPath.c_str(),
              false,
              toCompatIdentity(*sourceBefore),
              sourceIsSymlink
          );
          if (directOutcome.ok) {
            committedToHomeTrash = true;
            removedSourceDirectly = true;
            result.ok = true;
          } else if (directOutcome.splitState) {
            committedToHomeTrash = true;
            result.ok = false;
            result.mutated = true;
            result.message = "Trashed copy remains in Home Wastebin at "
                + reserved.filesPath.string()
                + "; source still exists at "
                + sourcePath
                + ": "
                + directOutcome.message;
            result.customDescription = result.message;
          }
        }

        if (!committedToHomeTrash && result.message.empty()) {
          if (const auto available =
                  wastebin_fallback::queryAvailableBytes(filesDir, backend.availableSpace);
              available.has_value() && *available < measures[i].bytes) {
            result.ok = false;
            result.message = fs_compat::formatInsufficientSpaceMessage(
                measures[i].bytes,
                available,
                "in Home Wastebin"
            );
            result.customDescription = result.message;
            unlink(reserved.infoPath.c_str());
          }
        }

        if (!committedToHomeTrash && result.message.empty()) {
          char* uuid = g_uuid_string_random();
          char* leaf = g_strdup_printf(".nythera-trash-partial-%s-%zu", uuid, i);
          g_free(uuid);
          GFile* source = g_file_new_for_path(sourcePath.c_str());
          GFile* filesDirFile = g_file_new_for_path(filesDir.c_str());
          GFile* staged = g_file_get_child(filesDirFile, leaf);
          g_object_unref(filesDirFile);
          g_free(leaf);

          const bool stagedWasAbsent = !entryExistsNoFollow(staged);
          progress.baseBytes = completedBytes;
          progress.progressedBytes = completedBytes;
          progress.completedItems = completedItems;
          if (stagedWasAbsent)
            result.ok = copyTree(
                source,
                staged,
                cancellable,
                &error,
                &progress,
                engine::CopyMetadata::DirectoryModeAndTimes
            );
          else {
            g_set_error_literal(
                &error,
                G_IO_ERROR,
                G_IO_ERROR_EXISTS,
                "Could not allocate a temporary Home Wastebin staging path"
            );
            result.ok = false;
          }
          if (result.ok
              && (!transferCheckpoint(&progress)
                  || g_cancellable_set_error_if_cancelled(cancellable, &error))) {
            g_cancellable_set_error_if_cancelled(cancellable, &error);
            if (error == nullptr)
              g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "Operation cancelled");
            result.ok = false;
          }

          g_autofree char* stagePath = g_file_get_path(staged);
          const auto stagedRevision = result.ok && stagePath ? revision(stagePath) : std::nullopt;
          bool publishSplitState = false;
          bool publishMetadataFailed = false;
          if (result.ok) {
            const auto outcome = fs_compat::moveOrPublishEntryNoReplace(
                stagePath == nullptr ? "" : stagePath,
                reserved.filesPath.c_str(),
                true,
                stagedRevision
                    ? std::optional<fs_compat::EntryIdentity>(toCompatIdentity(*stagedRevision))
                    : std::nullopt,
                sourceIsSymlink
            );
            result.ok = outcome.ok;
            if (!outcome.ok) {
              publishSplitState = outcome.splitState;
              publishMetadataFailed = outcome.metadataFailed;
              setErrorFromPublishOutcome(outcome, &error);
            }
          }
          committedToHomeTrash = result.ok || publishSplitState;
          if (publishSplitState && stagedWasAbsent && entryExistsNoFollow(staged)) {
            cleanupStagedTree(staged);
            if (!publishMetadataFailed && !entryExistsNoFollow(staged)) {
              result.ok = true;
              publishSplitState = false;
              g_clear_error(&error);
            }
          }
          if (!committedToHomeTrash) {
            if (stagedWasAbsent && entryExistsNoFollow(staged))
              cleanupStagedTree(staged);
            unlink(reserved.infoPath.c_str());
            if (!result.ok
                && error != nullptr
                && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE)) {
              const auto available =
                  wastebin_fallback::queryAvailableBytes(filesDir, backend.availableSpace);
              result.message = fs_compat::formatInsufficientSpaceMessage(
                  measures[i].bytes,
                  available,
                  "in Home Wastebin"
              );
              result.customDescription = result.message;
              g_clear_error(&error);
            }
          }
          g_object_unref(staged);
          g_object_unref(source);
        }

        if (committedToHomeTrash) {
          result.mutated = true;
          if (!removedSourceDirectly && result.ok) {
            GFile* source = g_file_new_for_path(sourcePath.c_str());
            const bool cancelledBeforeCleanup = !transferCheckpoint(&progress)
                || g_cancellable_set_error_if_cancelled(cancellable, &error);
            if (cancelledBeforeCleanup) {
              result.ok = false;
              result.cancelled = true;
            } else {
              result.ok = removeTree(source, cancellable, &error, &result.mutated);
              result.cancelled =
                  error != nullptr && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
            }
            if (!result.ok) {
              const bool sourceStillExists = !sourcePath.empty() ? revision(sourcePath).has_value()
                                                                 : entryExistsNoFollow(source);
              result.message = std::string("Trashed copy remains in Home Wastebin at ")
                  + reserved.filesPath.string()
                  + (sourceStillExists ? "; source still exists at " + sourcePath
                                       : "; source was already removed from " + sourcePath)
                  + (result.cancelled
                         ? " because the operation was cancelled before source cleanup finished"
                         : ": "
                             + std::string(
                                 error == nullptr ? "could not remove source" : error->message
                             ));
              result.customDescription = result.message;
            }
            g_object_unref(source);
          }
          if (result.ok) {
            result.movedSources.push_back(sourcePath);
            completedBytes += measures[i].bytes;
            completedItems += measures[i].items;
            result.completedMeasure.bytes = completedBytes;
            result.completedMeasure.items = completedItems;
            progress.baseBytes = completedBytes;
            progress.progressedBytes = completedBytes;
            progress.completedItems = completedItems;
            publishProgress(progress, 0, true);
          }
        }

        if (!result.ok) {
          if (result.message.empty())
            fail("Could not move item to Home Wastebin");
          else {
            result.cancelled |=
                error != nullptr && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
            g_clear_error(&error);
          }
          break;
        }
      }
      if (result.message.empty())
        result.ok = true;
    } else if (kind == Kind::Trash) {
      const auto count = sources.size();
      for (std::size_t i = 0; i < count && result.message.empty(); ++i) {
        if (g_cancellable_set_error_if_cancelled(cancellable, &error)) {
          fail("Cancelled");
          break;
        }
        const auto& sourcePath = sources[i];
        GFile* source = g_file_new_for_path(sourcePath.c_str());
        if (const int trashErrno = backend.trashError ? backend.trashError(sourcePath.c_str()) : 0;
            trashErrno != 0) {
          result.ok = false;
          g_set_error_literal(
              &error,
              G_IO_ERROR,
              g_io_error_from_errno(trashErrno),
              g_strerror(trashErrno)
          );
        } else if (
            std::string isolationError; wastebin_fallback::productionWastebinForbidden()
            && !wastebin_fallback::validateIsolatedTrashTarget(sourcePath, isolationError)
        ) {
          result.ok = false;
          g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, isolationError.c_str());
        } else {
          result.ok = g_file_trash(source, cancellable, &error);
        }
        using wastebin_fallback::MountWastebinAttempt;
        auto attempt = MountWastebinAttempt::NotApplicable;
        if (!result.ok
            && (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED)
                || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED))) {
          // GIO checks descendants for future deletion. A whole-entry rename uses the filesystem's
          // move permissions.
          GError* retryError = nullptr;
          attempt = trashOnSmb(sourcePath, cancellable, &retryError, result.completedEntries);
          if (attempt == MountWastebinAttempt::NotApplicable)
            attempt = wastebin_fallback::retryInMountWastebin(sourcePath, cancellable, &retryError);
          result.ok = attempt == MountWastebinAttempt::Moved;
          if (result.ok || retryError != nullptr) {
            g_clear_error(&error);
            error = retryError;
          }
        }
        result.mutated |= result.ok;
        if (result.ok) {
          result.movedSources.push_back(sourcePath);
        } else if (error == nullptr || !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
          const auto diag = wastebin_fallback::diagnoseTrashFailure(sourcePath, error, attempt);
          if (!diag.summary.empty()) {
            result.message = diag.summary;
            result.customDescription = diag.summary;
          }
          if (diag.sourcePermissionDenied)
            result.customTitle = "Unable to Move to Wastebin";
          if (diag.eligibleForHomeFallback || diag.sourcePermissionDenied) {
            result.trashFallback = FallbackOffer{
                .sources = std::vector<std::string>(
                    sources.begin() + static_cast<std::ptrdiff_t>(i),
                    sources.end()
                ),
                .mountPath = diag.mountRoot.string(),
                .trashDirectory = diag.trashDirPath.string(),
                .diagnostic = diag.summary,
                .sourcePermissionDenied = diag.sourcePermissionDenied,
            };
          }
        }
        if (result.ok) {
          const auto done = static_cast<std::uint64_t>(i + 1);
          transferCallbacks.report(0, 0, done, static_cast<std::uint64_t>(count), 0);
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
        g_object_unref(source);
      }
      if (result.message.empty())
        result.ok = true;
    }

    return result;
  }

  std::optional<std::int64_t> parseTrashDeletionDate(std::string_view text) {
    if (text.size() < 19)
      return std::nullopt;
    std::tm tm{};
    std::istringstream input{std::string(text.substr(0, 19))};
    input >> std::get_time(&tm, "%Y-%m-%dT%H:%M:%S");
    if (input.fail() || !input.eof())
      return std::nullopt;
    tm.tm_isdst = -1;
    const std::time_t parsed = std::mktime(&tm);
    if (parsed == static_cast<std::time_t>(-1))
      return std::nullopt;
    return static_cast<std::int64_t>(parsed);
  }

  namespace {
    bool gioListTopLevelWithDates(
        GCancellable* cancellable,
        std::vector<ExpiredItem>& out,
        std::string& message
    ) {
      if (wastebin_fallback::productionWastebinForbidden()) {
        out.clear();
        message = "Production Wastebin access is disabled in test isolation mode.";
        return false;
      }
      g_autoptr(GFile) root = g_file_new_for_uri("trash:///");
      GError* error = nullptr;
      GFileEnumerator* entries = g_file_enumerate_children(
          root,
          G_FILE_ATTRIBUTE_STANDARD_NAME "," G_FILE_ATTRIBUTE_TRASH_DELETION_DATE,
          G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
          cancellable,
          &error
      );
      if (entries == nullptr) {
        message = error == nullptr ? "Could not enumerate the Wastebin." : error->message;
        g_clear_error(&error);
        return false;
      }
      while (GFileInfo* child = g_file_enumerator_next_file(entries, cancellable, &error)) {
        g_autoptr(GFile) item = g_file_get_child(root, g_file_info_get_name(child));
        g_autofree char* uri = g_file_get_uri(item);
        const char* deletionDate =
            g_file_info_get_attribute_string(child, G_FILE_ATTRIBUTE_TRASH_DELETION_DATE);
        if (uri != nullptr) {
          out.push_back(
              {.uri = uri,
               .deletedAtUnixSec =
                   deletionDate ? parseTrashDeletionDate(deletionDate) : std::nullopt}
          );
        }
        g_object_unref(child);
      }
      const bool ok = error == nullptr;
      if (!ok)
        message = error->message;
      g_clear_error(&error);
      g_object_unref(entries);
      return ok;
    }

    bool
    gioDeleteTrashItem(const std::string& uri, GCancellable* cancellable, std::string& message) {
      if (wastebin_fallback::productionWastebinForbidden()) {
        message = "Production Wastebin mutation is disabled in test isolation mode.";
        return false;
      }
      if (!isTrashUri(uri) || !isDirectTrashChild(uri)) {
        message = "Refused to delete non-top-level Wastebin URI.";
        return false;
      }
      g_autoptr(GFile) target = g_file_new_for_uri(uri.c_str());
      GError* error = nullptr;
      const bool ok = g_file_delete(target, cancellable, &error);
      if (!ok) {
        message = error == nullptr ? "Could not delete Wastebin item." : error->message;
        g_clear_error(&error);
      }
      return ok;
    }
  } // namespace

  AutoCleanupResult runAutoCleanup(
      int maxAgeDays,
      std::int64_t nowUnixSec,
      const AutoCleanupBackend& backend,
      GCancellable* cancellable
  ) {
    AutoCleanupResult result;
    if (maxAgeDays < 1) {
      result.ok = true;
      return result;
    }

    std::vector<ExpiredItem> items;
    const bool listed = backend.listTopLevel
        ? backend.listTopLevel(cancellable, items, result.error)
        : gioListTopLevelWithDates(cancellable, items, result.error);
    if (!listed)
      return result;

    const std::int64_t thresholdSeconds = static_cast<std::int64_t>(maxAgeDays) * 86400LL;
    for (const auto& item : items) {
      if (cancellable != nullptr && g_cancellable_is_cancelled(cancellable)) {
        result.error = "Cancelled";
        return result;
      }
      ++result.inspected;
      if (!item.deletedAtUnixSec) {
        ++result.skippedMissingDate;
        continue;
      }
      const std::int64_t age = nowUnixSec - *item.deletedAtUnixSec;
      if (age < thresholdSeconds)
        continue;
      std::string deleteError;
      const bool deleted = backend.deleteItem
          ? backend.deleteItem(item.uri, cancellable, deleteError)
          : gioDeleteTrashItem(item.uri, cancellable, deleteError);
      if (deleted) {
        ++result.removed;
      } else {
        ++result.failed;
        if (result.error.empty())
          result.error = std::move(deleteError);
      }
    }

    result.ok = result.failed == 0;
    return result;
  }

  AutoCleanupExecutionResult
  executeAutoCleanup(const AutoCleanupExecutionOptions& options, GCancellable* cancellable) {
    AutoCleanupExecutionResult out;
    RuntimeFileLock wastebinLock;
    if (!options.lockPath.empty()) {
      wastebinLock = RuntimeFileLock::tryAcquire(options.lockPath);
      if (!wastebinLock) {
        out.ok = true;
        out.autoCleanupResult.ok = true;
        out.deferred = true;
        return out;
      }
    }
    std::optional<WastebinAutoCleanupRecord> lastRecord;
    if (!options.statePath.empty()) {
      FilesRuntimeState state(options.statePath);
      lastRecord = state.loadWastebinAutoCleanupRecord(true);
      if (!options.policyToken.empty()) {
        if (lastRecord
            && lastRecord->policyToken == options.policyToken
            && options.nowUnixSec >= lastRecord->timestampSec
            && options.nowUnixSec - lastRecord->timestampSec < options.minIntervalSec) {
          out.ok = true;
          out.autoCleanupResult.ok = true;
          out.deferred = true;
          return out;
        }
      } else if (
          !options.ignoreCooldown
          && lastRecord
          && options.nowUnixSec >= lastRecord->timestampSec
          && options.nowUnixSec - lastRecord->timestampSec < options.minIntervalSec
      ) {
        out.ok = true;
        out.autoCleanupResult.ok = true;
        out.deferred = true;
        return out;
      }
    }
    out.autoCleanupResult =
        runAutoCleanup(options.maxAgeDays, options.nowUnixSec, options.backend, cancellable);
    out.ok = out.autoCleanupResult.ok;
    out.cancelled = g_cancellable_is_cancelled(cancellable) != FALSE;
    out.message = out.autoCleanupResult.error;
    if (!out.cancelled && out.ok && !options.statePath.empty()) {
      const WastebinAutoCleanupRecord nextRecord{
          .timestampSec = options.nowUnixSec,
          .policyToken = !options.policyToken.empty()
              ? options.policyToken
              : (lastRecord ? lastRecord->policyToken : std::string{}),
      };
      (void)FilesRuntimeState(options.statePath).saveWastebinAutoCleanupRecord(nextRecord);
    }
    return out;
  }

  Result executeLocked(
      FileOperationKind kind,
      const std::vector<std::string>& sources,
      const std::string& destinationDirectory,
      const std::filesystem::path& lockPath,
      const Backend& backend,
      const file_operation_engine::ConflictResolver& conflictResolver,
      const file_operation_engine::TransferCallbacks& transferCallbacks,
      GCancellable* cancellable,
      file_operation_engine::FileTransferPauseState* pause
  ) {
    RuntimeFileLock wastebinLock;
    if (!lockPath.empty()) {
      for (;;) {
        if (g_cancellable_is_cancelled(cancellable)) {
          Result cancelled;
          cancelled.ok = false;
          cancelled.cancelled = true;
          cancelled.message = "Operation cancelled";
          return cancelled;
        }
        wastebinLock = RuntimeFileLock::tryAcquire(lockPath);
        if (wastebinLock)
          break;
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
      }
    }
    return execute(
        kind,
        sources,
        destinationDirectory,
        backend,
        conflictResolver,
        transferCallbacks,
        cancellable,
        pause
    );
  }
} // namespace filemanager::wastebin_operations

#include "filemanager/directory/directory_session.h"
#include "filemanager/navigation/location_path.h"
#include "filemanager/wastebin/wastebin_fallback.h"
#include "filemanager/wastebin/wastebin_operations.h"

#include <algorithm>
#include <memory>
#include <unordered_set>

namespace filemanager {
  namespace {
    bool visibleName(std::string_view name, bool showHidden) {
      return !name.empty() && (showHidden || !name.starts_with('.'));
    }

    struct GioListing {
      std::shared_ptr<GCancellable> cancel;
      std::shared_ptr<GFileEnumerator> enumerator;
      DirectorySession::ChildDirectoryResult complete;
      DirectorySession::ChildDirectories entries;
      std::unordered_set<std::string> smbTrashIds;
      std::filesystem::path parent;
      bool showHidden = false;
    };

    void readChildren(std::unique_ptr<GioListing> request) {
      auto* sourceEnumerator = request->enumerator.get();
      auto* cancellable = request->cancel.get();
      g_file_enumerator_next_files_async(
          sourceEnumerator,
          128,
          G_PRIORITY_DEFAULT,
          cancellable,
          [](GObject* source, GAsyncResult* result, gpointer data) {
            auto* const enumerator = G_FILE_ENUMERATOR(source);
            std::unique_ptr<GioListing> listing(static_cast<GioListing*>(data));
            g_autoptr(GError) error = nullptr;
            GList* files = g_file_enumerator_next_files_finish(enumerator, result, &error);
            for (GList* item = files; item; item = item->next) {
              auto* info = G_FILE_INFO(item->data);
              const char* name = g_file_info_get_name(info);
              if (name
                  && visibleName(name, listing->showHidden)
                  && g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY) {
                if (!listing->smbTrashIds.empty()
                    && listing->smbTrashIds.contains(wastebin_operations::smbTrashItemId(name)))
                  continue;
                const char* display = g_file_info_get_display_name(info);
                listing->entries.push_back({display ? display : name, listing->parent / name});
              }
            }
            const bool more = files != nullptr && error == nullptr;
            g_list_free_full(files, g_object_unref);
            if (more && !g_cancellable_is_cancelled(listing->cancel.get())) {
              readChildren(std::move(listing));
            } else {
              g_file_enumerator_close_async(
                  enumerator,
                  G_PRIORITY_DEFAULT,
                  nullptr,
                  nullptr,
                  nullptr
              );
              if (!g_cancellable_is_cancelled(listing->cancel.get()))
                listing->complete(std::move(listing->entries), error == nullptr);
            }
          },
          request.release()
      );
    }
  } // namespace

  bool DirectorySession::canListChildDirectories(const BrowserLocation& parent) const {
    if (parent.archiveDirectory)
      return parent.path == m_path && m_archiveCatalogue != nullptr;
    if (isTrashTabPath(parent.path))
      return m_browsingTrash && !wastebin_fallback::productionWastebinForbidden();
    if (!smbServerHost(parent.path.native()).empty())
      return static_cast<bool>(m_callbacks.browseSmbServer) && !isPrivilegedBackendActive();
    return parent.path.is_absolute()
        && (!isPrivilegedBackendActive()
            || static_cast<bool>(m_privilegedBackend.enumerateDirectory));
  }

  std::function<void()> DirectorySession::listChildDirectories(
      const BrowserLocation& parent,
      ChildDirectoryResult complete
  ) const {
    if (!canListChildDirectories(parent)) {
      complete({}, false);
      return {};
    }

    // Snapshot the visibility setting for this gesture.
    const bool showHidden = m_showHidden;
    if (parent.archiveDirectory) {
      ChildDirectories entries;
      const auto prefix =
          parent.archiveDirectory->empty() ? std::string{} : *parent.archiveDirectory + "/";
      for (auto member = m_archiveCatalogue->entries.lower_bound(prefix);
           member != m_archiveCatalogue->entries.end() && member->first.starts_with(prefix);
           ++member) {
        const auto name = std::string_view(member->first).substr(prefix.size());
        if (!name.contains('/')
            && visibleName(name, showHidden)
            && member->second.kind == archive_backend::EntryKind::Directory)
          entries.push_back({std::string(name), {parent.path, member->first}});
      }
      complete(std::move(entries), true);
      return {};
    }

    if (isPrivilegedBackendActive()) {
      struct Listing {
        ChildDirectories entries;
        bool finished = false;
      };
      auto listing = std::make_shared<Listing>();
      const auto id = m_privilegedBackend.enumerateDirectory(
          parent.path,
          false,
          [listing, parent, showHidden](const std::vector<AdminDirEntryRecord>& batch) {
            for (const auto& child : batch) {
              if (child.isDir && visibleName(child.name, showHidden))
                listing->entries.push_back({child.name, parent.path / child.name});
            }
          },
          [listing, complete](bool ok, bool, const std::string&) {
            if (!std::exchange(listing->finished, true))
              complete(std::move(listing->entries), ok);
          }
      );
      if (id == kInvalidAdminRequestId) {
        if (!std::exchange(listing->finished, true))
          complete({}, false);
        return {};
      }
      if (listing->finished)
        return {};
      return [listing,
              life = std::weak_ptr<bool>(m_alive),
              cancel = m_privilegedBackend.cancelRequest,
              id] {
        const auto alive = life.lock();
        if (!std::exchange(listing->finished, true) && alive && *alive && cancel)
          cancel(id);
      };
    }

    auto cancel = std::shared_ptr<GCancellable>(g_cancellable_new(), g_object_unref);
    if (!smbServerHost(parent.path.native()).empty()) {
      const auto finished = std::make_shared<bool>(false);
      m_callbacks.browseSmbServer(
          parent.path.native(),
          cancel.get(),
          [cancel, finished, showHidden, complete = std::move(complete)](
              std::vector<FileEntry> shares,
              const std::string& error
          ) {
            *finished = true;
            if (g_cancellable_is_cancelled(cancel.get()))
              return;
            ChildDirectories entries;
            for (auto& share : shares) {
              if (share.isDir && visibleName(share.name, showHidden))
                entries.push_back({std::move(share.name), std::move(share.absPath)});
            }
            complete(std::move(entries), error.empty());
          }
      );
      if (*finished)
        return {};
      return [cancel] { g_cancellable_cancel(cancel.get()); };
    }

    const bool trash = isTrashTabPath(parent.path);
    g_autoptr(GFile) directory =
        trash ? wastebinFile(parent.path) : g_file_new_for_path(parent.path.c_str());
    auto request = std::make_unique<GioListing>(GioListing{
        .cancel = cancel,
        .complete = std::move(complete),
        .parent = parent.path,
        .showHidden = showHidden
    });
    // Mounted SMB Wastebin roots are exposed by the session alongside the GIO roots.
    if (parent.path == "trash:/") {
      for (const auto& [name, item] : m_smbTrashRoots) {
        if (!item.itemId.empty())
          request->smbTrashIds.insert(item.itemId);
        if (item.isDirectory && visibleName(name, showHidden))
          request->entries.push_back({item.label, parent.path / name});
      }
    }
    g_file_enumerate_children_async(
        directory,
        "standard::name,standard::display-name,standard::type",
        G_FILE_QUERY_INFO_NONE,
        G_PRIORITY_DEFAULT,
        cancel.get(),
        [](GObject* source, GAsyncResult* result, gpointer data) {
          std::unique_ptr<GioListing> listing(static_cast<GioListing*>(data));
          g_autoptr(GError) error = nullptr;
          auto* enumerator = g_file_enumerate_children_finish(G_FILE(source), result, &error);
          if (enumerator) {
            listing->enumerator = std::shared_ptr<GFileEnumerator>(enumerator, g_object_unref);
            readChildren(std::move(listing));
          } else if (!g_cancellable_is_cancelled(listing->cancel.get())) {
            listing->complete({}, false);
          }
        },
        request.release()
    );
    return [cancel] { g_cancellable_cancel(cancel.get()); };
  }
} // namespace filemanager

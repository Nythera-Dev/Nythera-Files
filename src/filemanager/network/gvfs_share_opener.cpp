#include "filemanager/network/gvfs_share_opener.h"

#include <algorithm>
#include <cctype>

namespace filemanager {
  namespace {

    std::string asciiLower(std::string_view text) {
      std::string out;
      out.reserve(text.size());
      for (const char ch : text)
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
      return out;
    }

  } // namespace

  GvfsShareOpener::GvfsShareOpener(MountPromptCallbacks promptCallbacks)
      : m_promptCallbacks(std::move(promptCallbacks)) {}

  GvfsShareOpener::~GvfsShareOpener() { shutdown(); }

  void GvfsShareOpener::shutdown() {
    if (m_alive)
      *m_alive = false;
    for (GCancellable* cancellable : m_activeCancellables) {
      g_cancellable_cancel(cancellable);
      g_object_unref(cancellable);
    }
    m_activeCancellables.clear();
    m_activePrompts.clear();
  }

  struct GvfsShareOpener::EnumRequest {
    GvfsShareOpener* self;
    std::weak_ptr<bool> alive;
    GCancellable* cancellable;
    std::string hostUri;
    SharesCallback callback;
    std::vector<net::discovery::FilesystemDestination> shares;
    GFileEnumerator* enumerator = nullptr;

    ~EnumRequest() { g_clear_object(&enumerator); }
  };

  void GvfsShareOpener::enumerateSmbShares(
      std::string smbHostUri,
      SharesCallback callback,
      GCancellable* cancellable
  ) {
    if (smbHostUri.empty()) {
      if (callback)
        callback({}, "Invalid SMB host URI");
      return;
    }
    g_autoptr(GFile) root = g_file_new_for_uri(smbHostUri.c_str());
    if (!root) {
      if (callback)
        callback({}, "Invalid SMB host URI");
      return;
    }

    cancellable =
        cancellable != nullptr ? G_CANCELLABLE(g_object_ref(cancellable)) : g_cancellable_new();
    m_activeCancellables.insert(cancellable);

    auto* pending =
        new EnumRequest{this, m_alive, cancellable, std::move(smbHostUri), std::move(callback), {}};
    g_file_enumerate_children_async(
        root,
        "standard::name,standard::display-name,standard::target-uri",
        G_FILE_QUERY_INFO_NONE,
        G_PRIORITY_DEFAULT,
        cancellable,
        +[](GObject* source, GAsyncResult* result, gpointer data) {
          std::unique_ptr<EnumRequest> request(static_cast<EnumRequest*>(data));
          g_autoptr(GError) error = nullptr;
          request->enumerator = g_file_enumerate_children_finish(G_FILE(source), result, &error);
          const auto life = request->alive.lock();
          if (!life || !*life)
            return;
          if (request->enumerator != nullptr)
            fetchShareBatch(std::move(request));
          else
            finishShareList(
                std::move(request),
                error ? error->message : "Unable to enumerate SMB shares"
            );
        },
        pending
    );
  }

  void GvfsShareOpener::fetchShareBatch(std::unique_ptr<EnumRequest> pending) {
    auto* enumerator = pending->enumerator;
    auto* cancellable = pending->cancellable;
    g_file_enumerator_next_files_async(
        enumerator,
        64,
        G_PRIORITY_DEFAULT,
        cancellable,
        +[](GObject* source, GAsyncResult* result, gpointer data) {
          std::unique_ptr<EnumRequest> request(static_cast<EnumRequest*>(data));
          g_autoptr(GError) error = nullptr;
          GList* infos =
              g_file_enumerator_next_files_finish(G_FILE_ENUMERATOR(source), result, &error);
          const auto life = request->alive.lock();
          if (!life || !*life) {
            g_list_free_full(infos, g_object_unref);
            return;
          }
          if (infos == nullptr || error != nullptr) {
            g_list_free_full(infos, g_object_unref);
            finishShareList(std::move(request), error ? error->message : "");
            return;
          }

          for (auto* item = infos; item != nullptr; item = item->next) {
            auto* info = G_FILE_INFO(item->data);
            const char* rawName = g_file_info_get_name(info);
            if (!rawName || !*rawName)
              continue;
            const std::string name(rawName);
            const std::string lower = asciiLower(name);
            if (lower == "ipc$" || lower == "print$")
              continue;
            const char* display = g_file_info_get_display_name(info);
            const char* targetUri =
                g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_STANDARD_TARGET_URI);
            std::string shareUri = (targetUri && *targetUri)
                ? std::string(targetUri)
                : buildSmbChildUri(request->hostUri, name);
            if (!shareUri.empty())
              request->shares.push_back({
                  .protocol = net::discovery::FilesystemProtocol::Smb,
                  .label = (display && *display) ? std::string(display) : name,
                  .uri = std::move(shareUri),
                  .mountedPath = {},
              });
          }
          g_list_free_full(infos, g_object_unref);
          fetchShareBatch(std::move(request));
        },
        pending.release()
    );
  }

  void GvfsShareOpener::finishShareList(std::unique_ptr<EnumRequest> request, std::string error) {
    if (request->enumerator != nullptr)
      g_file_enumerator_close_async(
          request->enumerator,
          G_PRIORITY_DEFAULT,
          nullptr,
          nullptr,
          nullptr
      );
    auto& active = request->self->m_activeCancellables;
    if (auto it = active.find(request->cancellable); it != active.end()) {
      g_object_unref(*it);
      active.erase(it);
    }
    if (request->callback) {
      if (!error.empty())
        request->shares.clear();
      request->callback(std::move(request->shares), std::move(error));
    }
  }

  void GvfsShareOpener::browseSmbServer(
      std::string uri,
      GCancellable* cancellable,
      SharesCallback callback
  ) {
    g_autoptr(GFile) file = g_file_new_for_uri(uri.c_str());
    // GVfs mounts an SMB browse session for the server root. It has no local
    // filesystem path, but can enumerate the individual disk shares afterward.
    auto keepCancellation =
        std::shared_ptr<GCancellable>(G_CANCELLABLE(g_object_ref(cancellable)), g_object_unref);
    mountLocation(
        file,
        cancellable,
        [this,
         uri = std::move(uri),
         keepCancellation,
         callback = std::move(callback)](GFile* mounted, std::string error) mutable {
          if (mounted == nullptr) {
            if (callback)
              callback({}, std::move(error));
            return;
          }
          enumerateSmbShares(std::move(uri), std::move(callback), keepCancellation.get());
        }
    );
  }

  void GvfsShareOpener::openDestination(
      const net::discovery::FilesystemDestination& dest,
      const std::vector<Place>& mountedPlaces,
      std::function<void(std::optional<std::filesystem::path> localPath, std::string error)>
          callback
  ) {
    if (!dest.mountedPath.empty()) {
      if (callback)
        callback(std::filesystem::path(dest.mountedPath), {});
      return;
    }

    if (const auto existing = matchMountedPlace(dest.uri, mountedPlaces)) {
      if (callback)
        callback(existing, {});
      return;
    }

    if (dest.uri.empty()) {
      if (callback)
        callback(std::nullopt, "No mountable URI for destination");
      return;
    }

    g_autoptr(GFile) file = g_file_new_for_uri(dest.uri.c_str());
    if (!file) {
      if (callback)
        callback(std::nullopt, "Invalid network URI");
      return;
    }

    if (g_autofree gchar* existingPath = g_file_get_path(file); existingPath && *existingPath) {
      if (callback)
        callback(std::filesystem::path(existingPath), {});
      return;
    }
    mountLocation(
        file,
        nullptr,
        [callback = std::move(callback)](GFile* mounted, std::string error) {
          if (!callback)
            return;
          if (mounted == nullptr) {
            callback(std::nullopt, std::move(error));
            return;
          }
          g_autofree gchar* localPath = g_file_get_path(mounted);
          if (!localPath || !*localPath)
            callback(std::nullopt, "Mounted location has no local GVfs path");
          else
            callback(std::filesystem::path(localPath), {});
        }
    );
  }

  void GvfsShareOpener::mountLocation(
      GFile* file,
      GCancellable* cancellable,
      std::function<void(GFile*, std::string)> callback
  ) {
    cancellable =
        cancellable != nullptr ? G_CANCELLABLE(g_object_ref(cancellable)) : g_cancellable_new();
    m_activeCancellables.insert(cancellable);
    auto prompt = createMountPromptOperation(m_promptCallbacks);
    m_activePrompts.push_back(prompt);

    struct MountRequest {
      GvfsShareOpener* self;
      std::weak_ptr<bool> alive;
      GCancellable* cancellable;
      std::shared_ptr<GMountOperation> prompt;
      std::function<void(GFile*, std::string)> callback;
    };
    auto* req = new MountRequest{
        this,
        m_alive,
        cancellable,
        prompt,
        std::move(callback),
    };

    g_file_mount_enclosing_volume(
        file,
        G_MOUNT_MOUNT_NONE,
        prompt.get(),
        cancellable,
        +[](GObject* source, GAsyncResult* result, gpointer data) {
          std::unique_ptr<MountRequest> reqPtr(static_cast<MountRequest*>(data));
          const auto locked = reqPtr->alive.lock();
          g_autoptr(GError) error = nullptr;
          const gboolean ok = g_file_mount_enclosing_volume_finish(G_FILE(source), result, &error);
          if (!locked || !*locked)
            return;

          auto* self = reqPtr->self;
          if (auto it = self->m_activeCancellables.find(reqPtr->cancellable);
              it != self->m_activeCancellables.end()) {
            g_object_unref(*it);
            self->m_activeCancellables.erase(it);
          }
          std::erase(self->m_activePrompts, reqPtr->prompt);

          const bool alreadyMounted =
              !ok && error && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_ALREADY_MOUNTED);
          if (!ok && !alreadyMounted) {
            if (reqPtr->callback)
              reqPtr->callback(
                  nullptr,
                  error ? error->message : "Unable to mount network location"
              );
            return;
          }
          if (reqPtr->callback)
            reqPtr->callback(G_FILE(source), {});
        },
        req
    );
  }

} // namespace filemanager

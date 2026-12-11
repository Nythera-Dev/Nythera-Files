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

  void GvfsShareOpener::enumerateSmbShares(
      std::string smbHostUri,
      std::function<void(std::vector<net::discovery::FilesystemDestination>, std::string error)> callback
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

    GCancellable* cancellable = g_cancellable_new();
    m_activeCancellables.insert(cancellable);

    struct EnumRequest {
      GvfsShareOpener* self;
      std::weak_ptr<bool> alive;
      GCancellable* cancellable;
      std::string hostUri;
      std::function<void(std::vector<net::discovery::FilesystemDestination>, std::string)> callback;
    };
    auto* req = new EnumRequest{
        this, m_alive, cancellable, std::move(smbHostUri), std::move(callback),
    };

    g_file_enumerate_children_async(
        root, "standard::name,standard::display-name,standard::target-uri", G_FILE_QUERY_INFO_NONE, G_PRIORITY_DEFAULT,
        cancellable,
        +[](GObject* source, GAsyncResult* result, gpointer data) {
          std::unique_ptr<EnumRequest> reqPtr(static_cast<EnumRequest*>(data));
          const auto locked = reqPtr->alive.lock();
          g_autoptr(GError) error = nullptr;
          g_autoptr(GFileEnumerator) enumerator = g_file_enumerate_children_finish(G_FILE(source), result, &error);
          if (!locked || !*locked)
            return;

          auto* self = reqPtr->self;
          if (auto it = self->m_activeCancellables.find(reqPtr->cancellable); it != self->m_activeCancellables.end()) {
            g_object_unref(*it);
            self->m_activeCancellables.erase(it);
          }

          if (!enumerator) {
            if (reqPtr->callback)
              reqPtr->callback({}, error ? error->message : "Unable to enumerate SMB shares");
            return;
          }

          std::vector<net::discovery::FilesystemDestination> shares;
          for (;;) {
            g_autoptr(GError) nextError = nullptr;
            g_autoptr(GFileInfo) info = g_file_enumerator_next_file(enumerator, nullptr, &nextError);
            if (!info)
              break;
            const char* rawName = g_file_info_get_name(info);
            if (!rawName || !*rawName)
              continue;
            const std::string name(rawName);
            const std::string lower = asciiLower(name);
            if (lower == "ipc$" || lower == "print$")
              continue;
            const char* display = g_file_info_get_display_name(info);
            const char* targetUri = g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_STANDARD_TARGET_URI);
            std::string shareUri =
                (targetUri && *targetUri) ? std::string(targetUri) : buildSmbChildUri(reqPtr->hostUri, name);
            if (shareUri.empty())
              continue;
            shares.push_back(
                net::discovery::FilesystemDestination{
                    .protocol = net::discovery::FilesystemProtocol::Smb,
                    .label = (display && *display) ? std::string(display) : name,
                    .uri = std::move(shareUri),
                    .mountedPath = {},
                }
            );
          }
          g_file_enumerator_close(enumerator, nullptr, nullptr);
          if (reqPtr->callback)
            reqPtr->callback(std::move(shares), {});
        },
        req
    );
  }

  void GvfsShareOpener::openDestination(
      const net::discovery::FilesystemDestination& dest, const std::vector<Place>& mountedPlaces,
      std::function<void(std::optional<std::filesystem::path> localPath, std::string error)> callback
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

    GFile* file = g_file_new_for_uri(dest.uri.c_str());
    if (!file) {
      if (callback)
        callback(std::nullopt, "Invalid network URI");
      return;
    }

    if (g_autofree gchar* existingPath = g_file_get_path(file); existingPath && *existingPath) {
      std::filesystem::path resolved(existingPath);
      g_object_unref(file);
      if (callback)
        callback(std::move(resolved), {});
      return;
    }

    GCancellable* cancellable = g_cancellable_new();
    m_activeCancellables.insert(cancellable);
    auto prompt = createMountPromptOperation(m_promptCallbacks);
    m_activePrompts.push_back(prompt);

    struct MountRequest {
      GvfsShareOpener* self;
      std::weak_ptr<bool> alive;
      GFile* targetFile;
      GCancellable* cancellable;
      std::shared_ptr<GMountOperation> prompt;
      std::function<void(std::optional<std::filesystem::path>, std::string)> callback;
      ~MountRequest() {
        if (targetFile)
          g_object_unref(targetFile);
      }
    };
    auto* req = new MountRequest{
        this, m_alive, file, cancellable, prompt, std::move(callback),
    };

    g_file_mount_enclosing_volume(
        file, G_MOUNT_MOUNT_NONE, prompt.get(), cancellable,
        +[](GObject* source, GAsyncResult* result, gpointer data) {
          std::unique_ptr<MountRequest> reqPtr(static_cast<MountRequest*>(data));
          const auto locked = reqPtr->alive.lock();
          g_autoptr(GError) error = nullptr;
          const gboolean ok = g_file_mount_enclosing_volume_finish(G_FILE(source), result, &error);
          if (!locked || !*locked)
            return;

          auto* self = reqPtr->self;
          if (auto it = self->m_activeCancellables.find(reqPtr->cancellable); it != self->m_activeCancellables.end()) {
            g_object_unref(*it);
            self->m_activeCancellables.erase(it);
          }
          std::erase(self->m_activePrompts, reqPtr->prompt);

          const bool alreadyMounted = !ok && error && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_ALREADY_MOUNTED);
          if (!ok && !alreadyMounted) {
            if (reqPtr->callback)
              reqPtr->callback(std::nullopt, error ? error->message : "Unable to mount network location");
            return;
          }

          g_autofree gchar* localPath = g_file_get_path(G_FILE(source));
          if (!localPath || !*localPath) {
            if (reqPtr->callback)
              reqPtr->callback(std::nullopt, "Mounted location has no local GVfs path");
            return;
          }
          if (reqPtr->callback)
            reqPtr->callback(std::filesystem::path(localPath), {});
        },
        req
    );
  }

} // namespace filemanager

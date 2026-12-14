#pragma once

#include "filemanager/network/network_mount_matching.h"
#include "filemanager/places/mount_prompt_helper.h"
#include "filemanager/places/places_model.h"
#include "net/discovery/types.h"

#include <filesystem>
#include <functional>
#include <gio/gio.h>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace filemanager {

  class GvfsShareOpener {
  public:
    using SharesCallback =
        std::function<void(std::vector<net::discovery::FilesystemDestination>, std::string)>;
    explicit GvfsShareOpener(MountPromptCallbacks promptCallbacks);
    ~GvfsShareOpener();

    GvfsShareOpener(const GvfsShareOpener&) = delete;
    GvfsShareOpener& operator=(const GvfsShareOpener&) = delete;

    void shutdown();

    void enumerateSmbShares(
        std::string smbHostUri,
        SharesCallback callback,
        GCancellable* cancellable = nullptr
    );
    void browseSmbServer(std::string uri, GCancellable* cancellable, SharesCallback callback);

    void openDestination(
        const net::discovery::FilesystemDestination& dest,
        const std::vector<Place>& mountedPlaces,
        std::function<void(std::optional<std::filesystem::path> localPath, std::string error)>
            callback
    );

  private:
    struct EnumRequest;
    static void fetchShareBatch(std::unique_ptr<EnumRequest> pending);
    static void finishShareList(std::unique_ptr<EnumRequest> request, std::string error);
    void mountLocation(
        GFile* file,
        GCancellable* cancellable,
        std::function<void(GFile*, std::string)> callback
    );
    MountPromptCallbacks m_promptCallbacks;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
    std::unordered_set<GCancellable*> m_activeCancellables;
    std::vector<std::shared_ptr<GMountOperation>> m_activePrompts;
  };

} // namespace filemanager

#pragma once

#include "filemanager/mount_prompt_helper.h"
#include "filemanager/network/network_mount_matching.h"
#include "filemanager/places_model.h"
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
    explicit GvfsShareOpener(MountPromptCallbacks promptCallbacks);
    ~GvfsShareOpener();

    GvfsShareOpener(const GvfsShareOpener&) = delete;
    GvfsShareOpener& operator=(const GvfsShareOpener&) = delete;

    void shutdown();

    void enumerateSmbShares(
        std::string smbHostUri,
        std::function<void(std::vector<net::discovery::FilesystemDestination>, std::string error)> callback
    );

    void openDestination(
        const net::discovery::FilesystemDestination& dest, const std::vector<Place>& mountedPlaces,
        std::function<void(std::optional<std::filesystem::path> localPath, std::string error)> callback
    );

  private:
    MountPromptCallbacks m_promptCallbacks;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
    std::unordered_set<GCancellable*> m_activeCancellables;
    std::vector<std::shared_ptr<GMountOperation>> m_activePrompts;
  };

} // namespace filemanager

#pragma once

#include <filesystem>
#include <functional>
#include <gio/gio.h>
#include <string_view>
#include <vector>

namespace filemanager {
  class FileManagerBus {
  public:
    using OpenPaths = std::function<bool(
        bool reveal,
        const std::vector<std::filesystem::path>& paths,
        std::string_view activationToken
    )>;

    FileManagerBus() = default;
    ~FileManagerBus();
    FileManagerBus(const FileManagerBus&) = delete;
    FileManagerBus& operator=(const FileManagerBus&) = delete;

    [[nodiscard]] static bool isDefaultDirectoryHandler();
    [[nodiscard]] bool start(GDBusConnection* connection, OpenPaths callback);
    void stop();

  private:
    GDBusConnection* m_connection = nullptr;
    guint m_registration = 0;
    guint m_nameOwner = 0;
    OpenPaths m_openPaths;
  };
} // namespace filemanager

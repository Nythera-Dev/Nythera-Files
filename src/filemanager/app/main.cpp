#include "config/application_paths.h"
#include "core/files/resource_paths.h"
#include "core/log_file.h"
#include "filemanager/app/file_manager.h"
#include "filemanager/app/files_identity.h"
#include "filemanager/app/startup_path.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/directory/folder_icon_service.h"
#include "filemanager/picker/service.h"
#include "filemanager/preview/thumbnail_provider.h"
#include "net/http_client.h"
#include "ui/dialogs/file_icon.h"
#include "ui/style.h"

#include <cstdlib>
#include <exception>
#include <string_view>

namespace {
  auto setupFolderIcons(const std::filesystem::path& stateDir) {
    auto service = std::make_shared<filemanager::folder_icons::FolderIconService>(
        stateDir / "databases" / "folder-icons.sqlite3",
        [] { FileIcon::invalidateDirectoryMetadata(); }
    );
    FileIcon::setDirectoryIconProvider(
        [weak = std::weak_ptr(service)](const auto& path, std::uint64_t, auto completed) {
          if (auto icons = weak.lock()) {
            icons->resolve(path, [completed = std::move(completed)](auto associations) {
              std::vector<std::string> candidates;
              candidates.reserve(associations.size());
              for (auto& association : associations)
                candidates.push_back(std::move(association.icon));
              completed(std::move(candidates));
            });
          } else {
            completed({});
          }
        }
    );
    return service;
  }
} // namespace

int main(int argc, char** argv) {
  Style::setEmbeddedControls(true);
  const bool stateLayoutReady = filemanager::FilesRuntimeState::prepareStateLayout();
  const auto stateDir = FileUtils::applicationStateDir("files");
  initLogFile(
      {.application = "files", .basename = "files", .dailyRetentionDays = 7},
      stateDir.empty() ? std::filesystem::path{} : std::filesystem::path(stateDir) / "logs"
  );
  setDiskLogLevel(LogLevel::Info);
  initLogLevelFromEnvironment();
  installCrashDiagnostics();
  installGlibLogHandler();
  try {
    if (!stateLayoutReady)
      throw std::runtime_error("Could not prepare the Nythera Files state directory layout");
    if (argc == 4 && std::string_view(argv[1]) == "--internal-preview-image")
      return filemanager::preview::runImageWorker(argv[2], argv[3]);

    paths::setInstallPaths(NYTHERA_INSTALL_PREFIX, NYTHERA_INSTALL_DATADIR);
    setApplicationRuntimeIdentity(filesApplicationIdentity());
    HttpClient::setUserAgent("nythera/" NYTHERA_VERSION);
    if (argc == 2 && std::string_view(argv[1]) == "--file-chooser-service") {
      const auto folderIcons = setupFolderIcons(stateDir);
      return filemanager::picker::runService();
    }

    FileManager::StartupOptions options;
    if (argc == 2 && std::string_view(argv[1]) == "--file-manager-service") {
      if (!filemanager::FileManagerBus::isDefaultDirectoryHandler())
        return 1;
      options.fileManagerActivation = true;
    } else {
      for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--new-window") {
          options.forceNewWindow = true;
        } else if (!options.explicitPath) {
          options.explicitPath = std::filesystem::path(filemanager::startupPath(arg));
        } else {
          throw std::runtime_error("Expected at most one local directory path or file URI");
        }
      }
    }

    if (options.explicitPath && !options.forceNewWindow) {
      const filemanager::InheritedPreferences shellConfig;
      const filemanager::FileManagerSettings settings(shellConfig);
      setDiskLogLevel(settings.diskLogLevel());
      std::string_view activationToken;
      if (const char* envToken = std::getenv("XDG_ACTIVATION_TOKEN");
          envToken != nullptr && envToken[0] != '\0') {
        activationToken = envToken;
      } else if (
          const char* startupId = std::getenv("DESKTOP_STARTUP_ID");
          startupId != nullptr && startupId[0] != '\0'
      ) {
        activationToken = startupId;
      }
      if (!filemanager::InstanceCoordinator::isValidActivationToken(activationToken)) {
        activationToken = {};
      }
      if (settings.externalOpenMode() == filemanager::ExternalOpenMode::NewTab
          && filemanager::InstanceCoordinator::tryForwardOpenTab(
              *options.explicitPath,
              {},
              activationToken
          )) {
        Logger("files").debug("Forwarded an open request to an existing instance");
        return 0;
      }
    }
    FileManager manager(std::move(options), setupFolderIcons(stateDir));
    return manager.run();
  } catch (const std::exception& error) {
    Logger("files").error("Startup or runtime failure: {}", error.what());
    flushLogFile();
    return 1;
  } catch (...) {
    Logger("files").error("Startup or runtime failure: unknown exception");
    flushLogFile();
    return 1;
  }
}

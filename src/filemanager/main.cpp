#include "core/files/resource_paths.h"
#include "core/log_file.h"
#include "filemanager/file_manager.h"
#include "filemanager/preview/thumbnail_provider.h"
#include "filemanager/startup_path.h"
#include "net/http_client.h"

#include <cstdlib>
#include <exception>
#include <string_view>

int main(int argc, char** argv) {
  initLogFile({.application = "files", .basename = "files", .dailyRetentionDays = 7});
  setDiskLogLevel(LogLevel::Info);
  initLogLevelFromEnvironment();
  installCrashDiagnostics();
  installGlibLogHandler();
  try {
    if (argc == 4 && std::string_view(argv[1]) == "--internal-preview-image")
      return filemanager::preview::runImageWorker(argv[2], argv[3]);

    FileManager::StartupOptions options;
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

    paths::setInstallPaths(NYTHERA_INSTALL_PREFIX, NYTHERA_INSTALL_DATADIR);
    HttpClient::setUserAgent("nythera/" NYTHERA_VERSION);
    paths::selectFilesAssets();
    if (options.explicitPath && !options.forceNewWindow) {
      const ConfigService shellConfig(ConfigService::SettingsAccess::InheritanceOnly);
      const filemanager::FileManagerSettings settings(shellConfig);
      setDiskLogLevel(settings.diskLogLevel());
      std::string_view activationToken;
      if (const char* envToken = std::getenv("XDG_ACTIVATION_TOKEN"); envToken != nullptr && envToken[0] != '\0') {
        activationToken = envToken;
      } else if (
          const char* startupId = std::getenv("DESKTOP_STARTUP_ID"); startupId != nullptr && startupId[0] != '\0'
      ) {
        activationToken = startupId;
      }
      if (!filemanager::InstanceCoordinator::isValidActivationToken(activationToken)) {
        activationToken = {};
      }
      if (settings.externalOpenMode() == filemanager::ExternalOpenMode::NewTab
          && filemanager::InstanceCoordinator::tryForwardOpenTab(*options.explicitPath, {}, activationToken)) {
        Logger("files").debug("Forwarded an open request to an existing instance");
        return 0;
      }
    }
    FileManager manager(std::move(options));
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

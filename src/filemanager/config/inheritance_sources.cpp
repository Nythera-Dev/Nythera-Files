#include "filemanager/config/inheritance_sources.h"

#include "config/application_paths.h"
#include "config/state_store.h"
#include "util/string_utils.h"

#include <filesystem>

namespace filemanager {
  namespace {
    namespace fs = std::filesystem;

    bool hasDocuments(const fs::path& directory, std::string_view excluded = {}) {
      if (directory.empty())
        return false;
      std::error_code ec;
      for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& path = it->path();
        if (path.extension() == ".toml" && path.filename() != excluded && it->is_regular_file(ec))
          return true;
      }
      return false;
    }

    // Interpret legacy appearance values in memory. Only Shell migrates a profile on disk.
    void readLegacyAppearance(toml::table& root) {
      if (auto* location = root["location"].as_table();
          location && !location->contains("custom_schedule")) {
        const auto& loc = *location;
        if (!loc["sunset"].value_or(std::string_view{}).empty()
            && !loc["sunrise"].value_or(std::string_view{}).empty()
            && !loc["auto_locate"].value_or(false)
            && loc["address"].value_or(std::string_view{}).empty()
            && !(loc["latitude"].is_number() && loc["longitude"].is_number()))
          location->insert("custom_schedule", true);
      }
      if (auto* theme = root["theme"].as_table()) {
        const auto custom =
            StringUtils::toLower((*theme)["custom_palette"].value_or(std::string_view{}));
        if ((*theme)["source"].value_or(std::string_view{}) == "custom"
            && (custom == "scarlet-protocol" || custom == "scarlet protocol")) {
          theme->insert_or_assign("source", "builtin");
          theme->insert_or_assign("builtin", "nythera");
          theme->erase("custom_palette");
        }
      }
    }
  } // namespace

  nythera::config::SourcedMergeResult loadInheritedSources() {
    using namespace nythera::config;
    const fs::path shell = FileUtils::applicationConfigDir("shell");
    const fs::path root = FileUtils::configDir();
    const fs::path shared = FileUtils::sharedThemeConfigPath();
    const fs::path state = FileUtils::stateDir();
    const fs::path sidecar = state.empty() ? fs::path{} : state / "settings.toml";
    std::error_code ec;
    const bool hasSidecar = !sidecar.empty() && fs::exists(sidecar, ec);
    const bool legacy = !hasDocuments(shell) && (hasDocuments(root, "theme.toml") || hasSidecar);
    std::vector<fs::path> bases;
    if (!legacy && !shared.empty())
      bases.push_back(shared);
    auto loaded =
        mergeConfigWithSources((legacy ? root : shell).string(), {}, bases, "nythera/shell");
    auto& config = loaded.config;
    if (!shell.empty())
      loaded.watchPaths.push_back(shell);
    if (!root.empty())
      loaded.watchPaths.push_back(root);
    if (!sidecar.empty())
      loaded.watchPaths.push_back(sidecar);
    if (legacy && hasSidecar) {
      try {
        deepMerge(config.merged, toml::parse_file(sidecar.string()));
        config.loadedFiles.push_back(sidecar);
      } catch (const toml::parse_error& e) {
        config.firstError = e.description();
        config.firstErrorOrigin = parseErrorOrigin(e, sidecar);
      }
    }
    readLegacyAppearance(config.merged);

    // Resolve state independently. A split state file wins even during a legacy config read.
    if (!state.empty()) {
      const fs::path split = state / "shell";
      const auto stateFile = split / "state.toml";
      const bool legacyState =
          legacy && !fs::exists(stateFile, ec) && !fs::exists(split / ".setup-complete", ec);
      StateStore store;
      store.setPath(legacyState ? state / "state.toml" : stateFile);
      store.loadReadOnly(false);
      loaded.watchPaths.push_back(stateFile);
      if (legacyState)
        loaded.watchPaths.push_back(store.path());
      for (const auto* key : {"default", "last"}) {
        if (const auto value = store.stringValue("wallpaper", key); value && !value->empty()) {
          const toml::table overrides{
              {"wallpaper", toml::table{{key, toml::table{{"path", *value}}}}}
          };
          deepMerge(config.merged, overrides);
        }
      }
    }
    return loaded;
  }

  std::string inheritedWallpaperPath(const toml::table& root) {
    for (const auto* key : {"last", "default"}) {
      if (auto path = root["wallpaper"][key]["path"].value<std::string>(); path && !path->empty())
        return FileUtils::expandUserPath(*path).string();
    }
    return {};
  }
} // namespace filemanager

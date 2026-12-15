#include "filemanager/config/inherited_preferences.h"

#include "config/schema/appearance_schema.h"
#include "config/schema/engine.h"
#include "config/schema/ranges.h"
#include "core/log.h"
#include "filemanager/config/inheritance_sources.h"
#include "util/string_utils.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>

namespace filemanager {

  namespace {
    namespace fs = std::filesystem;
    using namespace nythera::config;

    constexpr Logger kLog("shell-inheritance");
    constexpr auto kWatchMask = IN_CLOSE_WRITE
        | IN_CREATE
        | IN_DELETE
        | IN_MOVED_TO
        | IN_MOVED_FROM
        | IN_ATTRIB
        | IN_DELETE_SELF
        | IN_MOVE_SELF;

    template <typename T>
    void readSection(
        const toml::table& root,
        std::string_view name,
        T& value,
        const nythera::config::schema::Schema<T>& schema,
        nythera::config::schema::Diagnostics& diagnostics
    ) {
      if (const auto* section = root[name].as_table())
        nythera::config::schema::readInto(*section, value, schema, name, diagnostics);
    }

    PanelTransparencyMode readTransparency(const toml::node_view<const toml::node>& node) {
      const auto value = node.value_exact<std::string_view>();
      for (const auto& option : kPanelTransparencyModes) {
        if (value && *value == option.key)
          return option.value;
      }
      return PanelTransparencyMode::Solid;
    }

    PanelHazeMode readHazeMode(const toml::node_view<const toml::node>& node) {
      const auto value = node.value_exact<std::string_view>();
      for (const auto& option : kPanelHazeModes) {
        if (value && *value == option.key)
          return option.value;
      }
      return PanelHazeMode::Animated;
    }

    ShadowConfig readShadow(const toml::node_view<const toml::node>& node) {
      ShadowConfig result;
      if (const auto* table = node.as_table()) {
        if (const auto direction = (*table)["direction"].value_exact<std::string_view>()) {
          for (const auto& option : kShadowDirections) {
            if (*direction == option.key) {
              result.direction = option.value;
              break;
            }
          }
        }
        if (const auto alpha = (*table)["alpha"].value<float>(); alpha && std::isfinite(*alpha))
          result.alpha = std::clamp(*alpha, 0.0F, 1.0F);
      }
      return result;
    }

    std::optional<fs::path> nearestExistingDirectory(fs::path path) {
      std::error_code ec;
      while (!path.empty() && !fs::is_directory(path, ec)) {
        ec.clear();
        const fs::path parent = path.parent_path();
        if (parent == path)
          return std::nullopt;
        path = parent;
      }
      if (path.empty())
        return std::nullopt;
      return path;
    }
  } // namespace

  InheritedPreferences::InheritedPreferences() { reload(); }

  void InheritedPreferences::checkReload() {
    if (m_inotify.fd() < 0)
      return;
    bool changed = false;
    m_inotify.drain([&](const inotify_event* event) {
      if ((event->mask & IN_IGNORED) != 0)
        return;
      if ((event->mask & IN_Q_OVERFLOW) != 0) {
        changed = true;
        return;
      }
      const auto watch = m_watches.find(event->wd);
      if (watch == m_watches.end())
        return;
      if ((event->mask & (IN_DELETE_SELF | IN_MOVE_SELF)) != 0) {
        changed = true;
        return;
      }
      if (event->len == 0)
        return;
      const std::string_view name(event->name);
      if (watch->second.names.contains(std::string(name))
          || (watch->second.scanToml && name.ends_with(".toml")))
        changed = true;
    });
    if (changed)
      m_reloadTimer.start(std::chrono::milliseconds(150), [this] { reload(true); });
  }

  void InheritedPreferences::reload(bool notify) {
    const auto loaded = loadInheritedSources();
    updateWatches(loaded);
    if (!loaded.config.firstError.empty()) {
      kLog.warn("Retaining the previous inherited appearance: {}", loaded.config.firstError);
      return;
    }

    InheritedShellPreferences next;
    ThemeConfig theme;
    LocationConfig location;
    AccessibilityConfig accessibility;
    ShadowConfig shadow;
    KeybindsConfig keybinds;
    nythera::config::schema::Diagnostics diagnostics;
    try {
      readSection(loaded.config.merged, "theme", theme, schema::themeSchema(), diagnostics);
      readSection(
          loaded.config.merged,
          "location",
          location,
          schema::locationSchema(),
          diagnostics
      );
      readSection(
          loaded.config.merged,
          "accessibility",
          accessibility,
          schema::accessibilitySchema(),
          diagnostics
      );
      readSection(
          loaded.config.merged,
          "keybinds",
          keybinds,
          schema::keybindsSchema(),
          diagnostics
      );

      const auto shell = loaded.config.merged["shell"];
      if (auto font = shell["font_family"].value<std::string>()) {
        auto trimmed = StringUtils::trim(*font);
        if (!trimmed.empty())
          next.fontFamily = std::move(trimmed);
      }
      next.readlineShortcuts = shell["readline_shortcuts"].value_or(next.readlineShortcuts);
      next.animation.enabled = shell["animation"]["enabled"].value_or(next.animation.enabled);
      if (const auto speed = shell["animation"]["speed"].value<float>();
          speed && std::isfinite(*speed))
        next.animation.speed = schema::applyRange(*speed, schema::kAnimationSpeedRange);
      next.panel.transparencyMode = readTransparency(shell["panel"]["transparency_mode"]);
      next.panel.hazeEnabled = shell["panel"]["haze_enabled"].value_or(next.panel.hazeEnabled);
      next.panel.hazeMode = readHazeMode(shell["panel"]["haze_mode"]);
      if (const auto* surfaces = shell["panel"]["haze_surfaces"].as_table()) {
        for (const auto& [name, value] : *surfaces) {
          if (const auto enabled = value.value<bool>())
            next.panel.hazeSurfaces.emplace(std::string(name.str()), *enabled);
        }
      }
      shadow = readShadow(shell["shadow"]);

    } catch (const std::exception& error) {
      kLog.warn("Retaining the previous inherited appearance: {}", error.what());
      return;
    }
    if (diagnostics.hasFatalErrors())
      return;
    for (const auto& entry : diagnostics.entries) {
      if (entry.severity == schema::Diagnostics::Severity::Warning)
        kLog.warn("{}", entry.describe());
    }

    const bool loadedConfig = !loaded.config.loadedFiles.empty();
    const std::string wallpaper = inheritedWallpaperPath(loaded.config.merged);
    const bool changed = m_config.fontFamily != next.fontFamily
        || m_config.readlineShortcuts != next.readlineShortcuts
        || m_config.animation.enabled != next.animation.enabled
        || m_config.animation.speed != next.animation.speed
        || m_config.panel.transparencyMode != next.panel.transparencyMode
        || m_config.panel.hazeEnabled != next.panel.hazeEnabled
        || m_config.panel.hazeSurfaces != next.panel.hazeSurfaces
        || m_config.panel.hazeMode != next.panel.hazeMode
        || m_theme != theme
        || m_location != location
        || m_accessibility != accessibility
        || m_shadow != shadow
        || m_keybinds != keybinds
        || m_paletteWallpaperPath != wallpaper
        || m_hasLoadedConfig != loadedConfig;
    m_config = std::move(next);
    m_theme = std::move(theme);
    m_location = std::move(location);
    m_accessibility = accessibility;
    m_shadow = shadow;
    m_keybinds = std::move(keybinds);
    m_paletteWallpaperPath = wallpaper;
    m_hasLoadedConfig = loadedConfig;
    if (loadedConfig && !notify)
      kLog.info("Loaded Shell settings for appearance inheritance");
    if (notify && changed && m_onReload)
      m_onReload();
  }

  void InheritedPreferences::updateWatches(const SourcedMergeResult& loaded) {
    decltype(m_watches) next;
    const auto add = [&](const fs::path& target, bool directory) {
      if (target.empty())
        return;
      const auto parent = nearestExistingDirectory(directory ? target : target.parent_path());
      if (!parent)
        return;
      const auto descriptor = m_inotify.watch(*parent, kWatchMask);
      if (!descriptor)
        return;
      auto& watch = next[*descriptor];
      const auto relative = target.lexically_relative(*parent);
      if (directory && (relative.empty() || relative == "."))
        watch.scanToml = true;
      else if (!relative.empty())
        watch.names.insert(relative.begin()->string());
    };
    // Keep watching the link name as well as its target across atomic replacements.
    for (const auto& path : loaded.watchPaths) {
      if (path.empty())
        continue;
      std::error_code ec;
      add(path, false);
      if (fs::is_directory(path, ec))
        add(path, true);
      const auto target = fs::read_symlink(path, ec);
      if (!ec)
        add((path.parent_path() / target).lexically_normal(), false);
    }
    for (const auto& path : loaded.config.loadedFiles)
      add(path, false);
    for (const auto& dir : loaded.config.includeDirs)
      add(dir, true);
    for (const auto& [descriptor, watch] : m_watches) {
      if (!next.contains(descriptor))
        m_inotify.unwatch(descriptor);
    }
    m_watches = std::move(next);
  }

} // namespace filemanager

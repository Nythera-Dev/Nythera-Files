#pragma once

#include "config/appearance.h"
#include "config/config_merge.h"
#include "core/inotify/inotify.h"
#include "core/timer_manager.h"

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace filemanager {

  struct InheritedShellPreferences {
    struct Panel {
      PanelTransparencyMode transparencyMode = PanelTransparencyMode::Solid;
      bool hazeEnabled = true;
      std::map<std::string, bool> hazeSurfaces;
      PanelHazeMode hazeMode = PanelHazeMode::Animated;
    };
    struct Animation {
      bool enabled = true;
      float speed = 1.0F;
    };

    std::string fontFamily = "sans-serif";
    bool readlineShortcuts = false;
    Panel panel;
    Animation animation;
  };

  // Files reads the shared appearance preferences without constructing Shell services or state.
  class InheritedPreferences final : public AppearanceProvider {
  public:
    using ReloadCallback = std::function<void()>;

    InheritedPreferences();
    ~InheritedPreferences() override = default;

    InheritedPreferences(const InheritedPreferences&) = delete;
    InheritedPreferences& operator=(const InheritedPreferences&) = delete;

    void setReloadCallback(ReloadCallback callback) { m_onReload = std::move(callback); }
    [[nodiscard]] bool hasLoadedConfig() const noexcept { return m_hasLoadedConfig; }
    [[nodiscard]] const InheritedShellPreferences& config() const noexcept { return m_config; }
    [[nodiscard]] bool
    matchesKeybind(KeybindAction action, std::uint32_t sym, std::uint32_t modifiers) const {
      return matchesConfiguredKeybind(m_keybinds, action, sym, modifiers);
    }
    [[nodiscard]] int watchFd() const noexcept { return m_inotify.fd(); }
    void checkReload();
    void forceReload() { reload(true); }

    [[nodiscard]] const ThemeConfig& themeConfig() const override { return m_theme; }
    [[nodiscard]] const LocationConfig& locationConfig() const override { return m_location; }
    [[nodiscard]] const AccessibilityConfig& accessibilityConfig() const override {
      return m_accessibility;
    }
    [[nodiscard]] const ShadowConfig& shadowConfig() const override { return m_shadow; }
    [[nodiscard]] std::string getPaletteWallpaperPath() const override {
      return m_paletteWallpaperPath;
    }

  private:
    void reload(bool notify = false);
    void updateWatches(const nythera::config::SourcedMergeResult& loaded);

    struct Watch {
      std::set<std::string> names;
      bool scanToml = false;
    };

    std::map<int, Watch> m_watches;
    Inotify m_inotify;
    Timer m_reloadTimer;
    ReloadCallback m_onReload;
    InheritedShellPreferences m_config;
    ThemeConfig m_theme;
    LocationConfig m_location;
    AccessibilityConfig m_accessibility;
    ShadowConfig m_shadow;
    KeybindsConfig m_keybinds;
    std::string m_paletteWallpaperPath;
    bool m_hasLoadedConfig = false;
  };

} // namespace filemanager

#pragma once

#include "config/appearance.h"
#include "theme/shared_appearance.h"

#include <functional>
#include <map>
#include <memory>
#include <string>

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

  // Extracts Files-specific non-theme Shell-inherited preferences from
  // nythera::theme::SharedAppearance without duplicating config loading or watching.
  class InheritedPreferences final : public AppearanceProvider {
  public:
    using ReloadCallback = std::function<void()>;

    // Default constructor owns its own SharedAppearance (convenient for standalone tests/tools).
    InheritedPreferences();
    // Borrows an external SharedAppearance (e.g. from ApplicationTheme) so there is a single
    // file watcher and single parse pass in production.
    explicit InheritedPreferences(nythera::theme::SharedAppearance& sharedAppearance);
    ~InheritedPreferences() override;

    InheritedPreferences(const InheritedPreferences&) = delete;
    InheritedPreferences& operator=(const InheritedPreferences&) = delete;

    void setReloadCallback(ReloadCallback callback) { m_onReload = std::move(callback); }
    [[nodiscard]] bool hasLoadedConfig() const noexcept { return m_shared.hasLoadedConfig(); }
    [[nodiscard]] const InheritedShellPreferences& config() const noexcept { return m_config; }
    [[nodiscard]] bool
    matchesKeybind(KeybindAction action, std::uint32_t sym, std::uint32_t modifiers) const {
      return matchesConfiguredKeybind(m_keybinds, action, sym, modifiers);
    }
    [[nodiscard]] int watchFd() const noexcept { return m_shared.watchFd(); }
    void checkReload() { m_shared.checkReload(); }
    void forceReload() { m_shared.forceReload(); }

    // Called from ApplicationTheme::setShellReloadCallback (when borrowing) or internally
    // (when owning SharedAppearance). Returns true if any Files-specific preference changed.
    bool updateFromMergedConfig(const toml::table& merged, bool notify = true);

    [[nodiscard]] nythera::theme::SharedAppearance& sharedAppearance() noexcept { return m_shared; }
    [[nodiscard]] const nythera::theme::SharedAppearance& sharedAppearance() const noexcept {
      return m_shared;
    }

    [[nodiscard]] const ThemeConfig& themeConfig() const override { return m_shared.themeConfig(); }
    [[nodiscard]] const LocationConfig& locationConfig() const override {
      return m_shared.locationConfig();
    }
    [[nodiscard]] const AccessibilityConfig& accessibilityConfig() const override {
      return m_shared.accessibilityConfig();
    }
    [[nodiscard]] const ShadowConfig& shadowConfig() const override {
      return m_shared.shadowConfig();
    }
    [[nodiscard]] std::string getPaletteWallpaperPath() const override {
      return m_shared.getPaletteWallpaperPath();
    }

  private:
    std::unique_ptr<nythera::theme::SharedAppearance> m_ownedShared;
    nythera::theme::SharedAppearance& m_shared;
    ReloadCallback m_onReload;
    InheritedShellPreferences m_config;
    KeybindsConfig m_keybinds;
  };

} // namespace filemanager

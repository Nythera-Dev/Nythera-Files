#include "filemanager/window/files_appearance_controller.h"

#include "core/log.h"
#include "filemanager/config/file_manager_settings.h"
#include "render/animation/motion_service.h"
#include "render/animation/surface_haze.h"
#include "render/render_context.h"
#include "system/icon_resolver.h"
#include "theme/fixed_palette.h"
#include "theme/fixed_palette_json.h"
#include "theme/theme_service.h"

#include <utility>

namespace filemanager {

  FilesAppearanceController::FilesAppearanceController(
      const InheritedPreferences& inheritedPreferences,
      const FileManagerSettings& settings,
      nythera::theme::ThemeService& themeService,
      RenderContext& renderContext,
      FileWatcher& fileWatcher,
      std::function<void()> onThemeFileChanged
  )
      : m_inheritedPreferences(inheritedPreferences),
        m_settings(settings),
        m_themeService(themeService),
        m_renderContext(renderContext),
        m_fileWatcher(fileWatcher),
        m_onThemeFileChanged(std::move(onThemeFileChanged)) {}

  FilesAppearanceController::~FilesAppearanceController() {
    if (m_themeFileWatch)
      m_fileWatcher.unwatch(std::exchange(m_themeFileWatch, 0));
  }

  void
  FilesAppearanceController::applyFilesPalette(const nythera::theme::GeneratedPalette& inherited) {
    const bool inherit = m_settings.inheritShellTheme();
    const bool light = inherit && m_themeService.resolvedShellMode() == "light";
    auto dark = nythera::theme::mapGeneratedPaletteMode(inherited.dark);
    auto lightPalette = nythera::theme::mapGeneratedPaletteMode(inherited.light);
    if (!inherit) {
      const auto* builtin = nythera::theme::findBuiltinPalette("Nythera");
      if (builtin) {
        const auto defaults = nythera::theme::expandBuiltinPalette(*builtin);
        dark = nythera::theme::mapGeneratedPaletteMode(defaults.dark);
        lightPalette = nythera::theme::mapGeneratedPaletteMode(defaults.light);
      }
    }
    if (const auto path = m_settings.themeFile(); !path.empty()) {
      if (const auto file = nythera::theme::parseUiPaletteFile(path)) {
        dark = file->dark;
        lightPalette = file->light;
      }
    }
    const auto overrides = m_settings.themeColorOverrides();
    m_filesDarkPalette = applyColorRoleOverrides(dark, overrides);
    m_filesLightPalette = applyColorRoleOverrides(lightPalette, overrides);
    setResolvedThemeLight(light);
    setPalette(light ? m_filesLightPalette : m_filesDarkPalette);
    if (inherit)
      Logger("shell-inheritance")
          .info("Files applied inherited Shell appearance ({} mode)", light ? "light" : "dark");
  }

  void FilesAppearanceController::watchThemeFile() {
    const auto path = m_settings.themeFile();
    if (path == m_watchedThemeFile)
      return;
    m_watchedThemeFile = path;
    if (m_themeFileWatch)
      m_fileWatcher.unwatch(std::exchange(m_themeFileWatch, 0));
    if (!path.empty()) {
      m_themeFileWatch = m_fileWatcher.watch(
          path,
          [this, path] {
            Logger("files").info("Theme file '{}' reloaded", path.string());
            m_themeService.apply();
            if (m_onThemeFileChanged)
              m_onThemeFileChanged();
          },
          FileWatcher::WatchTrigger::WriteCompleted
      );
    }
  }

  void FilesAppearanceController::applyThemeAndAppearance() {
    watchThemeFile();
    MotionService::instance().setEnabled(m_settings.effectiveAnimationsEnabled());
    MotionService::instance().setSpeed(m_settings.effectiveAnimationSpeed());
    const bool shellPresent = m_inheritedPreferences.hasLoadedConfig();
    const bool inherit = shellPresent && m_settings.inheritShellTheme();
    const auto& panel = m_inheritedPreferences.config().panel;
    const bool hazeOn = m_settings.effectiveHazeEnabled();
    const bool shellAllowsWindows = !inherit
        || m_settings.hazeEnabledOverride().has_value()
        || !panel.hazeSurfaces.contains("windows")
        || panel.hazeSurfaces.at("windows");
    const bool animated = !inherit || panel.hazeMode == PanelHazeMode::Animated;
    SurfaceHaze::instance().configure(
        hazeOn && shellAllowsWindows,
        animated && m_settings.effectiveAnimationsEnabled(),
        {{"files-main", true}},
        false
    );
    IconResolver::setOverrideTheme(m_settings.iconThemeOverride());
    m_renderContext.setTextFontFamily(m_settings.effectiveFontFamily());
    m_themeService.apply();
  }

  bool FilesAppearanceController::exportTheme(
      const std::filesystem::path& path,
      std::string& error
  ) const {
    return nythera::theme::writePaletteFile(path, m_filesDarkPalette, m_filesLightPalette, &error);
  }

} // namespace filemanager

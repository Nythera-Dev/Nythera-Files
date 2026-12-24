#include "filemanager/window/files_appearance_controller.h"

#include "filemanager/config/file_manager_settings.h"
#include "render/animation/motion_service.h"
#include "render/animation/surface_haze.h"
#include "render/render_context.h"
#include "system/icon_resolver.h"
#include "theme/application_theme.h"

namespace filemanager {

  FilesAppearanceController::FilesAppearanceController(
      const InheritedPreferences& inheritedPreferences,
      const FileManagerSettings& settings,
      nythera::theme::ApplicationTheme& applicationTheme,
      RenderContext& renderContext
  )
      : m_inheritedPreferences(inheritedPreferences),
        m_settings(settings),
        m_applicationTheme(applicationTheme),
        m_renderContext(renderContext) {}

  void FilesAppearanceController::applyThemeAndAppearance(bool animate) {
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
    m_applicationTheme.setOverrides(m_settings.applicationThemeOverrides(), animate);
    if (!animate) {
      m_applicationTheme.apply();
    }
  }

  bool FilesAppearanceController::exportTheme(
      const std::filesystem::path& path,
      std::string& error
  ) const {
    return m_applicationTheme.exportTheme(path, error);
  }

  const Palette& FilesAppearanceController::darkPalette() const noexcept {
    return m_applicationTheme.darkPalette();
  }

  const Palette& FilesAppearanceController::lightPalette() const noexcept {
    return m_applicationTheme.lightPalette();
  }

} // namespace filemanager

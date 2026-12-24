#pragma once

#include "filemanager/config/inherited_preferences.h"
#include "ui/palette.h"

#include <filesystem>
#include <string>

class RenderContext;

namespace nythera::theme {
  class ApplicationTheme;
} // namespace nythera::theme

namespace filemanager {

  class FileManagerSettings;

  /// Manages Files-specific appearance settings (motion, haze, icon theme, font) and
  /// delegates palette resolution, theme overrides, live theme_file watching, and export
  /// to nythera::theme::ApplicationTheme.
  class FilesAppearanceController {
  public:
    FilesAppearanceController(
        const InheritedPreferences& inheritedPreferences,
        const FileManagerSettings& settings,
        nythera::theme::ApplicationTheme& applicationTheme,
        RenderContext& renderContext
    );

    FilesAppearanceController(const FilesAppearanceController&) = delete;
    FilesAppearanceController& operator=(const FilesAppearanceController&) = delete;

    void applyThemeAndAppearance(bool animate = true);

    [[nodiscard]] bool exportTheme(const std::filesystem::path& path, std::string& error) const;

    [[nodiscard]] const Palette& darkPalette() const noexcept;
    [[nodiscard]] const Palette& lightPalette() const noexcept;

  private:
    const InheritedPreferences& m_inheritedPreferences;
    const FileManagerSettings& m_settings;
    nythera::theme::ApplicationTheme& m_applicationTheme;
    RenderContext& m_renderContext;
  };

} // namespace filemanager

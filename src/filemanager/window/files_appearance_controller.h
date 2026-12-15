#pragma once

#include "core/files/file_watcher.h"
#include "filemanager/config/inherited_preferences.h"
#include "ui/palette.h"

#include <filesystem>
#include <functional>
#include <string>

class RenderContext;

namespace nythera::theme {
  struct GeneratedPalette;
  class ThemeService;
} // namespace nythera::theme

namespace filemanager {

  class FileManagerSettings;

  /// Manages Files-specific palette resolution, custom theme file watching,
  /// appearance settings (motion, haze, icon theme, font), and theme export.
  class FilesAppearanceController {
  public:
    FilesAppearanceController(
        const InheritedPreferences& inheritedPreferences,
        const FileManagerSettings& settings,
        nythera::theme::ThemeService& themeService,
        RenderContext& renderContext,
        FileWatcher& fileWatcher,
        std::function<void()> onThemeFileChanged
    );
    ~FilesAppearanceController();

    FilesAppearanceController(const FilesAppearanceController&) = delete;
    FilesAppearanceController& operator=(const FilesAppearanceController&) = delete;

    void applyFilesPalette(const nythera::theme::GeneratedPalette& inherited);
    void applyThemeAndAppearance();
    void watchThemeFile();

    [[nodiscard]] bool exportTheme(const std::filesystem::path& path, std::string& error) const;

    [[nodiscard]] const Palette& darkPalette() const noexcept { return m_filesDarkPalette; }
    [[nodiscard]] const Palette& lightPalette() const noexcept { return m_filesLightPalette; }

  private:
    const InheritedPreferences& m_inheritedPreferences;
    const FileManagerSettings& m_settings;
    nythera::theme::ThemeService& m_themeService;
    RenderContext& m_renderContext;
    FileWatcher& m_fileWatcher;
    std::function<void()> m_onThemeFileChanged;

    std::filesystem::path m_watchedThemeFile;
    FileWatcher::WatchId m_themeFileWatch = 0;
    Palette m_filesDarkPalette{};
    Palette m_filesLightPalette{};
  };

} // namespace filemanager

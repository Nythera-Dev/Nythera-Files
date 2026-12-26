#include "filemanager/config/inherited_preferences.h"
#include "filemanager/settings/palette_colour_preference.h"
#include "render/text/font_family_catalog.h"
#include "system/icon_resolver.h"
#include "theme/fixed_palette_json.h"
#include "ui/settings/application_branding_settings.h"
#include "ui/settings/application_theme_settings.h"

#include <algorithm>
#include <charconv>
#include <format>

namespace filemanager {
  namespace {
    using StringOverride = bool (FileManagerSettings::*)(std::optional<std::string>);

    void catalogPreference(
        Flex& card,
        const SettingsPageContext& ctx,
        std::string title,
        const PreferencePath& key,
        std::vector<std::string> options,
        const std::optional<std::string>& overrideValue,
        StringOverride set
    ) {
      options.insert(options.begin(), "Inherit / default");
      auto selected = options.begin();
      if (overrideValue) {
        selected = std::find(options.begin() + 1, options.end(), *overrideValue);
        if (selected == options.end()) {
          options.push_back(*overrideValue);
          selected = options.end() - 1;
        }
      }
      const auto index = static_cast<std::size_t>(selected - options.begin());
      preferenceRow(
          card,
          ctx,
          std::move(title),
          {},
          key,
          ui::select({
              .options = std::move(options),
              .selectedIndex = index,
              .width = 195.F * ctx.scale,
              .onSelectionChanged = [mutate = ctx.mutate,
                                     set](std::size_t i, std::string_view value) {
                auto next = i == 0 ? std::nullopt : std::optional(std::string(value));
                mutate([set, next = std::move(next)](FileManagerSettings& settings) {
                  return (settings.*set)(next);
                });
              },
          })
      );
    }
  } // namespace

  void buildAppearanceSettingsPage(Flex& parent, const SettingsPageContext& ctx) {
    auto& theme = *addPreferenceCard(parent, "Theme", "palette", ctx);
    const ui::ApplicationThemeSettingsProps themeProps{
        .overrides = ctx.settings.applicationThemeOverrides(),
        .scale = ctx.scale,
        .scopeKey =
            ctx.categoryId.empty() ? std::string("appearance") : std::string(ctx.categoryId),
        .applicationName = "Files",
        .defaultExportFilename = "Nythera-Files.json",
        .importTitle = "Import Files theme",
        .exportTitle = "Export Files theme",
        .modifiedOnly = ctx.modifiedOnly,
        .disclosureState = ctx.modifiedOnly ? nullptr : ctx.disclosure,
        .onDisclosureChanged = ctx.onDisclosureChanged,
        .onInheritShellChanged =
            [mutate = ctx.mutate](bool inherit) {
              mutate([inherit](FileManagerSettings& settings) {
                return settings.setInheritShellTheme(inherit);
              });
            },
        .onModeOverrideChanged =
            [mutate = ctx.mutate](std::optional<ThemeMode> mode) {
              mutate([mode](FileManagerSettings& settings) {
                return settings.setThemeModeOverride(mode);
              });
            },
        .onThemeFileChanged =
            [mutate = ctx.mutate](const std::filesystem::path& path) {
              mutate([path](FileManagerSettings& settings) { return settings.setThemeFile(path); });
            },
        .onThemeFileReset =
            [mutate = ctx.mutate] {
              mutate([](FileManagerSettings& settings) { return settings.setThemeFile({}); });
            },
        .onExportTheme = ctx.exportTheme,
        .onColorOverrideChanged =
            [mutate = ctx.mutate](ColorRole role, const Color& color) {
              mutate([role, color](FileManagerSettings& settings) {
                return settings.setThemeColorOverride(role, color);
              });
            },
        .onColorOverrideReset =
            [mutate = ctx.mutate](ColorRole role) {
              mutate([role](FileManagerSettings& settings) {
                return settings.setThemeColorOverride(role, std::nullopt);
              });
            },
        .onClearAllColorOverrides =
            [mutate = ctx.mutate] {
              mutate([](FileManagerSettings& settings) {
                return settings.clearAllThemeColorOverrides();
              });
            },
        .chooseFile =
            [choose = ctx.chooseFile](
                bool saveMode,
                const std::vector<std::string>& extensions,
                std::string defaultFilename,
                std::string title,
                std::function<void(const std::filesystem::path&)> onSelected
            ) {
              if (!choose) {
                return;
              }
              choose(
                  {.mode = saveMode ? FileDialogMode::Save : FileDialogMode::Open,
                   .extensions = extensions,
                   .defaultFilename = std::move(defaultFilename),
                   .title = std::move(title)},
                  std::move(onSelected)
              );
            },
        .pickColor = ctx.pickColor,
        .showStatus = ctx.showStatus,
    };
    ui::addApplicationThemeSettingsRows(theme, themeProps);
    using Transparency = std::optional<PanelTransparencyMode>;
    choicePreference(
        theme,
        ctx,
        "Transparency",
        {},
        {"theme", "transparency_mode"},
        {"Inherit / default", "Solid", "Soft", "Glass"},
        {Transparency{},
         Transparency(PanelTransparencyMode::Solid),
         Transparency(PanelTransparencyMode::Soft),
         Transparency(PanelTransparencyMode::Glass)},
        ctx.settings.transparencyModeOverride(),
        &FileManagerSettings::setTransparencyMode
    );

    auto& colors = *addPreferenceCard(parent, "Colour overrides", "color-swatch", ctx);
    ui::addApplicationThemeColorOverrideRows(colors, themeProps);

    auto& interface = *addPreferenceCard(parent, "Interface", "layout", ctx);
    catalogPreference(
        interface,
        ctx,
        "Font family",
        {"files", "font_family"},
        nythera::text::discoverFontFamilies(),
        ctx.settings.fontFamilyOverride(),
        &FileManagerSettings::setFontFamilyOverride
    );
    catalogPreference(
        interface,
        ctx,
        "Icon theme",
        {"files", "icon_theme"},
        IconResolver::availableThemes(),
        ctx.settings.iconThemeOverride(),
        &FileManagerSettings::setIconThemeOverride
    );
    {
      const PreferencePath brandingKey{"files", "branding_mode"};
      const bool brandingModified = ctx.settings.hasPreferenceKey(brandingKey);
      addPreferenceRow(
          interface,
          ctx,
          ui::makeApplicationBrandingSettingsRowProps({
              .currentMode = ctx.settings.brandingMode(),
              .scale = ctx.scale,
              .showReset = brandingModified,
              .onChange =
                  [mutate = ctx.mutate](BrandingMode mode) {
                    mutate([mode](FileManagerSettings& settings) {
                      return settings.setBrandingMode(mode);
                    });
                  },
              .onReset =
                  [mutate = ctx.mutate, brandingKey] {
                    mutate([brandingKey](FileManagerSettings& settings) {
                      return settings.reset(brandingKey);
                    });
                  },
          }),
          0.F,
          brandingModified,
          joinPreferenceKey(brandingKey)
      );
    }
    togglePreference(
        interface,
        ctx,
        "Show menu bar",
        {},
        {"files", "show_menu_bar"},
        ctx.settings.showApplicationMenuBar(),
        &FileManagerSettings::setShowApplicationMenuBar
    );
    choicePreference(
        interface,
        ctx,
        "Window decorations",
        "Auto adapts to the desktop environment.",
        {"files", "window_decorations"},
        {"Auto", "On", "Off"},
        {WindowDecorationsMode::Auto, WindowDecorationsMode::On, WindowDecorationsMode::Off},
        ctx.settings.windowDecorationsMode(),
        &FileManagerSettings::setWindowDecorationsMode
    );

    auto& effects = *addPreferenceCard(parent, "Effects", "sparkles", ctx);
    using Override = std::optional<bool>;
    choicePreference(
        effects,
        ctx,
        "Animations",
        {},
        {"files", "animations_enabled"},
        {"Inherit / default", "On", "Off"},
        {Override{}, Override(true), Override(false)},
        ctx.settings.animationsEnabledOverride(),
        &FileManagerSettings::setAnimationsEnabledOverride
    );
    preferenceRow(
        effects,
        ctx,
        "Animation speed",
        "0.25–4×. Press Enter to save.",
        {"files", "animation_speed"},
        ui::input({
            .value = ctx.settings.animationSpeedOverride()
                ? std::format("{:.2f}", *ctx.settings.animationSpeedOverride())
                : std::string{},
            .placeholder = std::format("Default ({:.2f}×)", ctx.settings.effectiveAnimationSpeed()),
            .width = 155.F,
            .onSubmit = [mutate = ctx.mutate, status = ctx.showStatus](const std::string& text) {
              if (text.empty()) {
                mutate([](FileManagerSettings& settings) {
                  return settings.setAnimationSpeedOverride({});
                });
                return;
              }
              float value = 0.F;
              const auto [end, error] =
                  std::from_chars(text.data(), text.data() + text.size(), value);
              if (error != std::errc{}
                  || end != text.data() + text.size()
                  || value < .25F
                  || value > 4.F) {
                status("Enter a speed from 0.25 to 4", true);
                return;
              }
              mutate([value](FileManagerSettings& settings) {
                return settings.setAnimationSpeedOverride(value);
              });
            },
        })
    );
    choicePreference(
        effects,
        ctx,
        "Nythera Haze",
        "Applies Nebula Haze to the main Files window.",
        {"files", "haze_enabled"},
        {"Inherit / default", "On", "Off"},
        {Override{}, Override(true), Override(false)},
        ctx.settings.hazeEnabledOverride(),
        &FileManagerSettings::setHazeEnabledOverride
    );
  }
} // namespace filemanager

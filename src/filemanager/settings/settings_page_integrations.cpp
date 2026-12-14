#include "filemanager/integrations/document_templates.h"
#include "filemanager/integrations/external_tools.h"
#include "filemanager/integrations/file_launch_controller.h"
#include "filemanager/settings/preference_rows.h"

namespace filemanager {

  void buildIntegrationsSettingsPage(Flex& parent, const SettingsPageContext& ctx) {
    namespace tools = external_tools;
    using tools::Preference;
    using Mode = Preference::Mode;
    auto* toolsCard = addPreferenceCard(parent, "Preferred Applications", "apps", ctx);
    const auto available = tools::discover({}, true);
    constexpr std::array titles{
        "Terminal emulator",
        "Disk usage analyser",
        "File comparison tool",
        "External archive manager"
    };
    for (std::size_t i = 0; i < titles.size(); ++i) {
      const auto tool = static_cast<tools::Tool>(i);
      const auto current = ctx.settings.toolPreference(tool);
      std::vector<std::string> labels{"Automatic"};
      std::vector<Preference> choices{{}};
      for (const auto& choice : available[i].choices) {
        auto* app = G_APP_INFO(choice.app.get());
        const char* id = g_app_info_get_id(app);
        if (id) {
          labels.push_back(FileLaunchController::applicationDisplayName(app));
          choices.push_back({Mode::Application, id});
        }
      }
      const auto found = std::ranges::find(choices, current);
      const auto selected = static_cast<std::size_t>(found - choices.begin());
      std::string subtitle;
      if (current.mode != Mode::Automatic && !tools::explicitChoice(tool, current).app)
        subtitle = "The saved application is unavailable. Files uses automatic discovery.";
      if (found == choices.end()) {
        labels.push_back(current.mode == Mode::Custom ? "Custom command" : current.value);
        choices.push_back(current);
      }
      auto control = ui::row(
          {.align = FlexAlign::Center, .gap = Style::spaceXs * ctx.scale},
          ui::select({
              .options = std::move(labels),
              .selectedIndex = selected,
              .fontSize = Style::fontSizeCaption * ctx.scale,
              .controlHeight = Style::controlHeightSm * ctx.scale,
              .width = 155.F * ctx.scale,
              .onSelectionChanged =
                  [mutate = ctx.mutate,
                   tool,
                   choices = std::move(choices)](std::size_t index, std::string_view) {
                    mutate([tool, pref = choices.at(index)](FileManagerSettings& settings) {
                      return settings.setToolPreference(tool, pref);
                    });
                  },
          }),
          ui::button({
              .text = current.mode == Mode::Custom ? "Edit Custom…" : "Custom…",
              .fontSize = Style::fontSizeCaption * ctx.scale,
              .variant = ButtonVariant::Outline,
              .minHeight = Style::controlHeightSm * ctx.scale,
              .onClick = [edit = ctx.editCustomTool, tool] { edit(tool); },
          })
      );
      preferenceRow(
          *toolsCard,
          ctx,
          titles[i],
          std::move(subtitle),
          {"files", tools::preferenceKeys[i]},
          std::move(control)
      );
    }

    auto* archivesCard =
        addPreferenceCard(parent, "Archive Settings", "archive", ctx, "Archive Preferences");
    togglePreference(
        *archivesCard,
        ctx,
        "Prefer external archive manager",
        "Browse supported archives in Files by default. Explicit browse and extraction actions "
        "remain available.",
        {"files", "prefer_external_archives"},
        ctx.settings.preferExternalArchives(),
        &FileManagerSettings::setPreferExternalArchives
    );
    togglePreference(
        *archivesCard,
        ctx,
        "Avoid redundant extraction folders",
        "When extracting an archive into a new folder, avoid creating an extra wrapper folder if "
        "the "
        "archive already has a single top-level directory.",
        {"files", "avoid_redundant_extraction_folders"},
        ctx.settings.avoidRedundantExtractionFolders(),
        &FileManagerSettings::setAvoidRedundantExtractionFolders
    );

    auto* associationsCard = addPreferenceCard(parent, "File Associations", "file-settings", ctx);
    preferenceRow(
        *associationsCard,
        ctx,
        "Default applications",
        "Manage system defaults and Files overrides for individual file types.",
        {"files", "file_associations"},
        ui::button({
            .text = "Manage Associations…",
            .fontSize = Style::fontSizeCaption * ctx.scale,
            .variant = ButtonVariant::Outline,
            .minHeight = Style::controlHeightSm * ctx.scale,
            .onClick = ctx.manageAssociations,
        })
    );

    if (!ctx.modifiedOnly) {
      auto& dependencies = *addPreferenceCard(parent, "Optional Dependencies", "packages", ctx);
      if (ctx.optionalDependenciesSection)
        *ctx.optionalDependenciesSection = static_cast<Flex*>(dependencies.parent());
      const auto optionalRow =
          [&](OptionalDependency tool, const char* name, const char* feature, const char* package) {
            std::string state = ctx.dependencyRefreshPending ? "Checking…" : "Unknown";
            auto color = colorSpecFromRole(ColorRole::OnSurfaceVariant);
            bool missing = false;
            if (ctx.dependencyStatus) {
              missing = !(*ctx.dependencyStatus)[static_cast<std::size_t>(tool)];
              state = missing ? "Missing" : "Available";
              color = missing
                  ? colorSpecFromRole(ColorRole::Error)
                  : fixedColorSpec(isResolvedLightTheme() ? hex("#16803C") : hex("#4ADE80"));
            }
            auto group = ui::column({.align = FlexAlign::Stretch});
            addPreferenceRow(
                *group,
                ctx,
                {
                    .title = name,
                    .subtitle = feature,
                    .control = ui::label({
                        .text = std::move(state),
                        .fontSize = Style::fontSizeCaption * ctx.scale,
                        .color = color,
                    }),
                    .scale = ctx.scale,
                }
            );
            if (missing) {
              group->addChild(
                  ui::label({
                      .text = std::string("Requires: ") + package,
                      .fontSize = Style::fontSizeCaption * ctx.scale,
                      .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
                      .maxLines = 0,
                  })
              );
            }
            dependencies.addChild(std::move(group));
          };
#ifdef NYTHERA_FILES_ARCHIVES
      optionalRow(
          OptionalDependency::SevenZip,
          "7-Zip",
          "Open, extract, and create password-protected 7z archives.",
          "7zip"
      );
#endif
      optionalRow(
          OptionalDependency::VideoFilmstrip,
          "ffmpegthumbnailer",
          "Filmstrip borders on video thumbnails.",
          "ffmpegthumbnailer"
      );
      optionalRow(
          OptionalDependency::Fzf,
          "fzf",
          "Fuzzy matching and advanced filename search modes.",
          "fzf"
      );
      optionalRow(
          OptionalDependency::Ripgrep,
          "Ripgrep",
          "Search plain-text file contents.",
          "ripgrep"
      );
      optionalRow(
          OptionalDependency::RipgrepAll,
          "Ripgrep-all",
          "Search extracted text from supported files and archives. Uses Ripgrep.",
          "ripgrep-all"
      );
      optionalRow(
          OptionalDependency::Pandoc,
          "Pandoc",
          "Search text in additional document formats such as DOCX and EPUB.",
          "pandoc"
      );
      optionalRow(
          OptionalDependency::Nmap,
          "Nmap",
          "General local network host discovery.",
          "nmap"
      );
      optionalRow(
          OptionalDependency::Avahi,
          "Avahi",
          "Discover advertised local network services and device metadata.",
          "avahi"
      );
      addPreferenceRow(
          dependencies,
          ctx,
          {
              .title = "Dependency availability",
              .control = ui::button({
                  .text = ctx.dependencyRefreshPending ? "Checking…" : "Refresh",
                  .fontSize = Style::fontSizeCaption * ctx.scale,
                  .enabled =
                      !ctx.dependencyRefreshPending && static_cast<bool>(ctx.refreshDependencies),
                  .onClick = ctx.refreshDependencies,
              }),
              .scale = ctx.scale,
          }
      );
    }
  }

  void buildCustomisationSettingsPage(Flex& parent, const SettingsPageContext& ctx) {
    const auto outline =
        [scale = ctx.scale](std::string label, std::function<void()> click, bool enabled = true) {
          return ui::button({
              .text = std::move(label),
              .fontSize = Style::fontSizeCaption * scale,
              .enabled = enabled,
              .variant = ButtonVariant::Outline,
              .minHeight = Style::controlHeightSm * scale,
              .onClick = std::move(click),
          });
        };
    auto* menus = addPreferenceCard(parent, "Context Menus", "list", ctx);
    for (const auto& menu : context_menus::menuInfos) {
      preferenceRow(
          *menus,
          ctx,
          menu.label,
          {},
          {"files", menu.key},
          outline("Edit Menu…", [edit = ctx.editContextMenu, menu = menu.menu] { edit(menu); })
      );
    }

    auto* actions = addPreferenceCard(parent, "Custom Actions", "terminal-2", ctx);
    preferenceRow(
        *actions,
        ctx,
        "Selection commands",
        "Custom actions run with your normal user permissions.",
        {"files", "custom_actions"},
        outline("Add Action…", [edit = ctx.editCustomAction] { edit(std::nullopt); })
    );
    for (const auto& action : ctx.settings.customActions()) {
      std::string description = action.enabled ? action.description : "Disabled";
      if (description.empty())
        description = action.command;
      addPreferenceRow(
          *actions,
          ctx,
          {
              .title = action.name,
              .subtitle = std::move(description),
              .control = ui::row(
                  {.align = FlexAlign::Center, .gap = Style::spaceXs * ctx.scale},
                  outline("Edit…", [edit = ctx.editCustomAction, id = action.id] { edit(id); }),
                  outline(
                      "Remove…",
                      [remove = ctx.removeCustomAction, id = action.id] { remove(id); }
                  )
              ),
              .scale = ctx.scale,
          },
          0.F,
          true
      );
    }

    auto* templates = addPreferenceCard(parent, "Document Templates", "file-plus", ctx);
    const auto directory = document_templates::userDirectory();
    addPreferenceRow(
        *templates,
        ctx,
        {
            .title = "User templates",
            .subtitle = directory.empty()
                ? "The XDG Templates folder is disabled."
                : "Add, rename or remove files in the Templates folder. They appear in Create New.",
            .control =
                outline("Open Templates Folder", ctx.openTemplatesDirectory, !directory.empty()),
            .scale = ctx.scale,
        }
    );
  }

} // namespace filemanager

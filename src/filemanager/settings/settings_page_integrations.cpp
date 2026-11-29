#include "filemanager/document_templates.h"
#include "filemanager/external_tools.h"
#include "filemanager/file_launch_controller.h"
#include "filemanager/settings/preference_rows.h"

namespace filemanager {

  void buildIntegrationsSettingsPage(Flex& parent, const SettingsPageContext& ctx) {
    namespace tools = external_tools;
    using Preference = tools::Preference;
    using Mode = Preference::Mode;
    auto* toolsCard = addPreferenceCard(parent, "Preferred Applications", "apps", ctx.scale, ctx.cards);
    const auto available = tools::discover({}, true);
    constexpr std::array titles{
        "Terminal emulator", "Disk usage analyser", "File comparison tool", "External archive manager"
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
                  [mutate = ctx.mutate, tool, choices = std::move(choices)](std::size_t index, std::string_view) {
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
          *toolsCard, ctx, titles[i], std::move(subtitle), {"files", tools::preferenceKeys[i]}, std::move(control)
      );
    }

    auto* archivesCard = addPreferenceCard(parent, "Archive Handling", "archive", ctx.scale, ctx.cards);
    togglePreference(
        *archivesCard, ctx, "Prefer external archive manager",
        "Browse supported archives in Files by default. Explicit browse and extraction actions remain available.",
        {"files", "prefer_external_archives"}, ctx.settings.preferExternalArchives(),
        &FileManagerSettings::setPreferExternalArchives
    );
    togglePreference(
        *archivesCard, ctx, "Avoid redundant extraction folders",
        "When extracting an archive into a new folder, avoid creating an extra wrapper folder if the "
        "archive already has a single top-level directory.",
        {"files", "avoid_redundant_extraction_folders"}, ctx.settings.avoidRedundantExtractionFolders(),
        &FileManagerSettings::setAvoidRedundantExtractionFolders
    );

    auto* associationsCard = addPreferenceCard(parent, "File Associations", "file-settings", ctx.scale, ctx.cards);
    preferenceRow(
        *associationsCard, ctx, "Default applications",
        "Manage system defaults and Files overrides for individual file types.", {"files", "file_associations"},
        ui::button({
            .text = "Manage Associations…",
            .fontSize = Style::fontSizeCaption * ctx.scale,
            .variant = ButtonVariant::Outline,
            .minHeight = Style::controlHeightSm * ctx.scale,
            .onClick = ctx.manageAssociations,
        })
    );

    const auto outline = [scale = ctx.scale](std::string label, std::function<void()> click, bool enabled = true) {
      return ui::button({
          .text = std::move(label),
          .fontSize = Style::fontSizeCaption * scale,
          .enabled = enabled,
          .variant = ButtonVariant::Outline,
          .minHeight = Style::controlHeightSm * scale,
          .onClick = std::move(click),
      });
    };
    auto* templates = addPreferenceCard(parent, "Document Templates", "file-plus", ctx.scale, ctx.cards);
    const auto directory = document_templates::userDirectory();
    addPreferenceRow(
        *templates, ctx,
        {
            .title = "User templates",
            .subtitle = directory.empty()
                ? "The XDG Templates folder is disabled."
                : "Add, rename or remove files in the Templates folder. They appear in Create New.",
            .control = outline("Open Templates Folder", ctx.openTemplatesDirectory, !directory.empty()),
            .scale = ctx.scale,
        }
    );

    auto* actions = addPreferenceCard(parent, "Custom Actions", "terminal-2", ctx.scale, ctx.cards);
    preferenceRow(
        *actions, ctx, "Selection commands", "Custom actions run with your normal user permissions.",
        {"files", "custom_actions"}, outline("Add Action…", [edit = ctx.editCustomAction] { edit(std::nullopt); })
    );
    for (const auto& action : ctx.settings.customActions()) {
      std::string description = action.enabled ? action.description : "Disabled";
      if (description.empty())
        description = action.command;
      addPreferenceRow(
          *actions, ctx,
          {
              .title = action.name,
              .subtitle = std::move(description),
              .control = ui::row(
                  {.align = FlexAlign::Center, .gap = Style::spaceXs * ctx.scale},
                  outline("Edit…", [edit = ctx.editCustomAction, id = action.id] { edit(id); }),
                  outline("Remove…", [remove = ctx.removeCustomAction, id = action.id] { remove(id); })
              ),
              .scale = ctx.scale,
          },
          0.F, true
      );
    }

    auto* menus = addPreferenceCard(parent, "Context Menus", "list", ctx.scale, ctx.cards);
    for (const auto& menu : context_menus::menuInfos) {
      preferenceRow(
          *menus, ctx, menu.label, {}, {"files", menu.key},
          outline("Edit Menu…", [edit = ctx.editContextMenu, menu = menu.menu] { edit(menu); })
      );
    }
  }

} // namespace filemanager

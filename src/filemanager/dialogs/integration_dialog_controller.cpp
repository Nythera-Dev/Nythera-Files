#include "filemanager/dialogs/integration_dialog_controller.h"

#include "core/deferred_call.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/integrations/application_associations.h"
#include "filemanager/integrations/file_launch_controller.h"
#include "filemanager/properties/property_operations.h"
#include "filemanager/ui/standard_toggle.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"
#include "ui/style.h"
#include "ui/typography.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <set>

namespace filemanager {

  namespace {
    namespace associations = application_associations;

    std::string folded(const std::string& text) {
      g_autofree char* result = g_utf8_casefold(text.c_str(), -1);
      return result ? result : text;
    }

    std::string appName(const associations::App& app) {
      return app ? FileLaunchController::applicationDisplayName(app.get()) : "None";
    }

    std::string overrideName(const std::string& id) {
      if (id.empty())
        return "None";
      const auto app = associations::installedApplication(id);
      return app ? appName(app) : id + " (unavailable)";
    }

    std::map<std::string, std::set<std::string>> extensionsByType() {
      std::map<std::string, std::set<std::string>> result;
      auto read = [&](const std::filesystem::path& data) {
        std::ifstream file(data / "mime/globs2");
        for (std::string line; std::getline(file, line);) {
          if (line.empty() || line.front() == '#')
            continue;
          const auto weightEnd = line.find(':');
          const auto typeEnd =
              weightEnd == std::string::npos ? weightEnd : line.find(':', weightEnd + 1);
          if (typeEnd == std::string::npos)
            continue;
          const auto pattern =
              line.substr(typeEnd + 1, line.find(':', typeEnd + 1) - (typeEnd + 1));
          if (pattern.starts_with("*.") && pattern.find_first_of("*?[", 2) == std::string::npos) {
            const auto mime = line.substr(weightEnd + 1, typeEnd - weightEnd - 1);
            g_autofree char* canonical = g_content_type_from_mime_type(mime.c_str());
            result[canonical ? canonical : mime].insert(pattern.substr(1));
          }
        }
      };
      read(g_get_user_data_dir());
      for (const auto* dir = g_get_system_data_dirs(); *dir; ++dir)
        read(*dir);
      return result;
    }

    std::unique_ptr<Label> bodyLabel(std::string text) {
      auto label = ui::label({.text = std::move(text)});
      applyTypography(*label, TypographyRole::Body);
      return label;
    }

    std::unique_ptr<Label> detail(std::string text) {
      return ui::label(
          {.text = std::move(text),
           .fontSize = typographyStyle(TypographyRole::SupportingText).fontSize,
           .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
           .maxLines = 2}
      );
    }

    constexpr std::size_t kResultsPerPage = 30;
  } // namespace

  struct IntegrationDialogController::AssociationView {
    struct Type {
      std::string description;
      std::string extensions;
      associations::App systemApp;
      std::string applicationNames;
    };
    std::map<std::string, Type> types;
    std::map<std::string, std::string> overrides;
    std::vector<associations::Choice> apps;
    Save save;
    std::string mime;
    std::string query;
    std::string message;
    std::size_t page = 0;
    std::size_t pageCount = 0;
    bool overridesOnly = false;
    bool refreshPending = false;
    Input* search = nullptr;
    StandardToggle* filter = nullptr;
    Button* back = nullptr;
    Button* previous = nullptr;
    Button* next = nullptr;
    Label* summary = nullptr;
    Label* status = nullptr;
    ScrollView* scroll = nullptr;
  };

  IntegrationDialogController::IntegrationDialogController(
      ModalDialogHost& host,
      FileManagerSettings& settings
  )
      : m_host(host), m_settings(settings) {}

  void IntegrationDialogController::editCustomTool(
      ToplevelSurface* parent,
      external_tools::Tool tool,
      Save save
  ) {
    if (m_host.isOpen())
      return;
    struct Fields {
      Input* command = nullptr;
      Label* error = nullptr;
    };
    const auto fields = std::make_shared<Fields>();
    const auto preference = m_settings.toolPreference(tool);
    const bool terminal = tool == external_tools::Tool::Terminal;
    m_host.showDialog(
        "Custom Application",
        terminal ? "Files starts the terminal in the selected directory."
                 : "Files appends the selected path or paths to the command.",
        {{"Cancel", 0, DialogChoiceStyle::Cancel}, {"Save", 1, DialogChoiceStyle::Primary}},
        {},
        parent,
        ModalDialogHost::CustomContent{
            .buildFields =
                [fields, preference](Flex& root, float) {
                  auto input = ui::input({
                      .value = preference.mode == external_tools::Preference::Mode::Custom
                          ? preference.value
                          : "",
                      .placeholder = "Executable and arguments",
                  });
                  fields->command = input.get();
                  root.addChild(std::move(input));
                  auto error = detail("");
                  fields->error = error.get();
                  root.addChild(std::move(error));
                },
            .initialFocus = [fields] { return fields->command->inputArea(); },
            .interceptResponse =
                [this, fields, tool, save = std::move(save)](int response) {
                  if (response != 1)
                    return false;
                  const auto command = fields->command->value();
                  g_auto(GStrv) argv = nullptr;
                  g_autoptr(GError) error = nullptr;
                  if (!g_shell_parse_argv(command.c_str(), nullptr, &argv, &error)
                      || !argv[0]
                      || !*argv[0]) {
                    fields->error->setText("Enter an executable and check the argument quoting.");
                  } else {
                    const auto executable = std::filesystem::path(argv[0]);
                    if (executable.has_parent_path() && !executable.is_absolute()) {
                      fields->error->setText(
                          "Enter an executable name on PATH or an absolute path."
                      );
                    } else if (save([tool, command](FileManagerSettings& settings) {
                                 return settings.setToolPreference(
                                     tool,
                                     {external_tools::Preference::Mode::Custom, command}
                                 );
                               })) {
                      return false;
                    } else {
                      fields->error->setText(m_settings.lastSaveError());
                    }
                  }
                  m_host.requestLayout();
                  return true;
                },
            .useMeasuredMinHeight = true,
            .preferredWidth = 540,
        }
    );
  }

  void IntegrationDialogController::manageAssociations(ToplevelSurface* parent, Save save) {
    if (m_host.isOpen())
      return;
    const auto view = std::make_shared<AssociationView>();
    m_associations = view;
    view->save = std::move(save);
    view->overrides = m_settings.fileAssociations();
    GList* registered = g_content_types_get_registered();
    for (auto* type = registered; type; type = type->next)
      view->types.try_emplace(static_cast<const char*>(type->data));
    g_list_free_full(registered, g_free);
    for (const auto& [mime, _] : view->overrides)
      view->types.try_emplace(mime);
    for (const auto& [mime, extensions] : extensionsByType()) {
      auto& type = view->types[mime];
      for (const auto& extension : extensions) {
        if (!type.extensions.empty())
          type.extensions += ", ";
        type.extensions += extension;
      }
    }
    const auto installed = associations::applicationChoices({});
    for (const auto& [app, _] : installed) {
      const auto names = folded(appName(app) + " " + g_app_info_get_id(app.get()));
      for (auto* mime = g_app_info_get_supported_types(app.get()); mime && *mime; ++mime)
        view->types[*mime].applicationNames += " " + names;
    }
    for (auto& [mime, type] : view->types) {
      g_autofree char* description = g_content_type_get_description(mime.c_str());
      type.description = description ? description : mime;
      type.systemApp = associations::systemDefault(mime);
    }

    const auto schedule = [this, view] { scheduleRefresh(view); };
    m_host.showDialog(
        "File Associations",
        {},
        {{"Close", 0}},
        {},
        parent,
        ModalDialogHost::CustomContent{
            .buildFields =
                [view, schedule](Flex& root, float) {
                  auto searchBar = ui::row({.align = FlexAlign::Center, .gap = Style::spaceSm});
                  searchBar->addChild(
                      ui::button({
                          .out = &view->back,
                          .text = "All File Types",
                          .onClick = [view, schedule] {
                            view->mime.clear();
                            view->apps.clear();
                            view->search->setValue("");
                            view->query.clear();
                            view->page = 0;
                            view->message.clear();
                            schedule();
                          },
                      })
                  );
                  searchBar->addChild(
                      ui::input({
                          .out = &view->search,
                          .placeholder = "Search file types, extensions or applications…",
                          .flexGrow = 1.F,
                          .onChange = [view, schedule](const std::string& value) {
                            view->query = folded(value);
                            view->page = 0;
                            schedule();
                          },
                      })
                  );
                  searchBar->addChild(makeStandardToggle({
                      .out = &view->filter,
                      .size = StandardToggleSize::Compact,
                      .label = "Files overrides only",
                      .onChange = [view, schedule](bool checked) {
                        view->overridesOnly = checked;
                        view->page = 0;
                        schedule();
                      },
                  }));
                  root.addChild(std::move(searchBar));

                  auto scroll = std::make_unique<ScrollView>();
                  scroll->setFlexGrow(1.F);
                  scroll->setViewportPaddingH(Style::spaceSm);
                  scroll->setViewportPaddingV(Style::spaceSm);
                  scroll->setRadius(Style::radiusMd);
                  scroll->setFill(colorSpecFromRole(ColorRole::Surface));
                  scroll->setBorder(
                      colorSpecFromRole(ColorRole::OutlineVariant),
                      Style::borderWidth
                  );
                  scroll->content()->setAlign(FlexAlign::Stretch);
                  scroll->content()->setGap(Style::spaceSm);
                  view->scroll = scroll.get();
                  root.addChild(std::move(scroll));

                  root.addChild(
                      ui::row(
                          {.align = FlexAlign::Center, .gap = Style::spaceSm},
                          ui::label(
                              {.out = &view->summary,
                               .fontSize = typographyStyle(TypographyRole::SupportingText).fontSize,
                               .flexGrow = 1.F}
                          ),
                          ui::button(
                              {.out = &view->previous,
                               .text = "Previous",
                               .onClick =
                                   [view, schedule] {
                                     if (view->page > 0)
                                       --view->page;
                                     schedule();
                                   }}
                          ),
                          ui::button(
                              {.out = &view->next, .text = "Next", .onClick = [view, schedule] {
                                 ++view->page;
                                 schedule();
                               }}
                          )
                      )
                  );
                  auto status = detail("");
                  view->status = status.get();
                  root.addChild(std::move(status));
                },
            .afterBuild = [this, view] { refreshAssociations(view); },
            .initialFocus = [view] { return view->search->inputArea(); },
            .fillContent = true,
            .usePreferredInitialHeight = true,
            .headerCloseButton = true,
            .preferredWidth = 820,
            .preferredHeight = 600,
            .minWidth = 670,
            .minHeight = 390,
            .sizeStateKey = "file-associations",
        }
    );
  }

  void IntegrationDialogController::scheduleRefresh(const std::shared_ptr<AssociationView>& view) {
    if (view->refreshPending)
      return;
    view->refreshPending = true;
    DeferredCall::callLater([this, weak = std::weak_ptr(view)] {
      const auto current = weak.lock();
      if (!current || m_host.closeQueued())
        return;
      current->refreshPending = false;
      if (!current->scroll)
        return;
      refreshAssociations(current);
      m_host.requestLayout();
    });
  }

  void IntegrationDialogController::onPreferencesChanged() {
    const auto view = m_associations.lock();
    if (view && m_settings.fileAssociations() != view->overrides)
      scheduleRefresh(view);
  }

  void
  IntegrationDialogController::refreshAssociations(const std::shared_ptr<AssociationView>& view) {
    view->overrides = m_settings.fileAssociations();
    for (const auto& [mime, _] : view->overrides) {
      if (!view->types.contains(mime))
        view->types.emplace(
            mime,
            AssociationView::Type{mime, {}, associations::systemDefault(mime), {}}
        );
    }
    const bool choosing = !view->mime.empty();
    view->back->setVisible(choosing);
    view->filter->setVisible(!choosing);
    view->search->setPlaceholder(
        choosing ? "Search applications…" : "Search file types, extensions or applications…"
    );
    view->status->setText(view->message);
    view->status->setVisible(!view->message.empty());
    auto& content = *view->scroll->content();
    if (!content.children().empty()) {
      if (m_host.focusedArea() != view->search->inputArea())
        m_host.setFocus(nullptr);
      while (!content.children().empty())
        content.removeChild(content.children().back().get());
    }
    view->scroll->setScrollOffset(0.F);

    const auto overrideFor = [&](const std::string& mime) {
      const auto id = view->overrides.find(mime);
      return id == view->overrides.end() ? std::string{} : id->second;
    };
    const auto schedule = [this, view] { scheduleRefresh(view); };
    const auto reset = [this, view, schedule](const std::string& mime) {
      const bool saved = view->save([mime](FileManagerSettings& settings) {
        return settings.setFileAssociation(mime, {});
      });
      view->message = saved ? "Files override cleared." : m_settings.lastSaveError();
      schedule();
    };

    std::size_t count = 0;
    const auto addPage = [&](const auto& matches, const auto& render) {
      count = matches.size();
      view->pageCount = std::max<std::size_t>(1, (count + kResultsPerPage - 1) / kResultsPerPage);
      view->page = std::min(view->page, view->pageCount - 1);
      const auto start = view->page * kResultsPerPage;
      for (auto i = start; i < std::min(count, start + kResultsPerPage); ++i)
        render(matches[i]);
    };
    if (choosing) {
      const auto mime = view->mime;
      const auto& type = view->types.at(mime);
      const auto id = overrideFor(mime);
      content.addChild(
          ui::row(
              {.align = FlexAlign::Center, .gap = Style::spaceSm},
              ui::column(
                  {.align = FlexAlign::Stretch, .flexGrow = 1.F},
                  bodyLabel(type.description + " (" + mime + ")"),
                  detail("System default: " + appName(type.systemApp)),
                  detail("Files override: " + overrideName(id))
              ),
              ui::button(
                  {.text = "Reset Files Override",
                   .enabled = !id.empty(),
                   .onClick = [reset, mime] { reset(mime); }}
              )
          )
      );
      std::vector<const associations::Choice*> matches;
      for (const auto& app : view->apps) {
        if (folded(appName(app.app) + " " + g_app_info_get_id(app.app.get())).contains(view->query))
          matches.push_back(&app);
      }
      addPage(matches, [&](const associations::Choice* choice) {
        const auto app = choice->app;
        const std::string desktopId = g_app_info_get_id(app.get());
        content.addChild(
            ui::row(
                {.align = FlexAlign::Center, .gap = Style::spaceSm},
                ui::column(
                    {.align = FlexAlign::Stretch, .flexGrow = 1.F},
                    bodyLabel(appName(app)),
                    detail(
                        choice->compatible ? "Compatible with this file type"
                                           : "Installed application"
                    )
                ),
                ui::button({
                    .text = "Use for Files",
                    .enabled = id != desktopId,
                    .onClick =
                        [this, view, schedule, mime, desktopId] {
                          const bool saved =
                              view->save([mime, desktopId](FileManagerSettings& settings) {
                                return settings.setFileAssociation(mime, desktopId);
                              });
                          view->message =
                              saved ? "Files override saved." : m_settings.lastSaveError();
                          schedule();
                        },
                }),
                ui::button({
                    .text = "Set System Default",
                    .enabled =
                        !type.systemApp || !g_app_info_equal(type.systemApp.get(), app.get()),
                    .onClick = [view, schedule, mime, app] {
                      g_autoptr(GError) error = nullptr;
                      if (savePropertyDefaultApplication(app.get(), mime, &error)) {
                        view->types.at(mime).systemApp = associations::systemDefault(mime);
                        view->message = "System default saved.";
                      } else {
                        view->message =
                            error ? error->message : "Could not save the system default.";
                      }
                      schedule();
                    },
                })
            )
        );
      });
    } else {
      using Row = std::map<std::string, AssociationView::Type>::value_type;
      std::vector<const Row*> matches;
      for (const auto& row : view->types) {
        const auto& [mime, type] = row;
        const auto id = overrideFor(mime);
        if (view->overridesOnly && id.empty())
          continue;
        if (!view->query.empty()
            && !folded(
                    mime
                    + " "
                    + type.description
                    + " "
                    + type.extensions
                    + " "
                    + appName(type.systemApp)
                    + " "
                    + overrideName(id)
            )
                    .contains(view->query)
            && !type.applicationNames.contains(view->query))
          continue;
        matches.push_back(&row);
      }
      addPage(matches, [&](const Row* row) {
        const auto& [mime, type] = *row;
        const auto id = overrideFor(mime);
        content.addChild(
            ui::row(
                {.align = FlexAlign::Center, .gap = Style::spaceSm},
                ui::column(
                    {.align = FlexAlign::Stretch, .flexGrow = 1.F},
                    bodyLabel(type.description),
                    detail(type.extensions.empty() ? mime : mime + "  ·  " + type.extensions),
                    detail(
                        "System default: "
                        + appName(type.systemApp)
                        + "    Files override: "
                        + overrideName(id)
                    )
                ),
                ui::button({
                    .text = "Edit…",
                    .onClick =
                        [view, schedule, mime = std::string(mime)] {
                          view->mime = mime;
                          view->apps = associations::applicationChoices(mime);
                          view->search->setValue("");
                          view->query.clear();
                          view->page = 0;
                          view->message.clear();
                          schedule();
                        },
                }),
                ui::button({
                    .text = "Reset Files Override",
                    .enabled = !id.empty(),
                    .onClick = [reset, mime = std::string(mime)] { reset(mime); },
                })
            )
        );
      });
    }
    if (count == 0)
      content.addChild(detail(choosing ? "No matching applications." : "No matching file types."));
    view->summary->setText(
        std::to_string(count)
        + (choosing ? " applications" : " file types")
        + "  ·  Page "
        + std::to_string(view->page + 1)
        + " of "
        + std::to_string(view->pageCount)
    );
    view->previous->setEnabled(view->page > 0);
    view->next->setEnabled(view->page + 1 < view->pageCount);
  }
} // namespace filemanager

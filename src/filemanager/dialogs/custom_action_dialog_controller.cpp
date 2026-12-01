#include "filemanager/dialogs/custom_action_dialog_controller.h"

#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/file_manager_settings.h"
#include "filemanager/standard_toggle.h"
#include "ui/builders.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"

#include <array>
#include <glib.h>

namespace filemanager {
  namespace {

    struct TextField {
      const char* label;
      const char* placeholder;
      std::string CustomAction::* member;
    };

    constexpr std::array textFields{
        TextField{"Name", "Action name", &CustomAction::name},
        TextField{"Description", "Optional description", &CustomAction::description},
        TextField{"Command", "program --option %F", &CustomAction::command},
        TextField{"Icon", "Optional icon theme name", &CustomAction::icon},
        TextField{"File MIME types", "Any type, or e.g. image/*, application/pdf", &CustomAction::mimeTypes},
        TextField{"Filename pattern", "e.g. *.pdf;*.odt", &CustomAction::pattern},
    };

    struct ToggleField {
      const char* label;
      bool CustomAction::* member;
    };

    constexpr std::array toggleFields{
        ToggleField{"Files", &CustomAction::files},
        ToggleField{"Folders", &CustomAction::directories},
        ToggleField{"Multiple selection", &CustomAction::multiple},
        ToggleField{"Context menu", &CustomAction::contextMenu},
        ToggleField{"Tools menu", &CustomAction::toolsMenu},
        ToggleField{"Enabled", &CustomAction::enabled},
    };

    struct Editor {
      std::array<Input*, textFields.size()> inputs{};
      std::array<StandardToggle*, toggleFields.size()> toggles{};
      Label* error = nullptr;
    };
  } // namespace

  CustomActionDialogController::CustomActionDialogController(ModalDialogHost& host, FileManagerSettings& settings)
      : m_host(host), m_settings(settings) {}

  void CustomActionDialogController::edit(
      ToplevelSurface* parent, std::optional<std::string> id, IntegrationDialogController::Save save
  ) {
    if (m_host.isOpen())
      return;
    const auto original = id ? m_settings.customAction(*id) : std::nullopt;
    if (id && !original)
      return;
    auto initial = original.value_or(CustomAction{});
    if (!original) {
      g_autofree char* uuid = g_uuid_string_random();
      initial.id = uuid;
    }
    const auto editor = std::make_shared<Editor>();
    m_host.showDialog(
        id ? "Edit Custom Action" : "New Custom Action",
        "Use %f or %F for paths and %u or %U for file URLs. Without a placeholder, Files appends the selection.",
        {{"Cancel", 0, DialogChoiceStyle::Cancel}, {"Save", 1, DialogChoiceStyle::Normal}}, {}, parent,
        ModalDialogHost::CustomContent{
            .buildFields =
                [editor, initial](Flex& root, float) {
                  for (std::size_t i = 0; i < textFields.size(); ++i) {
                    const auto& field = textFields[i];
                    root.addChild(
                        ui::row(
                            {.align = FlexAlign::Center, .gap = Style::spaceMd},
                            ui::label({.text = field.label, .width = 122.F}),
                            ui::input({
                                .out = &editor->inputs[i],
                                .value = initial.*field.member,
                                .placeholder = field.placeholder,
                                .flexGrow = 1.F,
                            })
                        )
                    );
                  }
                  for (std::size_t first = 0; first < toggleFields.size(); first += 3) {
                    auto row = ui::row({.align = FlexAlign::Center, .gap = Style::spaceMd});
                    for (std::size_t i = first; i < first + 3; ++i) {
                      const auto& field = toggleFields[i];
                      row->addChild(
                          ui::row(
                              {.align = FlexAlign::Center, .gap = Style::spaceXs},
                              makeStandardToggle(
                                  {.out = &editor->toggles[i],
                                   .checked = initial.*field.member,
                                   .size = StandardToggleSize::Compact}
                              ),
                              ui::label({.text = field.label, .fontSize = Style::fontSizeCaption})
                          )
                      );
                    }
                    root.addChild(std::move(row));
                  }
                  root.addChild(ui::label({.out = &editor->error, .maxLines = 3}));
                },
            .initialFocus = [editor] { return editor->inputs.front()->inputArea(); },
            .interceptResponse =
                [this, editor, initial, original, save = std::move(save)](int response) {
                  if (response != 1)
                    return false;
                  auto action = initial;
                  for (std::size_t i = 0; i < textFields.size(); ++i)
                    action.*textFields[i].member = editor->inputs[i]->value();
                  if (action.pattern.empty())
                    action.pattern = "*";
                  for (std::size_t i = 0; i < toggleFields.size(); ++i)
                    action.*toggleFields[i].member = editor->toggles[i]->checked();
                  if (auto error = custom_actions::validationError(action); !error.empty())
                    editor->error->setText(std::move(error));
                  else if (m_settings.customAction(action.id) != original)
                    editor->error->setText(
                        "This action changed while you were editing. Reopen it to edit the current version."
                    );
                  else if (save([action](FileManagerSettings& settings) { return settings.setCustomAction(action); }))
                    return false;
                  else
                    editor->error->setText(m_settings.lastSaveError());
                  m_host.requestLayout();
                  return true;
                },
            .useMeasuredMinHeight = true,
            .preferredWidth = 620,
        }
    );
  }

  void CustomActionDialogController::remove(
      ToplevelSurface* parent, std::string id, IntegrationDialogController::Save save
  ) {
    if (m_host.isOpen())
      return;
    if (const auto action = m_settings.customAction(id)) {
      m_host.showDialog(
          "Remove Custom Action?", "Remove “" + action->name + "” from Files?",
          {{"Cancel", 0, DialogChoiceStyle::Cancel}, {"Remove", 1, DialogChoiceStyle::Destructive}},
          [id = std::move(id), save = std::move(save)](int response) {
            if (response == 1)
              save([id](FileManagerSettings& settings) { return settings.removeCustomAction(id); });
          },
          parent
      );
    }
  }
} // namespace filemanager

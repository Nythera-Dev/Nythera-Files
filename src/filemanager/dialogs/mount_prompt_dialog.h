#pragma once

#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/places/mount_prompt_helper.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace filemanager {

  enum class MountPromptSource : std::uint8_t { Places, Network };

  [[nodiscard]] inline std::vector<DialogChoice>
  mountDialogChoices(std::vector<std::pair<std::string, int>> choices, MountPromptSource source) {
    std::vector<DialogChoice> actions;
    actions.reserve(choices.size());
    // GMountOperation supplies labels and indices without roles. Only Places infers destructive
    // actions.
    for (auto& [label, result] : choices) {
      const bool destructive = source == MountPromptSource::Places
          && result != 0
          && (label.contains("Delete")
              || label == "Quit"
              || label == "Empty Wastebin"
              || label.starts_with("Replace"));
      const auto style = destructive ? DialogChoiceStyle::Destructive
          : label == "Cancel"        ? DialogChoiceStyle::Cancel
                                     : DialogChoiceStyle::Normal;
      actions.push_back({std::move(label), result, style});
    }
    return actions;
  }

  [[nodiscard]] inline MountPromptCallbacks
  makeMountPrompts(ModalDialogHost& host, MountPromptSource source) {
    return {
        .onTextPrompt =
            [&host](
                std::string title,
                std::string message,
                bool password,
                std::function<void(std::optional<std::string>)> response
            ) {
              host.textPrompt(std::move(title), std::move(message), password, std::move(response));
            },
        .onShowDialog =
            [&host, source](
                std::string title,
                std::string message,
                std::vector<std::pair<std::string, int>> choices,
                std::function<void(int)> response
            ) {
              host.showDialog(
                  std::move(title),
                  std::move(message),
                  mountDialogChoices(std::move(choices), source),
                  std::move(response)
              );
            },
    };
  }

} // namespace filemanager

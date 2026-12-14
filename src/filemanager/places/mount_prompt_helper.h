#pragma once

#include <functional>
#include <gio/gio.h>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace filemanager {

  struct MountPromptCallbacks {
    std::function<void(
        std::string title,
        std::string message,
        bool password,
        std::function<void(std::optional<std::string>)>
    )>
        onTextPrompt;
    std::function<void(
        std::string title,
        std::string message,
        std::vector<std::pair<std::string, int>> choices,
        std::function<void(int)> response
    )>
        onShowDialog;
  };

  // Creates a GMountOperation wired to native Files password/question prompts.
  // Busy-device requests never offer to force removal or terminate processes.
  [[nodiscard]] std::shared_ptr<GMountOperation>
  createMountPromptOperation(MountPromptCallbacks callbacks);

} // namespace filemanager

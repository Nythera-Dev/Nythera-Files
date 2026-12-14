#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace filemanager {

  struct CustomAction {
    std::string id;
    std::string name;
    std::string description;
    std::string command;
    std::string icon;
    std::string mimeTypes;
    std::string pattern = "*";
    bool files = true;
    bool directories = false;
    bool multiple = false;
    bool contextMenu = true;
    bool toolsMenu = false;
    bool enabled = true;

    bool operator==(const CustomAction&) const = default;
  };

  namespace custom_actions {
    enum class Placement { Context, Tools, Shortcut };

    // Argument substitution occurs only after command parsing, and never invokes a shell.
    std::string validationError(const CustomAction& action);
    std::optional<std::vector<std::string>>
    arguments(const CustomAction& action, std::span<const std::string> paths);
    bool
    eligible(const CustomAction& action, Placement placement, std::span<const std::string> paths);
    // An empty result means the command was started, not that it completed.
    std::string execute(
        const CustomAction& action,
        Placement placement,
        std::span<const std::string> paths,
        const std::filesystem::path& workingDirectory
    );
  } // namespace custom_actions

} // namespace filemanager

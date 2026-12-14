#include "filemanager/integrations/custom_actions.h"

#include <algorithm>
#include <fnmatch.h>
#include <gio/gio.h>
#include <sys/prctl.h>
#include <unistd.h>

namespace filemanager::custom_actions {
  namespace {
    namespace fs = std::filesystem;

    std::optional<std::vector<std::string>> parse(const std::string& command) {
      g_auto(GStrv) argv = nullptr;
      if (command.contains('\0')
          || !g_shell_parse_argv(command.c_str(), nullptr, &argv, nullptr)
          || !argv[0]
          || !*argv[0])
        return std::nullopt;
      const fs::path program(argv[0]);
      if ((program.has_parent_path() && !program.is_absolute())
          || program == "."
          || program == "..")
        return std::nullopt;
      return std::vector<std::string>(argv, argv + g_strv_length(argv));
    }

    bool placeholder(std::string_view arg) {
      return arg == "%f" || arg == "%F" || arg == "%u" || arg == "%U";
    }

    bool mimeMatches(const std::string& filters, const std::string& name) {
      if (filters.empty())
        return true;
      g_autofree char* type = g_content_type_guess(name.c_str(), nullptr, 0, nullptr);
      g_autofree char* mime = type ? g_content_type_get_mime_type(type) : nullptr;
      const std::string_view actual = mime ? mime : "application/octet-stream";
      g_auto(GStrv) entries = g_strsplit_set(filters.c_str(), ",; \t", -1);
      for (auto* entry = entries; *entry; ++entry) {
        const std::string_view filter(*entry);
        if (filter == actual
            || filter == "*/*"
            || (filter.ends_with("/*") && actual.starts_with(filter.substr(0, filter.size() - 1))))
          return true;
      }
      return false;
    }
    bool nameMatches(const std::string& patterns, const std::string& name) {
      if (patterns.empty())
        return true;
      g_auto(GStrv) entries = g_strsplit(patterns.c_str(), ";", -1);
      for (auto* entry = entries; *entry; ++entry) {
        if (**entry && fnmatch(*entry, name.c_str(), 0) == 0)
          return true;
      }
      return false;
    }

    std::string commandError(
        const CustomAction& action,
        const std::optional<std::vector<std::string>>& parsed
    ) {
      if (action.name.find_first_not_of(" \t\r\n") == std::string::npos)
        return "Enter an action name.";
      if (!action.files && !action.directories)
        return "Allow files, folders or both.";
      if (!parsed)
        return "Enter an executable name or absolute path and check argument quoting.";
      for (std::size_t i = 0; i < parsed->size(); ++i) {
        const auto& arg = (*parsed)[i];
        if (i != 0 && placeholder(arg))
          continue;
        for (std::size_t pos = 0; (pos = arg.find('%', pos)) != std::string::npos; pos += 2) {
          if (pos + 1 == arg.size() || arg[pos + 1] != '%')
            return "Use %f, %F, %u or %U as a separate argument, or %% for a literal percent sign.";
        }
      }
      if (action.multiple && std::ranges::any_of(*parsed, [](const auto& arg) {
            return arg == "%f" || arg == "%u";
          }))
        return "Use %F or %U for multiple selections.";
      return {};
    }

    bool matchesSelection(
        const CustomAction& action,
        Placement placement,
        std::span<const std::string> paths
    ) {
      if (!action.enabled
          || (placement == Placement::Context && !action.contextMenu)
          || (placement == Placement::Tools && !action.toolsMenu)
          || paths.empty()
          || (paths.size() > 1 && !action.multiple))
        return false;
      return std::ranges::all_of(paths, [&](const auto& rawPath) {
        const fs::path path(rawPath);
        if (rawPath.find('\0') != std::string::npos || !path.is_absolute())
          return false;
        const auto name = path.filename().string();
        if (!nameMatches(action.pattern, name))
          return false;
        std::error_code error;
        const auto type = fs::status(path, error);
        if (error)
          return false;
        return fs::is_directory(type)
            ? action.directories
            : action.files && fs::is_regular_file(type) && mimeMatches(action.mimeTypes, name);
      });
    }
  } // namespace

  std::string validationError(const CustomAction& action) {
    return commandError(action, parse(action.command));
  }

  std::optional<std::vector<std::string>>
  arguments(const CustomAction& action, std::span<const std::string> paths) {
    auto parsed = parse(action.command);
    if (paths.empty()
        || (paths.size() > 1 && !action.multiple)
        || !commandError(action, parsed).empty())
      return std::nullopt;
    std::vector<std::string> expanded;
    bool substituted = false;
    for (auto& arg : *parsed) {
      if (!placeholder(arg)) {
        for (std::size_t pos = 0; (pos = arg.find("%%", pos)) != std::string::npos; ++pos)
          arg.erase(pos, 1);
        expanded.push_back(std::move(arg));
        continue;
      }
      substituted = true;
      const auto count = arg == "%F" || arg == "%U" ? paths.size() : 1;
      for (const auto& path : paths.first(count)) {
        if (arg == "%u" || arg == "%U") {
          g_autofree char* uri = g_filename_to_uri(path.c_str(), nullptr, nullptr);
          if (!uri)
            return std::nullopt;
          expanded.emplace_back(uri);
        } else {
          expanded.push_back(path);
        }
      }
    }
    if (!substituted)
      expanded.insert(expanded.end(), paths.begin(), paths.end());
    return expanded;
  }

  bool
  eligible(const CustomAction& action, Placement placement, std::span<const std::string> paths) {
    return matchesSelection(action, placement, paths) && arguments(action, paths).has_value();
  }

  std::string execute(
      const CustomAction& action,
      Placement placement,
      std::span<const std::string> paths,
      const fs::path& workingDirectory
  ) {
    if (getuid() == 0 || geteuid() != getuid() || getegid() != getgid())
      return "Custom actions require an unprivileged Files process.";
    if (!workingDirectory.is_absolute() || !matchesSelection(action, placement, paths))
      return "This custom action is no longer available for the selection.";
    auto command = arguments(action, paths);
    if (!command)
      return "This custom action has invalid arguments.";
    // Resolve PATH before setting the child's working directory. Reject relative
    // PATH results so the viewed directory cannot supply an executable.
    g_autofree char* executable = g_find_program_in_path(command->front().c_str());
    if (!executable || !fs::path(executable).is_absolute())
      return "The custom action executable could not be found.";
    command->front() = executable;
    std::vector<char*> argv;
    for (auto& arg : *command)
      argv.push_back(arg.data());
    argv.push_back(nullptr);
    g_autoptr(GError) error = nullptr;
    if (!g_spawn_async(
            workingDirectory.c_str(),
            argv.data(),
            nullptr,
            G_SPAWN_DEFAULT,
            [](gpointer) {
              if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0)
                _exit(126);
            },
            nullptr,
            nullptr,
            &error
        ))
      return error ? error->message : "Could not start the custom action.";
    return {};
  }
} // namespace filemanager::custom_actions

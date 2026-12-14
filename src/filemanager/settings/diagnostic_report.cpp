#include "filemanager/settings/diagnostic_report.h"

#include "config/atomic_file.h"
#include "filemanager/settings/optional_dependencies.h"
#include "files-diagnostic-version.h"
#include "util/string_utils.h"

#include <format>
#include <glib.h>
#include <memory>
#include <string_view>
#include <sys/utsname.h>

namespace filemanager {
  namespace {

    std::string_view compositorName() {
      // Report recognised names only. Socket paths and custom session names may contain personal
      // information.
      constexpr std::pair<const char*, std::string_view> compositorVariables[]{
          {"UMBRIEL_SOCKET", "Umbriel"},
          {"HYPRLAND_INSTANCE_SIGNATURE", "Hyprland"},
          {"SWAYSOCK", "Sway"},
          {"NIRI_SOCKET", "Niri"},
          {"LABWC_PID", "labwc"},
          {"MANGO_INSTANCE_SIGNATURE", "Mango"},
      };
      for (const auto& [variable, name] : compositorVariables)
        if (const auto* value = g_getenv(variable); value && *value)
          return name;

      constexpr std::pair<std::string_view, std::string_view> sessionNames[]{
          {"umbriel", "Umbriel"},
          {"hyprland", "Hyprland"},
          {"sway", "Sway"},
          {"niri", "Niri"},
          {"labwc", "labwc"},
          {"mango", "Mango"},
          {"dwl", "dwl"},
          {"weston", "Weston"},
          {"kde", "KWin"},
          {"plasma", "KWin"},
          {"gnome", "Mutter"},
          {"cosmic", "COSMIC"},
      };
      for (const char* variable : {"XDG_CURRENT_DESKTOP", "XDG_SESSION_DESKTOP", "DESKTOP_SESSION"})
        if (const auto* value = g_getenv(variable))
          for (const auto& [session, name] : sessionNames)
            if (StringUtils::containsInsensitive(value, session))
              return name;
      return "Unknown";
    }

  } // namespace

  bool exportDiagnosticReport(const std::filesystem::path& path) {
    const std::unique_ptr<char, decltype(&g_free)> distribution(
        g_get_os_info(G_OS_INFO_KEY_PRETTY_NAME),
        g_free
    );
    struct utsname system{};
    const char* kernel = uname(&system) == 0 ? system.release : "Unknown";
    auto report = std::format(
        "Nythera Files diagnostic report\n"
        "Nythera Files version: {}\nNytheraLib version: {}\n"
        "Linux distribution: {}\nKernel version: {}\nCompositor: {}\n\n"
        "Optional dependencies\n",
        NYTHERA_VERSION,
        NYTHERA_LIB_VERSION,
        distribution ? distribution.get() : "Unknown",
        kernel,
        compositorName()
    );

    constexpr std::array<std::string_view, static_cast<std::size_t>(OptionalDependency::Count)>
        names{
            "7-Zip",
            "ffmpegthumbnailer",
            "fzf",
            "ripgrep",
            "ripgrep-all",
            "Pandoc",
            "nmap",
            "avahi",
    };
    const auto dependencies = findOptionalDependencies();
    for (std::size_t i = 0; i < names.size(); ++i)
      report += std::format("{}: {}\n", names[i], dependencies[i] ? "Available" : "Unavailable");
    using std::filesystem::perms;
    return writeTextFileAtomic(path, report, perms::owner_read | perms::owner_write);
  }

} // namespace filemanager

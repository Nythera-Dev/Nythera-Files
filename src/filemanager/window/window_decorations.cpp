#include "filemanager/window/window_decorations.h"

#include "util/string_utils.h"

#include <array>
#include <glib.h>
#include <string_view>

namespace filemanager {
  namespace {

    std::string readEnv(const char* name) {
      const char* value = g_getenv(name);
      return value != nullptr ? std::string(value) : std::string{};
    }

  } // namespace

  DesktopEnvironmentInfo currentDesktopEnvironmentInfo() {
    return {
        .umbrielSocket = readEnv("UMBRIEL_SOCKET"),
        .hyprlandSignature = readEnv("HYPRLAND_INSTANCE_SIGNATURE"),
        .niriSocket = readEnv("NIRI_SOCKET"),
        .swaySocket = readEnv("SWAYSOCK"),
        .mangoSignature = readEnv("MANGO_INSTANCE_SIGNATURE"),
        .xdgCurrentDesktop = readEnv("XDG_CURRENT_DESKTOP"),
        .xdgSessionDesktop = readEnv("XDG_SESSION_DESKTOP"),
        .desktopSession = readEnv("DESKTOP_SESSION"),
    };
  }

  DesktopDecorationPolicy detectDesktopDecorationPolicy(const DesktopEnvironmentInfo& env) {
    if (!env.umbrielSocket.empty()
        || !env.hyprlandSignature.empty()
        || !env.niriSocket.empty()
        || !env.swaySocket.empty()
        || !env.mangoSignature.empty()) {
      return DesktopDecorationPolicy::Frameless;
    }

    constexpr std::array<std::string_view, 9> kTilingTokens{
        "umbriel",
        "hyprland",
        "niri",
        "sway",
        "river",
        "dwl",
        "mango",
        "i3",
        "bspwm",
    };
    constexpr std::array<std::string_view, 2> kKdeTokens{"kde", "plasma"};

    const std::array<std::string_view, 3> sessionVars{
        env.xdgCurrentDesktop,
        env.xdgSessionDesktop,
        env.desktopSession,
    };

    for (const std::string_view value : sessionVars) {
      if (value.empty())
        continue;
      for (const std::string_view token : kTilingTokens) {
        if (StringUtils::containsInsensitive(value, token))
          return DesktopDecorationPolicy::Frameless;
      }
      for (const std::string_view token : kKdeTokens) {
        if (StringUtils::containsInsensitive(value, token))
          return DesktopDecorationPolicy::PreferServerSide;
      }
      if (StringUtils::containsInsensitive(value, "gnome"))
        return DesktopDecorationPolicy::PreferClientSide;
    }

    return DesktopDecorationPolicy::Frameless;
  }

  ResolvedWindowDecorations resolveWindowDecorations(
      WindowDecorationsMode mode,
      DesktopDecorationPolicy desktopPolicy,
      ToplevelDecorationMode negotiatedMode
  ) {
    const bool serverProvided = negotiatedMode == ToplevelDecorationMode::ServerSide;
    switch (mode) {
    case WindowDecorationsMode::Off:
      return {
          .requestedPreference = ToplevelDecorationPreference::ClientSide,
          .showClientDecorationStrip = false,
      };
    case WindowDecorationsMode::On:
      return {
          .requestedPreference = ToplevelDecorationPreference::ServerSide,
          .showClientDecorationStrip = !serverProvided,
      };
    case WindowDecorationsMode::Auto:
      switch (desktopPolicy) {
      case DesktopDecorationPolicy::PreferServerSide:
        return {
            .requestedPreference = ToplevelDecorationPreference::ServerSide,
            .showClientDecorationStrip = !serverProvided,
        };
      case DesktopDecorationPolicy::PreferClientSide:
        return {
            .requestedPreference = ToplevelDecorationPreference::ClientSide,
            .showClientDecorationStrip = !serverProvided,
        };
      case DesktopDecorationPolicy::Frameless:
        return {
            .requestedPreference = ToplevelDecorationPreference::ClientSide,
            .showClientDecorationStrip = false,
        };
      }
    }
    return {
        .requestedPreference = ToplevelDecorationPreference::ClientSide,
        .showClientDecorationStrip = false,
    };
  }

} // namespace filemanager

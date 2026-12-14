#pragma once

#include "filemanager/config/file_manager_settings.h"
#include "wayland/toplevel_surface.h"

#include <cstdint>
#include <string>

namespace filemanager {

  struct DesktopEnvironmentInfo {
    std::string umbrielSocket;
    std::string hyprlandSignature;
    std::string niriSocket;
    std::string swaySocket;
    std::string mangoSignature;
    std::string xdgCurrentDesktop;
    std::string xdgSessionDesktop;
    std::string desktopSession;
  };

  enum class DesktopDecorationPolicy : std::uint8_t {
    PreferServerSide,
    PreferClientSide,
    Frameless,
  };

  struct ResolvedWindowDecorations {
    ToplevelDecorationPreference requestedPreference = ToplevelDecorationPreference::ClientSide;
    bool showClientDecorationStrip = false;
  };

  [[nodiscard]] DesktopEnvironmentInfo currentDesktopEnvironmentInfo();
  [[nodiscard]] DesktopDecorationPolicy
  detectDesktopDecorationPolicy(const DesktopEnvironmentInfo& env);
  [[nodiscard]] ResolvedWindowDecorations resolveWindowDecorations(
      WindowDecorationsMode mode,
      DesktopDecorationPolicy desktopPolicy,
      ToplevelDecorationMode negotiatedMode
  );

} // namespace filemanager

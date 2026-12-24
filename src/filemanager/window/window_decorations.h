#pragma once

#include "filemanager/config/file_manager_settings.h"
#include "ui/window/window_decorations.h"

namespace filemanager {

  using ui::currentDesktopEnvironmentInfo;
  using ui::DesktopDecorationPolicy;
  using ui::DesktopEnvironmentInfo;
  using ui::detectDesktopDecorationPolicy;
  using ui::ResolvedWindowDecorations;

  [[nodiscard]] inline ui::WindowDecorationsMode
  toSharedWindowDecorationsMode(WindowDecorationsMode mode) noexcept {
    switch (mode) {
    case WindowDecorationsMode::On:
      return ui::WindowDecorationsMode::On;
    case WindowDecorationsMode::Off:
      return ui::WindowDecorationsMode::Off;
    case WindowDecorationsMode::Auto:
      return ui::WindowDecorationsMode::Auto;
    }
    return ui::WindowDecorationsMode::Auto;
  }

  [[nodiscard]] inline ResolvedWindowDecorations resolveWindowDecorations(
      WindowDecorationsMode mode,
      DesktopDecorationPolicy desktopPolicy,
      ToplevelDecorationMode negotiatedMode
  ) {
    return ui::resolveWindowDecorations(
        toSharedWindowDecorationsMode(mode),
        desktopPolicy,
        negotiatedMode
    );
  }

} // namespace filemanager

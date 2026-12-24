#pragma once

#include "render/scene/input_area.h"
#include "ui/window/window_chrome.h"

#include <cstdint>
#include <functional>
#include <memory>

namespace filemanager {

  inline std::unique_ptr<InputArea> makeWindowMoveArea(
      InputDispatcher& dispatcher,
      ToplevelSurface& surface,
      const WaylandConnection& wayland,
      std::uint32_t cursor = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRAB,
      std::function<void()> onDoubleClick = {}
  ) {
    return ui::makeWindowMoveArea(dispatcher, surface, wayland, std::move(onDoubleClick), cursor);
  }

  inline std::unique_ptr<InputArea> makeWindowMoveArea(
      InputDispatcher& dispatcher,
      const std::unique_ptr<ToplevelSurface>& surface,
      const WaylandConnection& wayland,
      std::uint32_t cursor = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRAB,
      std::function<void()> onDoubleClick = {}
  ) {
    return ui::makeWindowMoveArea(dispatcher, surface, wayland, std::move(onDoubleClick), cursor);
  }

} // namespace filemanager

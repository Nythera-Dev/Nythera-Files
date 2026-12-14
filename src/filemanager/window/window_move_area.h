#pragma once

#include "cursor-shape-v1-client-protocol.h"
#include "render/scene/input_area.h"
#include "render/scene/input_dispatcher.h"
#include "wayland/toplevel_surface.h"
#include "wayland/wayland_connection.h"

#include <cstdint>
#include <linux/input-event-codes.h>
#include <memory>

namespace filemanager {

  inline std::unique_ptr<InputArea> makeWindowMoveArea(
      InputDispatcher& dispatcher,
      ToplevelSurface& surface,
      const WaylandConnection& wayland,
      std::uint32_t cursor = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRAB
  ) {
    auto area = std::make_unique<InputArea>();
    area->setParticipatesInLayout(false);
    area->setAcceptedButtons(InputArea::buttonMask(BTN_LEFT));
    area->setCursorShape(cursor);
    area->setOnPress([&dispatcher, &surface, &wayland](const InputArea::PointerData& event) {
      if (event.pressed && event.serial && wayland.seat()) {
        dispatcher.cancelPointerCapture();
        surface.beginMove(event.serial);
      }
    });
    return area;
  }

  inline std::unique_ptr<InputArea> makeWindowMoveArea(
      InputDispatcher& dispatcher,
      const std::unique_ptr<ToplevelSurface>& surface,
      const WaylandConnection& wayland,
      std::uint32_t cursor = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_GRAB
  ) {
    auto area = std::make_unique<InputArea>();
    area->setParticipatesInLayout(false);
    area->setAcceptedButtons(InputArea::buttonMask(BTN_LEFT));
    area->setCursorShape(cursor);
    area->setOnPress([&dispatcher, &surface, &wayland](const InputArea::PointerData& event) {
      if (event.pressed && event.serial && surface && wayland.seat()) {
        dispatcher.cancelPointerCapture();
        surface->beginMove(event.serial);
      }
    });
    return area;
  }

} // namespace filemanager

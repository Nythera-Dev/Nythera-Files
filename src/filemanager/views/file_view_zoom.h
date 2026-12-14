#pragma once

#include <algorithm>
#include <cmath>

namespace filemanager::view_zoom {
  inline constexpr float kMinScale = 0.8F;
  inline constexpr float kDefaultScale = 1.0F;
  inline constexpr float kMaxScale = 3.0F;
  inline constexpr float kStep = 0.1F;

  inline float clamp(float scale) {
    if (!std::isfinite(scale))
      return kDefaultScale;
    for (float stop : {kMinScale, kDefaultScale, kMaxScale})
      if (std::abs(scale - stop) < 0.0001F)
        return stop;
    return std::clamp(scale, kMinScale, kMaxScale);
  }

  struct Metrics {
    float listIcon;
    float listRowHeight;
    float gridIcon;
    float gridCellWidth;
    float gridCellHeight;

    [[nodiscard]] float gridHeight(bool search) const {
      return gridCellHeight + (search ? 18.0F : 0.0F);
    }
  };

  inline Metrics metrics(float scale) {
    scale = clamp(scale);
    const float listIcon =
        std::round(scale < 1.0F ? 22.0F + (scale - 1.0F) * 30.0F : 22.0F + (scale - 1.0F) * 42.5F);
    const float gridIcon = std::round(48.0F * scale);
    // The tile uses the icon size for its preview height as well. Reserve
    // room for filenames at smaller sizes and let artwork drive larger cells.
    const float gridLabelWidth = 88.0F + std::round(gridIcon * 0.5F);
    return {
        .listIcon = listIcon,
        .listRowHeight = std::max(32.0F, listIcon + 10.0F),
        .gridIcon = gridIcon,
        .gridCellWidth = std::max(gridIcon + 32.0F, gridLabelWidth),
        .gridCellHeight = gridIcon + 52.0F,
    };
  }
} // namespace filemanager::view_zoom

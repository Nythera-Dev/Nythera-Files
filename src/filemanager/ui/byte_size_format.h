#pragma once

#include "core/files/file_display_format.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace filemanager {

  using nythera::files::compactByteSize;
  using nythera::files::formatAdaptiveByteSize;
  using nythera::files::formatCompactByteSize;
  using nythera::files::formatFixedByteSize;
  using nythera::files::scaleByteSize;
  using nythera::files::ScaledByteSize;

  [[nodiscard]] inline ScaledByteSize
  scaleBinaryByteSize(std::uint64_t bytes, std::size_t maxUnitIndex = 6) noexcept {
    return nythera::files::scaleByteSize(
        bytes,
        nythera::files::SizeUnitFormat::Binary,
        maxUnitIndex
    );
  }

  [[nodiscard]] inline ScaledByteSize compactBinaryByteSize(std::uint64_t bytes) noexcept {
    return nythera::files::compactByteSize(bytes, nythera::files::SizeUnitFormat::Binary);
  }

  [[nodiscard]] inline std::string formatCompactBinaryByteSize(std::uint64_t bytes) {
    return nythera::files::formatCompactByteSize(bytes, nythera::files::SizeUnitFormat::Binary);
  }

  [[nodiscard]] inline std::string formatFixedBinaryByteSize(std::uint64_t bytes) {
    return nythera::files::formatFixedByteSize(bytes, nythera::files::SizeUnitFormat::Binary, 4);
  }

  [[nodiscard]] inline std::string formatAdaptiveBinaryByteSize(std::uint64_t bytes) {
    return nythera::files::formatAdaptiveByteSize(bytes, nythera::files::SizeUnitFormat::Binary, 5);
  }

} // namespace filemanager

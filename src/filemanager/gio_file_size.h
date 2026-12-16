#pragma once

#include <cstdint>
#include <gio/gio.h>
#include <optional>

namespace filemanager {

  [[nodiscard]] inline std::optional<std::uint64_t> gioFileSize(GFileInfo* info) {
    if (!g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_SIZE))
      return std::nullopt;
    const auto size = g_file_info_get_size(info);
    if (size < 0)
      return std::nullopt;
    return static_cast<std::uint64_t>(size);
  }

} // namespace filemanager

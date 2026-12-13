#pragma once

#include <cstdint>
#include <filesystem>

namespace filemanager {

  enum class RecentRetention : std::uint8_t { Days7, Days30, Days90, Indefinite };

  struct RecentActivityItem {
    std::filesystem::path path;
    std::int64_t timestampSec = 0;
    bool isDirectory = false;
  };

} // namespace filemanager

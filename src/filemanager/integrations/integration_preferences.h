#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace filemanager::external_tools {

  enum class Tool : std::uint8_t { Terminal, DiskUsage, Compare, Archive };
  inline constexpr std::array preferenceKeys{
      "preferred_terminal",
      "preferred_disk_usage",
      "preferred_file_comparison",
      "preferred_archive_manager",
  };

  struct Preference {
    enum class Mode : std::uint8_t { Automatic, Application, Custom };
    Mode mode = Mode::Automatic;
    std::string value;

    bool operator==(const Preference&) const = default;
  };

} // namespace filemanager::external_tools

#pragma once

#include "core/files/file_display_format.h"
#include "filemanager/views/view_columns.h"

#include <cmath>
#include <format>
#include <glib.h>
#include <limits>

namespace filemanager {
  using MetadataValues = nythera::metadata::Values;
  using MetadataRole = nythera::metadata::Role;
  using MetadataValue = nythera::metadata::Value;

  [[nodiscard]] std::shared_ptr<nythera::metadata::Service> applicationMetadata(int budgetMiB);
  [[nodiscard]] bool metadataRoleApplies(const FileEntry& entry, MetadataRole role);

  inline std::vector<MetadataRole> propertyMetadataRoles(const FileEntry& entry) {
    std::vector<MetadataRole> roles;
    for (auto column : kViewColumns) {
      if (const auto role = metadataRole(column); role && metadataRoleApplies(entry, *role))
        roles.push_back(*role);
    }
    return roles;
  }

  inline bool columnNeedsExtraction(MetadataRole role) {
    return role != MetadataRole::MimeType
        && role != MetadataRole::Path
        && role != MetadataRole::Extension
        && role != MetadataRole::Folder;
  }

  inline MetadataValue
  columnMetadataValue(const FileEntry& entry, MetadataRole role, const MetadataValues* values) {
    switch (role) {
    case MetadataRole::MimeType:
      return entry.type;
    case MetadataRole::Path:
      return entry.absPath.string();
    case MetadataRole::Folder:
      return entry.absPath.parent_path().filename().string();
    case MetadataRole::Extension: {
      auto extension = entry.isDir ? std::string{} : entry.absPath.extension().string();
      return extension.size() > 1 ? extension.substr(1) : std::string{};
    }
    default:
      if (values) {
        if (const auto it = values->find(role); it != values->end())
          return it->second;
      }
      return std::string{};
    }
  }

  inline std::string formatColumnMetadata(
      const MetadataValue& value,
      MetadataRole role,
      const nythera::files::FileDisplayFormat& display
  ) {
    if (const auto* text = std::get_if<std::string>(&value))
      return *text;
    if (const auto* pair = std::get_if<nythera::metadata::Dimensions>(&value))
      return std::format("{} × {}", pair->first, pair->second);
    if (const auto* count = std::get_if<std::int64_t>(&value)) {
      switch (role) {
      case MetadataRole::Permissions:
        return std::format("{:04o}", *count);
      case MetadataRole::PhotoDate: {
        g_autoptr(GDateTime) date = g_date_time_new_from_unix_utc(*count);
        g_autofree char* text = date ? g_date_time_format(date, "%Y-%m-%d %H:%M:%S") : nullptr;
        return text ? text : "";
      }
      case MetadataRole::Deleted:
        return nythera::files::formatUnixTimestamp(*count, display);
      case MetadataRole::AudioBitrate:
      case MetadataRole::VideoBitrate:
        if (*count >= 1'000'000'000)
          return std::format("{:.1f} Gbit/s", static_cast<double>(*count) / 1'000'000'000.0);
        if (*count >= 1'000'000)
          return std::format("{:.1f} Mbit/s", static_cast<double>(*count) / 1'000'000.0);
        if (*count >= 1000)
          return std::format("{:.1f} kbit/s", static_cast<double>(*count) / 1000.0);
        return std::format("{} bit/s", *count);
      case MetadataRole::Orientation: {
        constexpr std::array descriptions{
            "Normal",
            "Mirrored",
            "Rotated 180°",
            "Mirrored vertically",
            "Transposed",
            "Rotated 90° clockwise",
            "Transverse",
            "Rotated 90° counterclockwise"
        };
        if (*count >= 1 && *count <= 8)
          return descriptions[static_cast<std::size_t>(*count - 1)];
        return {};
      }
      default:
        return std::to_string(*count);
      }
    }
    const auto number = std::get<double>(value);
    if (role == MetadataRole::AudioDuration || role == MetadataRole::VideoDuration) {
      const auto seconds = static_cast<std::int64_t>(number);
      return std::format("{}:{:02}:{:02}", seconds / 3600, (seconds / 60) % 60, seconds % 60);
    }
    if (role == MetadataRole::AspectRatio) {
      if (!std::isfinite(number) || number <= 0 || number > 1e9)
        return {};
      int bestDenominator = 1;
      std::int64_t bestNumerator = 1;
      double bestError = std::numeric_limits<double>::infinity();
      for (int denominator = 1; denominator <= 1000; ++denominator) {
        const auto numerator = std::llround(number * denominator);
        if (numerator == 0)
          continue;
        const auto error = std::abs(static_cast<double>(numerator) / denominator - number);
        if (error < bestError) {
          bestError = error;
          bestNumerator = numerator;
          bestDenominator = denominator;
        }
        if (error <= 1e-6)
          break;
      }
      return std::format("{}:{}", bestNumerator, bestDenominator);
    }
    return role == MetadataRole::FrameRate ? std::format("{:.2f} fps", number)
                                           : std::format("{:.3f}", number);
  }
} // namespace filemanager

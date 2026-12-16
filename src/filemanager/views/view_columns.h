#pragma once

#include "core/files/directory_scanner.h"
#include "core/files/metadata/service.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace filemanager {

  enum class ViewColumn {
    Name,
    Size,
    Modified,
    Type,
    Created,
    Accessed,
    MimeType,
    Title,
    Author,
    Publisher,
    Pages,
    Words,
    Lines,
    PhotoDate,
    ImageDimensions,
    ImageWidth,
    ImageHeight,
    Orientation,
    Album,
    Artist,
    AudioCodec,
    AudioBitrate,
    AudioDuration,
    Genre,
    Year,
    Track,
    AspectRatio,
    VideoAudioCodec,
    VideoBitrate,
    ColourSpace,
    VideoDimensions,
    VideoDuration,
    FrameRate,
    VideoHeight,
    VideoWidth,
    PixelFormat,
    VideoCodec,
    Path,
    Folder,
    Extension,
    Deleted,
    Link,
    Origin,
    Permissions,
    Owner,
    Group,
    Count
  };

  inline constexpr auto kViewColumns = [] {
    std::array<ViewColumn, static_cast<std::size_t>(ViewColumn::Count)> columns{};
    for (std::size_t i = 0; i < columns.size(); ++i)
      columns[i] = static_cast<ViewColumn>(i);
    return columns;
  }();
  inline constexpr std::size_t kLegacyColumnCount = 6;
  inline constexpr std::array kDefaultViewColumns{
      ViewColumn::Name,
      ViewColumn::Size,
      ViewColumn::Modified
  };
  inline constexpr std::array<std::string_view, kViewColumns.size()> kViewColumnLabels{
      "Name",
      "Size",
      "Modified",
      "Type",
      "Created",
      "Accessed",
      "MIME Type",
      "Title",
      "Author",
      "Publisher",
      "Page Count",
      "Word Count",
      "Line Count",
      "Photo Date",
      "Image Dimensions",
      "Image Width",
      "Image Height",
      "Orientation",
      "Album",
      "Artist",
      "Audio Codec",
      "Audio Bitrate",
      "Audio Duration",
      "Genre",
      "Release Year",
      "Track",
      "Aspect Ratio",
      "Video Audio Codec",
      "Video Bitrate",
      "Colour Space",
      "Video Dimensions",
      "Video Duration",
      "Frame Rate",
      "Video Height",
      "Video Width",
      "Pixel Format",
      "Video Codec",
      "Path",
      "Folder Name",
      "Extension",
      "Deletion Time",
      "Link Destination",
      "Origin",
      "Permissions",
      "Owner",
      "Group",
  };

  inline constexpr auto kLegacySortFields = std::array{
      FileDialogSortField::Name,
      FileDialogSortField::Size,
      FileDialogSortField::Modified,
      FileDialogSortField::Type,
      FileDialogSortField::Created,
      FileDialogSortField::Accessed
  };
  inline constexpr int kMetadataSortBase = 7;
  constexpr std::optional<ViewColumn> metadataSortColumn(FileDialogSortField field) {
    const int index =
        static_cast<int>(field) - kMetadataSortBase + static_cast<int>(ViewColumn::MimeType);
    if (index < static_cast<int>(ViewColumn::MimeType)
        || index >= static_cast<int>(ViewColumn::Count))
      return std::nullopt;
    return static_cast<ViewColumn>(index);
  }
  constexpr FileDialogSortField viewSortField(ViewColumn column) {
    const auto index = static_cast<std::size_t>(column);
    return index < kLegacySortFields.size()
        ? kLegacySortFields[index]
        : static_cast<FileDialogSortField>(kMetadataSortBase + index - kLegacySortFields.size());
  }
  constexpr std::optional<nythera::metadata::Role> metadataRole(ViewColumn column) {
    if (column < ViewColumn::MimeType || column >= ViewColumn::Count)
      return std::nullopt;
    return static_cast<nythera::metadata::Role>(
        static_cast<int>(column) - static_cast<int>(ViewColumn::MimeType)
    );
  }
  // Search uses the Created cell for Location. The shared row keeps its existing layout.
  inline constexpr ViewColumn kSearchViewLocationSlot = ViewColumn::Created;
  inline constexpr auto kSearchViewColumnLabels = [] {
    auto labels = kViewColumnLabels;
    labels[static_cast<std::size_t>(kSearchViewLocationSlot)] = "Location";
    return labels;
  }();
  constexpr bool viewColumnUsesTabularNumerals(ViewColumn column, bool searchView) noexcept {
    return column == ViewColumn::Size
        || column == ViewColumn::Modified
        || column == ViewColumn::Accessed
        || (column == ViewColumn::Created && !searchView)
        || column == ViewColumn::Pages
        || column == ViewColumn::Words
        || column == ViewColumn::Lines
        || column == ViewColumn::ImageDimensions
        || column == ViewColumn::ImageWidth
        || column == ViewColumn::ImageHeight
        || column == ViewColumn::AudioBitrate
        || column == ViewColumn::AudioDuration
        || column == ViewColumn::Year
        || column == ViewColumn::Track
        || column == ViewColumn::AspectRatio
        || column == ViewColumn::VideoBitrate
        || column == ViewColumn::VideoDimensions
        || column == ViewColumn::VideoDuration
        || column == ViewColumn::FrameRate
        || column == ViewColumn::VideoHeight
        || column == ViewColumn::VideoWidth
        || column == ViewColumn::Deleted;
  }

  constexpr std::size_t viewColumnIndex(ViewColumn column) noexcept {
    return static_cast<std::size_t>(column);
  }

  // Logical pixels, keyed by identity so moving or hiding a column retains its width.
  struct ViewColumns {
    std::array<float, kViewColumns.size()> widths = [] {
      std::array<float, kViewColumns.size()> result{};
      result.fill(144.0F);
      std::ranges::copy(std::array{0.0F, 96.0F, 152.0F, 144.0F, 152.0F, 152.0F}, result.begin());
      return result;
    }();

    constexpr ViewColumns() = default;
    constexpr explicit ViewColumns(const std::array<float, kLegacyColumnCount>& legacy) {
      std::ranges::copy(legacy, widths.begin());
    }

    float& operator[](ViewColumn column) noexcept { return widths[viewColumnIndex(column)]; }
    float operator[](ViewColumn column) const noexcept { return widths[viewColumnIndex(column)]; }
  };

  struct ViewColumnLayout {
    std::array<ViewColumn, kViewColumns.size()> order = kViewColumns;
    std::array<bool, kViewColumns.size()> visible{true, true, true, false, false, false};

    [[nodiscard]] std::vector<ViewColumn> displayed() const {
      std::vector<ViewColumn> columns;
      for (auto column : order)
        if (visible[viewColumnIndex(column)])
          columns.push_back(column);
      return columns;
    }

    // Move through the visible sequence, leaving hidden slots in place.
    bool move(ViewColumn column, std::size_t destination) {
      auto columns = displayed();
      const auto from = std::ranges::find(columns, column);
      if (from == columns.end() || destination >= columns.size())
        return false;
      const auto offset = static_cast<decltype(columns)::difference_type>(destination);
      if (from == columns.begin() + offset)
        return false;
      columns.erase(from);
      columns.insert(columns.begin() + offset, column);
      auto next = columns.begin();
      for (auto& slot : order)
        if (visible[viewColumnIndex(slot)])
          slot = *next++;
      return true;
    }
  };

  inline constexpr auto kDefaultSearchViewColumnLayout = [] {
    ViewColumnLayout layout;
    std::ranges::copy(
        std::array{
            ViewColumn::Name,
            kSearchViewLocationSlot,
            ViewColumn::Size,
            ViewColumn::Modified,
            ViewColumn::Type,
            ViewColumn::Accessed
        },
        layout.order.begin()
    );
    layout.visible[viewColumnIndex(kSearchViewLocationSlot)] = true;
    layout.visible[viewColumnIndex(ViewColumn::Type)] = true;
    return layout;
  }();

  struct ColumnGroup {
    std::string_view label;
    ViewColumn first;
    ViewColumn last;
  };
  inline constexpr std::array kMetadataColumnGroups{
      ColumnGroup{"Documents", ViewColumn::Title, ViewColumn::Lines},
      ColumnGroup{"Images", ViewColumn::PhotoDate, ViewColumn::Orientation},
      ColumnGroup{"Audio", ViewColumn::Album, ViewColumn::Track},
      ColumnGroup{"Video", ViewColumn::AspectRatio, ViewColumn::VideoCodec},
      ColumnGroup{"Other", ViewColumn::Path, ViewColumn::Group},
  };

  inline std::vector<FileDialogSortField> availableViewSortFields(bool search) {
    std::vector fields{
        FileDialogSortField::Name,
        FileDialogSortField::Size,
        FileDialogSortField::Type,
        FileDialogSortField::Modified
    };
    if (search) {
      fields.push_back(FileDialogSortField::Location);
    } else {
      fields.push_back(FileDialogSortField::Created);
      fields.push_back(FileDialogSortField::Accessed);
    }
    for (const auto column : std::span(kViewColumns).subspan(kLegacyColumnCount))
      fields.push_back(viewSortField(column));
    return fields;
  }

  inline float viewColumnTotal(ViewColumns widths, std::span<const ViewColumn> visible) {
    float total = 0.0F;
    for (auto column : visible)
      total += widths[column];
    return total;
  }

} // namespace filemanager

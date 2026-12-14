#pragma once

#include "core/files/display_text.h"
#include "core/files/file_display_format.h"
#include "filemanager/directory/directory_session.h"
#include "filemanager/views/view_columns.h"
#include "render/core/renderer.h"
#include "ui/dialogs/file_entry_row.h"
#include "ui/style.h"

#include <algorithm>
#include <filesystem>
#include <optional>

namespace filemanager {

  inline std::string searchLocationText(const std::filesystem::path& path) {
    return sanitizeFilenameForDisplay(path.parent_path().native());
  }

  inline float measureListColumnText(
      Renderer& renderer,
      ViewColumn column,
      bool searchView,
      std::string_view text
  ) {
    const float fontSize = column == ViewColumn::Name
        ? Style::fontSizeBody
        : Style::fontSizeCaption + kMetadataFontSizeIncrease;
    TextFont font;
    if (viewColumnUsesTabularNumerals(column, searchView))
      font.features = "tnum";
    return renderer.measureText(text, fontSize, font).width;
  }

  inline float listColumnWidth(ViewColumn column, float width) {
    // Leave room for the resize handle and an ellipsis, plus artwork in Name.
    const float minimum = column == ViewColumn::Name ? 80.0F : 32.0F;
    return std::clamp(width, minimum, 10000.0F);
  }

  inline float listContentWidth(
      const ViewColumns& widths,
      std::span<const ViewColumn> visible,
      float gap,
      float sidePadding = Style::spaceSm
  ) {
    const auto gaps = visible.empty() ? 0 : visible.size() - 1;
    return viewColumnTotal(widths, visible) + static_cast<float>(gaps) * gap + 2.0F * sidePadding;
  }

  inline ViewColumns listDisplayWidths(
      ViewColumns widths,
      float viewport,
      std::span<const ViewColumn> visible,
      float gap,
      float sidePadding = Style::spaceSm,
      bool compressName = true
  ) {
    const bool automaticName = widths[ViewColumn::Name] == 0.0F;
    for (const auto column : visible)
      widths[column] = listColumnWidth(column, widths[column]);
    if (automaticName) {
      widths[ViewColumn::Name] = listColumnWidth(
          ViewColumn::Name,
          widths[ViewColumn::Name]
              + std::max(0.0F, viewport - listContentWidth(widths, visible, gap, sidePadding))
      );
    } else if (
        compressName
        && viewport > 0.0F
        && visible.size() > 1
        && std::ranges::contains(visible, ViewColumn::Name)
        && widths[ViewColumn::Name] >= viewport - listColumnWidth(ViewColumn::Size, 0.0F)
    ) {
      const float total = listContentWidth(widths, visible, gap, sidePadding);
      if (total > viewport) {
        const float otherWidth = total - widths[ViewColumn::Name];
        const float availableForName = viewport - otherWidth;
        const float minAdaptiveName =
            std::clamp(viewport * 0.35F, listColumnWidth(ViewColumn::Name, 0.0F), 180.0F);
        widths[ViewColumn::Name] =
            std::min(widths[ViewColumn::Name], std::max(minAdaptiveName, availableForName));
      }
    }
    return widths;
  }

  struct FileColumnBounds {
    float left;
    float right;
  };

  inline FileColumnBounds listColumnBounds(
      ViewColumn target,
      const ViewColumns& widths,
      std::span<const ViewColumn> visible,
      float gap,
      float offset = 0.0F,
      float sidePadding = Style::spaceSm
  ) {
    float left = sidePadding - offset;
    for (const auto column : visible) {
      const float right = left + widths[column];
      if (target == column)
        return {left, right};
      left = right + gap;
    }
    return {left, left};
  }

  inline std::string fileColumnText(
      const DirectorySession& session,
      const FileEntry& entry,
      ViewColumn column,
      const nythera::files::FileDisplayFormat& displayFormat = {},
      bool showFolderItemCount = true
  ) {
    const auto location = session.search().active() && column == kSearchViewLocationSlot
        ? searchLocationText(entry.absPath)
        : std::string{};
    const auto count = column == ViewColumn::Size && entry.isDir && showFolderItemCount
        ? session.cachedFolderItemCount(entry)
        : std::nullopt;
    if (auto role = metadataRole(column)) {
      const auto value = columnMetadataValue(entry, *role, session.columnMetadata(entry.absPath));
      return sanitizeFilenameForDisplay(formatColumnMetadata(value, *role, displayFormat));
    }
    return FileEntryRow::columnText(
        entry,
        static_cast<FileColumn>(column),
        count,
        location,
        true,
        displayFormat
    );
  }

  inline std::vector<FileEntryRow::Cell> fileRowCells(
      const DirectorySession& session,
      const FileEntry& entry,
      std::span<const ViewColumn> visible,
      const ViewColumns& widths,
      const nythera::files::FileDisplayFormat& displayFormat = {}
  ) {
    std::vector<FileEntryRow::Cell> cells;
    cells.reserve(visible.size());
    for (const auto column : visible) {
      if (metadataRole(column))
        cells.push_back(
            {{},
             widths[column],
             fileColumnText(session, entry, column, displayFormat),
             viewColumnUsesTabularNumerals(column, session.search().active())}
        );
      else
        cells.push_back({static_cast<FileColumn>(column), widths[column]});
    }
    return cells;
  }

  inline float measureFileColumn(
      Renderer& renderer,
      const DirectorySession& session,
      ViewColumn column,
      const nythera::files::FileDisplayFormat& displayFormat = {},
      bool showFolderItemCount = true
  ) {
    const bool searchView = session.search().active();
    float width = 0;
    for (const auto& entry : session.entries()) {
      const auto text = fileColumnText(session, entry, column, displayFormat, showFolderItemCount);
      width = std::max(width, measureListColumnText(renderer, column, searchView, text));
    }
    return width;
  }

} // namespace filemanager

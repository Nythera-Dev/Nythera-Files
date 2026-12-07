#pragma once

#include "ui/dialogs/file_entry_row.h"
#include "ui/dialogs/file_entry_tile.h"
#include "ui/dialogs/file_view_metrics.h"

#include <memory>

namespace filemanager {
  inline std::unique_ptr<Node> makeFileViewItem(bool grid, float zoom, ThumbnailService* thumbnails) {
    const auto metrics = fileViewMetrics(zoom);
    if (grid) {
      auto tile = std::make_unique<FileEntryTile>(1.F, thumbnails, metrics.gridIcon);
      tile->setSelectionRoles(ColorRole::PrimaryContainer, ColorRole::OnPrimaryContainer);
      return tile;
    }
    auto row = std::make_unique<FileEntryRow>(1.F, metrics.listIcon, thumbnails);
    row->setSelectionRoles(ColorRole::PrimaryContainer, ColorRole::OnPrimaryContainer);
    return row;
  }
} // namespace filemanager

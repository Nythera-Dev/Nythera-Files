#pragma once

#include "filemanager/interaction/file_selection_colors.h"
#include "filemanager/views/file_view_zoom.h"
#include "ui/controls/box.h"
#include "ui/dialogs/file_entry_row.h"
#include "ui/dialogs/file_entry_tile.h"

#include <memory>

namespace filemanager {
  inline std::unique_ptr<Node>
  makeFileViewItem(bool grid, float zoom, ThumbnailService* thumbnails) {
    const auto metrics = view_zoom::metrics(zoom);
    if (grid) {
      auto tile = std::make_unique<FileEntryTile>(1.F, thumbnails, metrics.gridIcon);
      // NytheraLib's tile places the permanent artwork frame after the tile-wide highlight box.
      const auto& children = tile->children();
      if (children.size() > 1) {
        if (auto* frame = dynamic_cast<Box*>(children[1].get()))
          frame->setVisible(false);
      }
      tile->setSelectionColors(
          colorSpecFromRole(ColorRole::PrimaryContainer),
          kFilledPrimarySelectionText
      );
      return tile;
    }
    auto row = std::make_unique<FileEntryRow>(1.F, metrics.listIcon, thumbnails);
    row->setSelectionColors(
        colorSpecFromRole(ColorRole::PrimaryContainer),
        kFilledPrimarySelectionText
    );
    return row;
  }
} // namespace filemanager

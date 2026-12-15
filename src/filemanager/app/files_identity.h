#pragma once

#include "app/application_identity.h"

inline ApplicationRuntimeIdentity filesApplicationIdentity() {
  return {
      .id = "dev.nythera.FileManager",
      .name = "Nythera Files",
      .lockScope = "nythera-files",
      .privateAssetsDirectory = "files-assets",
      .privateAssetMarkers =
          {"dialogue-window-artwork/top-left-diagonals.svg",
           "templates/filemanager/office/blank.odt"},
      .requireIconFont = false,
  };
}

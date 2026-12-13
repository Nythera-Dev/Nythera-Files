#pragma once

#include "filemanager/workspace/tab_id.h"

class VirtualGridView;

namespace filemanager {

  // The grid is borrowed only for synchronous handling of the current hit.
  struct PaneHit {
    TabId paneId = kInvalidTabId;
    VirtualGridView* grid = nullptr;
  };

} // namespace filemanager

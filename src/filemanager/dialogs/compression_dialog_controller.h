#pragma once

#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/operations/file_operation_manager.h"
#include "filemanager/workspace/tab_manager.h"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

class FileManagerTestAccess;
class ToplevelSurface;

namespace filemanager {

  /// Owns the compression form and its custom modal content.
  class CompressionDialogController {
  public:
    struct Callbacks {
      std::function<bool()> isWindowOpen;
      std::function<ToplevelSurface*()> mainSurface;
      std::function<void()> openOptionalDependencies;
      std::function<bool()> isDestinationPickerOpen;
      std::function<void()> closeDestinationPicker;
      std::function<void(std::string)> onStatus;
    };

    CompressionDialogController(
        ModalDialogHost& modalDialog, TabManager& tabs, FileOperationManager& operations, Callbacks callbacks
    );

    void show(std::vector<std::string> sources, const std::string& baseName, bool canGzip);
    void shutdown() noexcept;

  private:
    friend class ::FileManagerTestAccess;

    ModalDialogHost& m_modalDialog;
    TabManager& m_tabs;
    FileOperationManager& m_operations;
    Callbacks m_callbacks;
    bool m_shutdown = false;
  };

} // namespace filemanager

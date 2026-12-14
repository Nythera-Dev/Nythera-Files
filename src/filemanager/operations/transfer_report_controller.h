#pragma once
#include "filemanager/operations/file_operation_manager.h"

#include <functional>
#include <string_view>
namespace filemanager {
  class TabManager;
  class NavigationController;
  class ModalDialogHost;
  class TransferReportController {
  public:
    struct Callbacks {
      std::function<void(const std::filesystem::path&)> openNewTab;
      std::function<void(std::string)> status;
    };
    TransferReportController(
        FileOperationManager& operations,
        TabManager& tabs,
        NavigationController& navigation,
        ModalDialogHost& modalDialog,
        Callbacks callbacks
    )
        : m_operations(operations),
          m_tabs(tabs),
          m_navigation(navigation),
          m_modalDialog(modalDialog),
          m_callbacks(std::move(callbacks)) {}
    void handleTransferReportAction(
        const FileOperationManager::Operation& operation,
        std::string_view action
    );

  private:
    FileOperationManager& m_operations;
    TabManager& m_tabs;
    NavigationController& m_navigation;
    ModalDialogHost& m_modalDialog;
    Callbacks m_callbacks;
  };
} // namespace filemanager

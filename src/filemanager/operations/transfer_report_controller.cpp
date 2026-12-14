#include "filemanager/operations/transfer_report_controller.h"

#include "core/files/display_text.h"
#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/navigation/navigation_controller.h"
#include "filemanager/workspace/tab_manager.h"
#include "ui/builders.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"
#include "ui/style.h"

#include <algorithm>

void filemanager::TransferReportController::handleTransferReportAction(
    const FileOperationManager::Operation& operation,
    std::string_view action
) {
  const auto id = operation.id;
  if (action == "open-destination") {
    if (operation.adminOrigin) {
      const auto& origin = *operation.adminOrigin;
      if (auto* tab = m_tabs.findTab(origin.tabId); tab
          && tab->hasActiveAdminSession()
          && tab->adminSession.sessionGeneration() == origin.sessionGeneration) {
        m_tabs.activateTab(tab->id);
        m_navigation.navigate(operation.destination);
        return;
      }
    }
    m_callbacks.openNewTab(operation.destination);
    return;
  }
  if (action == "retry-failed") {
    auto admin = operation.adminOrigin
        ? filemanager::adminOperationContext(m_tabs.findTab(operation.adminOrigin->tabId))
        : std::nullopt;
    if (m_operations.retryFailed(id, std::move(admin)) == 0)
      m_callbacks.status(
          "Retry is unavailable. Administrator transfers require an active session in the original "
          "tab."
      );
    return;
  }
  if (action != "details")
    return;

  std::string report;
  if (operation.verificationAlgorithm)
    report = std::string(nythera::util::checksum::name(*operation.verificationAlgorithm)) + "\n\n";
  for (const auto& entry : operation.verification) {
    report += std::string(filemanager::verificationOutcomeText(entry.outcome))
        + "\n"
        + "Source  "
        + filemanager::sanitizeFilenameForDisplay(entry.source)
        + "\n"
        + "Destination  "
        + filemanager::sanitizeFilenameForDisplay(entry.destination)
        + "\n";
    if (!entry.expected.empty())
      report += "Expected  " + entry.expected + "\n";
    if (!entry.actual.empty())
      report += "Actual  " + entry.actual + "\n";
    if (!entry.detail.empty()
        && entry.detail != filemanager::verificationOutcomeText(entry.outcome))
      report += filemanager::sanitizeFilenameForDisplay(entry.detail) + "\n";
    report += '\n';
  }
  filemanager::ModalDialogHost::CustomContent content{
      .buildFields =
          [report = std::move(report)](Flex& root, float width) {
            auto scroll = ui::scrollView({.scrollbarVisible = true, .flexGrow = 1.0F});
            scroll->content()->addChild(
                ui::label(
                    {.text = report,
                     .fontSize = Style::fontSizeCaption,
                     .maxWidth = width - Style::spaceLg * 2.0F}
                )
            );
            root.addChild(std::move(scroll));
          },
      .fillContent = true,
      .usePreferredInitialHeight = true,
      .preferredWidth = 760,
      .preferredHeight = 560
  };
  std::vector<filemanager::DialogChoice> choices{{"Close", 0}, {"Open destination", 1}};
  if (!operation.failedTransfers.empty())
    choices.push_back({"Retry failed", 2});
  choices.back().style = filemanager::DialogChoiceStyle::Primary;
  m_modalDialog.showDialog(
      operation.resultTitle,
      {},
      std::move(choices),
      [this, id](int choice) {
        if (choice != 1 && choice != 2)
          return;
        const auto& operations = m_operations.operations();
        const auto found = std::ranges::find(operations, id, &FileOperationManager::Operation::id);
        if (found != operations.end())
          handleTransferReportAction(*found, choice == 1 ? "open-destination" : "retry-failed");
      },
      nullptr,
      std::move(content)
  );
}

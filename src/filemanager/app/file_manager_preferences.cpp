#include "filemanager/app/file_manager.h"
#include "ui/controls/color_picker.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"

void FileManager::openFolderWithMiddleClick(filemanager::BrowserLocation target) {
  using filemanager::MiddleClickFolderAction;
  const auto action = m_settings.middleClickFolder();
  if (action == MiddleClickFolderAction::None)
    return;
  if (action == MiddleClickFolderAction::NewWindow) {
    if (!target.archiveDirectory && !activeTab().administratorBrowsing && !activeTab().hasActiveAdminSession())
      launchNewWindow(target.path);
    return;
  }
  const bool activate = action == MiddleClickFolderAction::ForegroundTab;
  if (target.archiveDirectory)
    (void)m_tabs.openTab(std::move(target), m_settings.loadDirectoryView(), activate, m_session.newTabInsertIndex());
  else
    (void)openFolderInNewTab(target.path, activate);
}

void FileManager::showPreferenceColorPicker(std::string title, Color initial, std::function<void(Color)> apply) {
  if (!m_settingsWindow || !m_settingsWindow->isOpen())
    return;
  const auto color = std::make_shared<Color>(initial);
  m_modalDialog.showDialog(
      std::move(title), {},
      {{"Cancel", 0, filemanager::DialogChoiceStyle::Cancel}, {"Apply", 1, filemanager::DialogChoiceStyle::Primary}},
      [color, apply = std::move(apply)](int result) {
        if (result == 1)
          apply(*color);
      },
      m_settingsWindow->surface(),
      filemanager::ModalDialogHost::CustomContent{
          .buildFields =
              [color](Flex& root, float) {
                auto picker = std::make_unique<ColorPicker>();
                picker->setFillWidth();
                picker->setAlphaEnabled(true);
                picker->setColor(*color);
                picker->setOnColorChanged([color](const Color& next) { *color = next; });
                root.addChild(std::move(picker));
              },
          .useMeasuredMinHeight = true,
          .selectDropdowns = true,
          .rememberSize = false,
          .preferredWidth = 440,
      }
  );
}

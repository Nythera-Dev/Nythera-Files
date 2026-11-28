#pragma once

#include "filemanager/settings/settings_pages.h"

namespace filemanager {

  struct ConfigureViewContext {
    TabViewState view;
    std::vector<FileDialogSortField> sortFields;
    std::span<const std::string_view> columnLabels = kFileColumnLabels;
    std::span<const FileColumn> availableColumns = kFileColumns;
    bool inherited = false;
    bool hasTemporaryWidths = false;
    std::function<nythera::config::ConfigKeyPath(std::string_view)> keyPath;
    std::function<void(std::function<void(TabViewState&)>)> edit;
    std::function<void(std::function<void(FileColumns&)>)> editWidths;
    std::function<void()> resetWidths;
  };

  void buildConfigureView(
      Flex& parent, const SettingsPageContext& ctx, const ConfigureViewContext& view, std::string_view title
  );

} // namespace filemanager

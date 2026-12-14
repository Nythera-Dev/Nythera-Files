#pragma once

#include "filemanager/settings/settings_pages.h"

namespace filemanager {

  struct ConfigureViewContext {
    TabViewState view;
    std::vector<FileDialogSortField> sortFields;
    std::span<const std::string_view> columnLabels = kViewColumnLabels;
    std::span<const ViewColumn> availableColumns = kViewColumns;
    bool inherited = false;
    bool includeShowHidden = true;
    bool includeColumnView = true;
    bool extraViewModified = false;
    std::function<nythera::config::ConfigKeyPath(std::string_view)> keyPath;
    std::function<void(std::function<void(TabViewState&)>)> edit;
    std::function<void(std::function<void(ViewColumns&)>)> editWidths;
    std::function<void()> resetWidths;
    std::function<void(Flex&)> appendViewRows;
  };

  void buildConfigureView(
      Flex& parent,
      const SettingsPageContext& ctx,
      const ConfigureViewContext& target,
      std::string_view title
  );

} // namespace filemanager

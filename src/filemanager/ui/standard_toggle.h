#pragma once

#include "ui/controls/standard_toggle.h"
#include "ui/settings_layout.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace filemanager {
  struct StandardToggleProps {
    StandardToggle** out = nullptr;
    bool checked = false;
    bool enabled = true;
    StandardToggleSize size = StandardToggleSize::Compact;
    std::string_view label;
    std::function<void(bool)> onChange = nullptr;
    std::string tabFocusKey;
    std::string_view tooltip;
  };

  inline std::unique_ptr<StandardToggle> makeStandardToggle(StandardToggleProps props) {
    auto control = ui::makeSettingsToggle({
        .label = std::string(props.label),
        .checked = props.checked,
        .enabled = props.enabled,
        .size = props.size,
        .retainsFocusOnPointerRelease = false,
        .tooltip = std::string(props.tooltip),
        .onChange = std::move(props.onChange),
    });
    if (!props.tabFocusKey.empty()) {
      control->setTabFocusKey(std::move(props.tabFocusKey));
    }
    if (props.out) {
      *props.out = control.get();
    }
    return control;
  }
} // namespace filemanager

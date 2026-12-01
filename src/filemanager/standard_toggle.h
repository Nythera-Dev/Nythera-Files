#pragma once

#include "render/scene/input_area.h"
#include "ui/controls/standard_toggle.h"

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
    StandardToggleSize size = StandardToggleSize::Standard;
    std::string_view label{};
    std::function<void(bool)> onChange = nullptr;
    std::string tabFocusKey{};
    std::string_view tooltip{};
  };

  inline std::unique_ptr<StandardToggle> makeStandardToggle(StandardToggleProps props) {
    auto control = std::make_unique<StandardToggle>(StandardToggleVariant::Horizontal, props.size);
    if (!props.label.empty()) {
      control->setLabel(props.label);
    }
    control->setCheckedImmediate(props.checked);
    control->setEnabled(props.enabled);
    control->setOnChange(std::move(props.onChange));
    // Settings can rebuild the scene from onChange. A pointer click must not
    // leave a tab focus key behind for the rebuilt scene to restore.
    for (const auto& child : control->children()) {
      if (auto* input = dynamic_cast<InputArea*>(child.get()); input && input->focusable()) {
        input->setRetainsFocusOnPointerRelease(false);
        if (!props.tooltip.empty()) {
          input->setTooltip(std::string(props.tooltip));
        }
        break;
      }
    }
    if (!props.tabFocusKey.empty()) {
      control->setTabFocusKey(std::move(props.tabFocusKey));
    }
    if (props.out) {
      *props.out = control.get();
    }
    return control;
  }
} // namespace filemanager

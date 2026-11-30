#include "filemanager/pattern_selection_bar.h"

#include "render/scene/input_area.h"
#include "ui/controls/button.h"
#include "ui/controls/checkbox.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/select.h"
#include "ui/style.h"

#include <memory>
#include <utility>

namespace filemanager {
  namespace {
    const float kPanelHeight = 2.0F * Style::controlHeight + 3.0F * Style::spaceXs;
  }

  PatternSelectionBar::PatternSelectionBar(AnimationManager& animations, Callbacks callbacks)
      : m_animations(animations), m_callbacks(std::move(callbacks)) {}

  void PatternSelectionBar::attach(Flex& statusBar) {
    auto clip = std::make_unique<Flex>();
    clip->setDirection(FlexDirection::Vertical);
    clip->setAlign(FlexAlign::Stretch);
    clip->setClipChildren(true);
    m_clip = static_cast<Flex*>(statusBar.addChild(std::move(clip)));

    auto content = std::make_unique<Flex>();
    content->setDirection(FlexDirection::Vertical);
    content->setAlign(FlexAlign::Stretch);
    content->setGap(Style::spaceXs);
    content->setPadding(Style::spaceXs, Style::spaceSm);
    content->setMinHeight(kPanelHeight);
    auto& panel = *static_cast<Flex*>(m_clip->addChild(std::move(content)));
    const auto row = [&panel]() -> Flex& {
      auto line = std::make_unique<Flex>();
      line->setAlign(FlexAlign::Center);
      line->setGap(Style::spaceXs);
      return *static_cast<Flex*>(panel.addChild(std::move(line)));
    };

    auto& patternRow = row();
    auto label = std::make_unique<Label>();
    label->setText("Select by Pattern");
    label->setFontSize(Style::fontSizeCaption);
    patternRow.addChild(std::move(label));
    auto input = std::make_unique<Input>();
    input->setPlaceholder("Filename pattern");
    input->setFlexGrow(1.0F);
    input->setOnChange([this](const auto&) { edit(); });
    m_input = static_cast<Input*>(patternRow.addChild(std::move(input)));
    auto close = std::make_unique<Button>();
    close->setVariant(ButtonVariant::Ghost);
    close->setGlyph("x");
    close->setTooltip("Close Select by Pattern");
    close->setOnClick(m_callbacks.close);
    patternRow.addChild(std::move(close));

    auto& optionsRow = row();
    const auto select = [&](std::vector<std::string> choices) {
      auto control = std::make_unique<Select>();
      control->setOptions(std::move(choices));
      control->setOnSelectionChanged([this](std::size_t, std::string_view) { edit(); });
      return static_cast<Select*>(optionsRow.addChild(std::move(control)));
    };
    m_syntax = select({"Wildcard", "Regex"});
    m_mode = select({"Replace", "Add", "Deselect"});

    auto caseOption = std::make_unique<Flex>();
    caseOption->setAlign(FlexAlign::Center);
    auto checkbox = std::make_unique<Checkbox>();
    checkbox->setOnChange([this](bool) { edit(); });
    m_caseSensitive = static_cast<Checkbox*>(caseOption->addChild(std::move(checkbox)));
    auto caption = std::make_unique<Button>();
    caption->setVariant(ButtonVariant::Ghost);
    caption->setFontSize(Style::fontSizeCaption);
    caption->setText("Case sensitive");
    caption->setPadding(Style::spaceSm, 0.0F);
    caption->setOnClick([this] {
      m_caseSensitive->setChecked(!m_caseSensitive->checked());
      edit();
    });
    caseOption->addChild(std::move(caption));
    optionsRow.addChild(std::move(caseOption));

    setHeight(0.0F);
  }

  void PatternSelectionBar::detach() {
    m_animations.cancel(m_animation);
    m_animation = 0;
    m_open = false;
    m_clip = nullptr;
    m_input = nullptr;
  }

  InputArea* PatternSelectionBar::inputArea() const { return m_input ? m_input->inputArea() : nullptr; }

  bool PatternSelectionBar::ownsFocus(const InputArea* area) const {
    for (const Node* node = area; node; node = node->parent()) {
      if (node == m_clip)
        return true;
    }
    return false;
  }

  void PatternSelectionBar::edit() {
    if (m_open) {
      m_callbacks.edit({
          .text = m_input->value(),
          .syntax = static_cast<PatternSelection::Syntax>(m_syntax->selectedIndex()),
          .mode = static_cast<PatternSelection::Mode>(m_mode->selectedIndex()),
          .caseSensitive = m_caseSensitive->checked(),
      });
    }
  }

  void PatternSelectionBar::setHeight(float height) {
    m_height = height;
    m_clip->setMinHeight(height);
    m_clip->setMaxHeight(height);
    m_clip->setVisible(height > 0.0F);
    m_clip->setParticipatesInLayout(height > 0.0F);
    m_callbacks.layout();
  }

  void PatternSelectionBar::sync(const PatternSelection& pattern, bool animate) {
    if (!m_clip)
      return;
    const bool open = pattern.isOpen();
    if (open) {
      const auto& options = pattern.options();
      if (m_input->value() != options.text)
        m_input->setValue(options.text);
      m_input->setInvalid(pattern.invalid());
      m_syntax->setSelectedIndexSilently(static_cast<std::size_t>(options.syntax));
      m_mode->setSelectedIndexSilently(static_cast<std::size_t>(options.mode));
      m_caseSensitive->setChecked(options.caseSensitive);
    }
    if (m_open == open)
      return;

    m_open = open;
    m_animations.cancel(m_animation);
    m_animation = 0;
    const float target = open ? kPanelHeight : 0.0F;
    if (animate) {
      m_animation = m_animations.animate(
          m_height, target, 155.0F, Easing::EaseOutCubic, [this](float height) { setHeight(height); },
          [this] { m_animation = 0; }, this
      );
      m_callbacks.layout();
    } else {
      setHeight(target);
    }
  }

} // namespace filemanager

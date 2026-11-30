#pragma once

#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/settings/settings_pages.h"
#include "render/scene/input_area.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/settings_layout.h"

#include <linux/input-event-codes.h>

namespace filemanager {

  inline constexpr float kPreferenceCardTitleSize = Style::fontSizeTitle;

  struct ExpandableSettingsCategory {
    std::unique_ptr<Button> toggle;
    std::unique_ptr<Flex> content;

    static void setExpanded(Button& toggle, Flex& content, bool expanded) {
      content.setVisible(expanded);
      content.setParticipatesInLayout(expanded);
      toggle.setGlyph(expanded ? "chevron-down" : "chevron-right");
    }
  };

  [[nodiscard]] inline ExpandableSettingsCategory makeExpandableSettingsCategory(std::string_view label, float scale) {
    ExpandableSettingsCategory category{
        ui::button({
            .text = std::string(label),
            .glyph = "chevron-right",
            .fontSize = Style::fontSizeCaption * scale,
            .glyphSize = 14.0F * scale,
            .controlHeight = 28.0F * scale,
            .contentAlign = ButtonContentAlign::Start,
            .variant = ButtonVariant::Ghost,
            .paddingH = Style::spaceXs * scale,
            .flexGrow = 1.0F,
            .configure = [](Button& button) { button.label()->setFontWeight(FontWeight::Bold); },
        }),
        ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceXs * scale}),
    };
    ExpandableSettingsCategory::setExpanded(*category.toggle, *category.content, false);
    return category;
  }

  [[nodiscard]] inline Flex* addPreferenceCard(
      Flex& parent, std::string_view title, std::string_view glyph, float scale,
      std::vector<std::pair<Flex*, Flex*>>* cards = nullptr
  ) {
    Flex* cardPtr = nullptr;
    Flex* body = nullptr;
    parent.addChild(
        ui::column(
            {.out = &cardPtr,
             .align = FlexAlign::Stretch,
             .gap = Style::spaceSm * scale,
             .configure = [scale](Flex& card) { card.setCardStyle(scale, 0.4F); }},
            ui::row(
                {.align = FlexAlign::Center, .gap = Style::spaceSm * scale},
                ui::glyph({
                    .glyph = std::string(glyph),
                    .glyphSize = kPreferenceCardTitleSize * scale,
                    .color = colorSpecFromRole(ColorRole::Primary),
                }),
                ui::label({
                    .text = std::string(title),
                    .fontSize = kPreferenceCardTitleSize * scale,
                    .fontWeight = FontWeight::Bold,
                    .color = colorSpecFromRole(ColorRole::Primary),
                })
            ),
            ui::column({.out = &body, .align = FlexAlign::Stretch, .gap = Style::spaceSm * scale})
        )
    );
    if (cards != nullptr)
      cards->emplace_back(cardPtr, body);
    return body;
  }

  [[nodiscard]] inline Flex*
  addPreferenceCard(Flex& parent, std::string_view title, std::string_view glyph, const SettingsPageContext& ctx) {
    const float scale = ctx.scale;
    std::string sectionKey =
        ctx.categoryId.empty() ? std::string(title) : std::string(ctx.categoryId) + ":" + std::string(title);
    const bool expanded = ctx.modifiedOnly || !ctx.collapsedSections || !ctx.collapsedSections->contains(sectionKey);

    Flex* cardPtr = nullptr;
    Flex* headerPtr = nullptr;
    Flex* body = nullptr;
    auto hitArea = std::make_unique<InputArea>();
    hitArea->setParticipatesInLayout(false);
    hitArea->setAcceptedButtons(BTN_LEFT);
    hitArea->setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER);
    hitArea->setPropagateEvents(false);
    if (ctx.toggleSection) {
      hitArea->setOnPress([toggle = ctx.toggleSection, key = std::move(sectionKey)](const InputArea::PointerData& d) {
        if (d.pressed && d.button == BTN_LEFT)
          toggle(key);
      });
    }
    InputArea* hitPtr = hitArea.get();

    parent.addChild(
        ui::column(
            {.out = &cardPtr,
             .align = FlexAlign::Stretch,
             .gap = expanded ? Style::spaceSm * scale : 0.0F,
             .configure = [scale](Flex& card) { card.setCardStyle(scale, 0.4F); }},
            ui::row(
                {.out = &headerPtr, .align = FlexAlign::Center, .gap = Style::spaceSm * scale},
                ui::glyph({
                    .glyph = std::string(glyph),
                    .glyphSize = kPreferenceCardTitleSize * scale,
                    .color = colorSpecFromRole(ColorRole::Primary),
                }),
                ui::label({
                    .text = std::string(title),
                    .fontSize = kPreferenceCardTitleSize * scale,
                    .fontWeight = FontWeight::Bold,
                    .color = colorSpecFromRole(ColorRole::Primary),
                    .flexGrow = 1.0F,
                }),
                ui::glyph({
                    .glyph = expanded ? "chevron-down" : "chevron-right",
                    .glyphSize = Style::fontSizeBody * scale,
                    .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
                }),
                std::move(hitArea)
            ),
            ui::column({.out = &body, .align = FlexAlign::Stretch, .gap = Style::spaceSm * scale})
        )
    );
    body->setVisible(expanded);
    body->setParticipatesInLayout(expanded);
    if (ctx.cards != nullptr)
      ctx.cards->emplace_back(cardPtr, body);
    if (ctx.sectionHeaders != nullptr)
      ctx.sectionHeaders->emplace_back(headerPtr, hitPtr);
    return body;
  }

  inline void addPreferenceRow(
      Flex& parent, const SettingsPageContext& ctx, ui::SettingsRowProps props, float labelIndent = 0.F,
      bool modifiedWithoutReset = false
  ) {
    if (ctx.modifiedOnly && !props.showReset && !modifiedWithoutReset)
      return;
    props.titleWeight = FontWeight::Bold;
    props.justify = FlexJustify::SpaceBetween;
    props.labelIndent = labelIndent;
    props.textGap = Style::spaceXs;
    props.controlsGap = Style::spaceSm;
    props.rowGap = Style::spaceXs;
    props.paddingV = 2.0F;
    props.minHeight = Style::controlHeight;
    (void)ui::makeSettingsRow(parent, std::move(props));
  }

} // namespace filemanager

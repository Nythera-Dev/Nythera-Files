#pragma once

#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/settings/settings_pages.h"
#include "render/scene/input_area.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/settings_layout.h"
#include "ui/typography.h"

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

  [[nodiscard]] inline ExpandableSettingsCategory
  makeExpandableSettingsCategory(std::string_view label, float scale) {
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
      Flex& parent,
      std::string_view title,
      std::string_view glyph,
      float scale,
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
                    .fontSize = typographyStyle(TypographyRole::SectionHeading, scale).fontSize,
                    .fontWeight = typographyStyle(TypographyRole::SectionHeading, scale).fontWeight,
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

  struct CollapsibleHeaderOptions {
    std::string_view sectionKey;
    std::string_view title;
    std::string_view glyph;
    FontWeight fontWeight = FontWeight::Bold;
    ColorSpec textColor = colorSpecFromRole(ColorRole::Primary);
    float topPadding = 0.0F;
    bool showSeparator = false;
  };

  [[nodiscard]] inline bool addCollapsibleHeader(
      Flex& parent,
      const CollapsibleHeaderOptions& options,
      const SettingsPageContext& ctx
  ) {
    const float scale = ctx.scale;
    const bool expanded = ctx.modifiedOnly
        || !ctx.collapsedSections
        || !ctx.collapsedSections->contains(std::string(options.sectionKey));

    Flex* headerPtr = nullptr;
    auto hitArea = std::make_unique<InputArea>();
    hitArea->setParticipatesInLayout(false);
    hitArea->setAcceptedButtons(InputArea::buttonMask(BTN_LEFT));
    hitArea->setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER);
    hitArea->setPropagateEvents(false);
    if (ctx.toggleSection) {
      hitArea->setOnClick([toggle = ctx.toggleSection,
                           key = std::string(options.sectionKey)](const InputArea::PointerData& d) {
        if (d.button == BTN_LEFT)
          toggle(key);
      });
    }
    InputArea* hitPtr = hitArea.get();

    auto buildRow = [&] {
      auto row =
          ui::row({.out = &headerPtr, .align = FlexAlign::Center, .gap = Style::spaceSm * scale});
      if (!options.glyph.empty()) {
        row->addChild(
            ui::glyph({
                .glyph = std::string(options.glyph),
                .glyphSize = kPreferenceCardTitleSize * scale,
                .color = options.textColor,
            })
        );
      }
      row->addChild(
          ui::label({
              .text = std::string(options.title),
              .fontSize = typographyStyle(TypographyRole::SectionHeading, scale).fontSize,
              .fontWeight = options.fontWeight,
              .color = options.textColor,
              .flexGrow = 1.0F,
          })
      );
      row->addChild(
          ui::glyph({
              .glyph = expanded ? "chevron-down" : "chevron-right",
              .glyphSize = Style::fontSizeBody * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          })
      );
      row->addChild(std::move(hitArea));
      return row;
    };

    if (options.showSeparator || options.topPadding > 0.0F) {
      Flex* wrapperPtr = nullptr;
      parent.addChild(
          ui::column(
              {.out = &wrapperPtr,
               .align = FlexAlign::Stretch,
               .gap = Style::spaceXs * scale,
               .configure =
                   [top = options.topPadding](Flex& heading) {
                     if (top > 0.0F)
                       heading.setPadding(top, 0.0F, 0.0F, 0.0F);
                   }},
              buildRow()
          )
      );
      if (options.showSeparator && wrapperPtr != nullptr)
        wrapperPtr->addChild(ui::separator());
    } else {
      parent.addChild(buildRow());
    }

    if (ctx.sectionHeaders != nullptr)
      ctx.sectionHeaders->emplace_back(headerPtr, hitPtr);
    return expanded;
  }

  [[nodiscard]] inline Flex* addPreferenceCard(
      Flex& parent,
      std::string_view title,
      std::string_view glyph,
      const SettingsPageContext& ctx,
      std::string_view sectionId = {}
  ) {
    const float scale = ctx.scale;
    const auto id = sectionId.empty() ? title : sectionId;
    const std::string sectionKey = ctx.categoryId.empty()
        ? std::string(id)
        : std::string(ctx.categoryId) + ":" + std::string(id);
    const bool expanded =
        ctx.modifiedOnly || !ctx.collapsedSections || !ctx.collapsedSections->contains(sectionKey);

    Flex* cardPtr = nullptr;
    Flex* body = nullptr;
    parent.addChild(
        ui::column({
            .out = &cardPtr,
            .align = FlexAlign::Stretch,
            .gap = expanded ? Style::spaceSm * scale : 0.0F,
            .configure = [scale](Flex& card) { card.setCardStyle(scale, 0.4F); },
        })
    );
    (void)addCollapsibleHeader(
        *cardPtr,
        {.sectionKey = sectionKey,
         .title = title,
         .glyph = glyph,
         .fontWeight = FontWeight::Bold,
         .textColor = colorSpecFromRole(ColorRole::Primary)},
        ctx
    );
    cardPtr->addChild(
        ui::column({.out = &body, .align = FlexAlign::Stretch, .gap = Style::spaceSm * scale})
    );
    body->setVisible(expanded);
    body->setParticipatesInLayout(expanded);
    if (ctx.cards != nullptr)
      ctx.cards->emplace_back(cardPtr, body);
    return body;
  }

  inline void addPreferenceRow(
      Flex& parent,
      const SettingsPageContext& ctx,
      ui::SettingsRowProps props,
      float labelIndent = 0.F,
      bool modifiedWithoutReset = false
  ) {
    if (ctx.modifiedOnly && !props.showReset && !modifiedWithoutReset)
      return;
    props.titleWeight = typographyStyle(TypographyRole::Body, props.scale).fontWeight;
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

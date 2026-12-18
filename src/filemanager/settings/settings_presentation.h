#pragma once

#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/settings/settings_pages.h"
#include "render/scene/input_area.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/settings/settings_disclosure.h"
#include "ui/settings/settings_search.h"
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
        || (ctx.disclosure != nullptr
                ? ctx.disclosure->isExpanded({}, options.sectionKey)
                : (!ctx.collapsedSections
                   || !ctx.collapsedSections->contains(std::string(options.sectionKey))));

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
    const auto id = sectionId.empty() ? title : sectionId;
    const std::string scopeKey(ctx.categoryId);
    const std::string groupId(id);
    const std::string sectionKey = scopeKey.empty() ? groupId : (scopeKey + ":" + groupId);
    const bool expanded = ctx.disclosure != nullptr
        ? ctx.disclosure->isExpanded(scopeKey, groupId)
        : (!ctx.collapsedSections || !ctx.collapsedSections->contains(sectionKey));

    if (ctx.activeGroupId != nullptr)
      *ctx.activeGroupId = groupId;
    if (ctx.activeGroupLabel != nullptr)
      *ctx.activeGroupLabel = std::string(title);

    auto card = ui::addSettingsCollapsibleCard(
        parent,
        {
            .scopeKey = scopeKey,
            .groupId = groupId,
            .title = std::string(title),
            .glyph = std::string(glyph),
            .scale = ctx.scale,
            .fillOpacity = 0.4F,
            .expanded = expanded,
            .forceExpanded = ctx.modifiedOnly,
            .onToggle =
                [toggle = ctx.toggleSection, sectionKey] {
                  if (toggle)
                    toggle(sectionKey);
                },
        }
    );
    if (ctx.cards != nullptr)
      ctx.cards->emplace_back(card.card, card.body);
    if (ctx.collapsibleCards != nullptr)
      ctx.collapsibleCards->push_back(card);
    if (ctx.scrollTargets != nullptr && card.card != nullptr)
      (*ctx.scrollTargets)[groupId] = card.card;
    if (ctx.searchEntries != nullptr) {
      ctx.searchEntries->push_back({
          .categoryId = scopeKey,
          .categoryLabel = std::string(ctx.categoryLabel),
          .groupId = groupId,
          .groupLabel = std::string(title),
          .settingKey = groupId,
          .title = std::string(title),
          .keywords = std::string(ctx.categoryLabel),
          .advanced = ctx.categoryId == "advanced",
          .modified = false,
      });
    }
    return card.body;
  }

  inline void addPreferenceRow(
      Flex& parent,
      const SettingsPageContext& ctx,
      ui::SettingsRowProps props,
      float labelIndent = 0.F,
      bool modifiedWithoutReset = false,
      std::string_view settingKey = {}
  ) {
    const std::string resolvedKey = !settingKey.empty()
        ? std::string(settingKey)
        : (std::string(ctx.categoryId)
           + ":"
           + (ctx.activeGroupId != nullptr ? *ctx.activeGroupId : std::string{})
           + ":"
           + props.title);
    if (ctx.searchEntries != nullptr && !props.title.empty()) {
      ctx.searchEntries->push_back({
          .categoryId = std::string(ctx.categoryId),
          .categoryLabel = std::string(ctx.categoryLabel),
          .groupId = ctx.activeGroupId != nullptr ? *ctx.activeGroupId : std::string{},
          .groupLabel = ctx.activeGroupLabel != nullptr ? *ctx.activeGroupLabel : std::string{},
          .settingKey = resolvedKey,
          .title = props.title,
          .subtitle = props.subtitle,
          .keywords = std::string(ctx.categoryLabel),
          .advanced = ctx.categoryId == "advanced",
          .modified = props.showReset || modifiedWithoutReset,
      });
    }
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
    if (Flex* row = ui::makeSettingsRow(parent, std::move(props));
        row != nullptr && ctx.scrollTargets != nullptr && !resolvedKey.empty()) {
      (*ctx.scrollTargets)[resolvedKey] = row;
    }
  }

} // namespace filemanager

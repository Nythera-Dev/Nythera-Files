#pragma once

#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/interaction/file_selection_colors.h"
#include "filemanager/views/file_list_header.h"
#include "filemanager/workspace/tab_presentation.h"
#include "render/core/renderer.h"
#include "render/scene/input_area.h"
#include "render/scene/input_dispatcher.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/separator.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <linux/input-event-codes.h>
#include <memory>
#include <string_view>
#include <utility>
#include <xdg-shell-client-protocol.h>

namespace filemanager::chrome {

  inline constexpr float kSelectionOverlayOpacity = 0.42F;
  inline constexpr float kAppBarOpacity = 0.72F;
  inline constexpr float kSidebarOpacity = 0.62F;
  inline constexpr float kLocationBarOpacity = 0.78F;
  inline constexpr float kGridOpacity = 0.72F;
  inline constexpr float kPreviewOpacity = 0.38F;
  inline constexpr float kStatusStripOpacity = 0.82F;

  inline constexpr float kWindowBorderOpacity = 0.72F;
  inline constexpr float kAppBarBorderOpacity = 0.38F;
  inline constexpr float kSidebarBorderOpacity = 0.42F;
  inline constexpr float kLocationBarBorderOpacity = 0.28F;
  inline constexpr float kGridBorderOpacity = 0.26F;
  inline constexpr float kStatusStripBorderOpacity = 0.55F;
  inline constexpr float kHeaderDividerOpacity = 0.45F;

  inline constexpr float kToolbarHeight = 32.0F;
  inline constexpr float kToolbarButtonPadding = 5.0F;
  inline constexpr float kWindowPadding = 8.0F;
  inline constexpr float kPaneGap = 2.0F;
  inline constexpr float kResizeDividerHoverOpacity = 0.62F;
  inline constexpr float kSidebarDividerWidth = 4.0F;
  inline constexpr float kPlaceIconSize = 22.0F;
  inline constexpr float kRecentIconSize = 20.0F;
  inline constexpr float kWindowResizeInset = 6.0F;
  inline constexpr float kWindowResizeCorner = kWindowPadding;

  struct WindowResizeHandle {
    std::uint32_t edge;
    std::uint32_t cursor;
  };

  inline constexpr std::array kWindowResizeHandles{
      WindowResizeHandle{XDG_TOPLEVEL_RESIZE_EDGE_TOP, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE},
      WindowResizeHandle{
          XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM,
          WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE
      },
      WindowResizeHandle{XDG_TOPLEVEL_RESIZE_EDGE_LEFT, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE},
      WindowResizeHandle{XDG_TOPLEVEL_RESIZE_EDGE_RIGHT, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE},
      WindowResizeHandle{
          XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT,
          WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE
      },
      WindowResizeHandle{
          XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT,
          WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE
      },
      WindowResizeHandle{
          XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT,
          WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE
      },
      WindowResizeHandle{
          XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT,
          WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE
      },
  };

  inline void useSubtleSelection(Button& button, bool muted = false) {
    auto palette = Button::defaultPalette(button.variant());
    palette.selected = Button::ButtonStateColors{
        .bg = colorSpecFromRole(ColorRole::PrimaryContainer, kSelectionOverlayOpacity),
        .border = clearColorSpec(),
        .label = kFilledPrimarySelectionText,
    };
    if (muted) {
      for (auto* state : {&palette.normal, &palette.hover, &palette.pressed})
        state->label = colorSpecFromRole(ColorRole::OnSurfaceVariant);
    }
    button.setCustomPalette(palette);
  }

  inline std::unique_ptr<Button> makeGhostToolbarButton(
      std::string_view text,
      std::function<void()> action,
      Button** out = nullptr
  ) {
    auto button = std::make_unique<Button>();
    button->setText(text);
    button->setVariant(ButtonVariant::Ghost);
    button->setControlHeight(kToolbarHeight);
    button->setPadding(kToolbarButtonPadding);
    button->setOnClick(std::move(action));
    if (out != nullptr)
      *out = button.get();
    return button;
  }

  inline void sizeSquareToolbarButton(Button& button, float size) {
    button.setControlHeight(size);
    button.setMinWidth(size);
    button.setMaxWidth(size);
  }

  inline void styleAppBar(Flex& appBar) {
    appBar.setAlign(FlexAlign::Center);
    appBar.setGap(Style::spaceSm);
    appBar.setMinHeight(34.0F);
    appBar.setPadding(Style::spaceSm, Style::spaceMd);
    appBar.setFill(colorSpecFromRole(ColorRole::SurfaceContainerHigh, kAppBarOpacity));
    appBar.setBorder(
        colorSpecFromRole(
            ColorRole::Primary,
            kAppBarBorderOpacity /* palette-alpha-exception: The Files app bar has a muted accent
                                    rim. An opaque primary rim changes its appearance. */
        ),
        Style::borderWidth
    );
    appBar.setRadius(Style::scaledRadiusMd(1.0F));
  }

  inline void styleSidebar(Flex& sidebar) {
    sidebar.setDirection(FlexDirection::Vertical);
    sidebar.setAlign(FlexAlign::Stretch);
    sidebar.setGap(3.0F);
    sidebar.setPadding(7.0F);
    sidebar.setFill(colorSpecFromRole(ColorRole::SurfaceContainer, kSidebarOpacity));
    sidebar.setBorder(
        colorSpecFromRole(
            ColorRole::OutlineVariant,
            kSidebarBorderOpacity /* palette-alpha-exception: The sidebar rim mixes with the
                                     pane behind it. The palette has no equivalent role. */
        ),
        Style::borderWidth
    );
    sidebar.setRadius(Style::scaledRadiusMd(1.0F));
  }

  inline void styleLocationBar(Flex& locationBar) {
    locationBar.setAlign(FlexAlign::Center);
    locationBar.setGap(2.0F);
    locationBar.setPadding(2.0F, 4.0F);
    locationBar.setFlexGrow(1.0F);
    locationBar.setFill(colorSpecFromRole(ColorRole::SurfaceContainerLow, kLocationBarOpacity));
    locationBar.setBorder(
        colorSpecFromRole(
            ColorRole::Primary,
            kLocationBarBorderOpacity /* palette-alpha-exception: The location bar uses a subdued
                                         primary rim distinct from the focus indicator. */
        ),
        Style::borderWidth
    );
    locationBar.setRadius(Style::scaledRadiusSm(1.0F));
  }

  inline void styleFileGrid(VirtualGridView& grid) {
    grid.setFlexGrow(1.0F);
    grid.scrollView().setReserveScrollbarGutter(true);
    grid.setFill(colorSpecFromRole(ColorRole::Surface, kGridOpacity));
    grid.setBorder(
        colorSpecFromRole(
            ColorRole::OutlineVariant,
            kGridBorderOpacity /* palette-alpha-exception: The grid rim is layered over a
                                  translucent pane. An opaque outline changes the bevel. */
        ),
        Style::borderWidth
    );
    grid.setRadius(Style::scaledRadiusMd(1.0F));
  }

  inline void stylePreviewPane(Flex& preview) {
    preview.setPadding(0.0F, Style::spaceMd, Style::spaceMd, Style::spaceMd);
    preview.setFill(colorSpecFromRole(ColorRole::Surface, kPreviewOpacity));
    preview.setRadius(Style::scaledRadiusMd(1.0F));
  }

  inline void styleStatusStrip(Flex& strip) {
    strip.setDirection(FlexDirection::Vertical);
    strip.setAlign(FlexAlign::Stretch);
    strip.setFill(colorSpecFromRole(ColorRole::SurfaceContainer, kStatusStripOpacity));
    strip.setBorder(
        colorSpecFromRole(
            ColorRole::OutlineVariant,
            kStatusStripBorderOpacity /* palette-alpha-exception: The status strip rim is
                                         designed to blend over Files glass. */
        ),
        Style::borderWidth
    );
    strip.setRadius(Style::scaledRadiusSm(1.0F));
  }

  inline std::unique_ptr<Flex>
  buildBrandMark(Label** outNythera = nullptr, Label** outFiles = nullptr) {
    auto appName = std::make_unique<Flex>();
    appName->setHitTestVisible(false);
    appName->setAlign(FlexAlign::Center);
    appName->setGap(9.0F); // The display font's space advance is 360/1000 em at 25 px.
    auto nytheraLabel = std::make_unique<Label>();
    if (outNythera != nullptr)
      *outNythera = nytheraLabel.get();
    nytheraLabel->setText("NYTHERA");
    nytheraLabel->setFontSize(25.0F);
    nytheraLabel->setDirectDisplayFont(true);
    nytheraLabel->setColor(colorSpecFromRole(ColorRole::OnSurface));
    appName->addChild(std::move(nytheraLabel));
    auto filesLabel = std::make_unique<Label>();
    if (outFiles != nullptr)
      *outFiles = filesLabel.get();
    filesLabel->setText("FILES");
    filesLabel->setFontSize(25.0F);
    filesLabel->setDirectDisplayFont(true);
    filesLabel->setColor(colorSpecFromRole(ColorRole::Primary));
    appName->addChild(std::move(filesLabel));
    return appName;
  }

  struct ViewSelectorOptions {
    std::array<float, 3> glyphSizes{Style::fontSizeBody, Style::fontSizeBody, Style::fontSizeBody};
    float buttonSize = kToolbarHeight;
    std::string_view listGlyph = "layout-list";
    bool listFirst = false;
    bool showTrailingDivider = true;
  };

  inline std::unique_ptr<Flex> buildSegmentedViewSelector(
      std::array<Button*, 3>& outButtons,
      const std::function<void(BrowseViewMode)>& onSelect,
      ViewSelectorOptions options = {}
  ) {
    auto viewSelector = std::make_unique<Flex>();
    viewSelector->setAlign(FlexAlign::Center);
    viewSelector->setGap(Style::spaceXs);
    viewSelector->setPadding(0.0F, Style::spaceXs);
    auto viewButtonPalette = Button::defaultPalette(ButtonVariant::Ghost);
    viewButtonPalette.selected = Button::ButtonStateColors{
        .bg = clearColorSpec(),
        .border = clearColorSpec(),
        .label = colorSpecFromRole(ColorRole::Primary),
    };
    constexpr std::array modes{BrowseViewMode::Grid, BrowseViewMode::List, BrowseViewMode::Column};
    const std::array<std::string_view, 3> glyphs{"layout-grid", options.listGlyph, "columns-3"};
    constexpr std::array labels{"Grid view", "List view", "Column view"};
    // Only the child order changes. Callers index the buttons by view mode for selection and
    // enablement.
    const auto order = options.listFirst ? std::array{1U, 0U, 2U} : std::array{0U, 1U, 2U};
    for (const auto i : order) {
      auto button = makeGhostToolbarButton(
          "",
          [onSelect, mode = modes[i]] { onSelect(mode); },
          &outButtons[i]
      );
      button->setGlyph(glyphs[i]);
      button->setGlyphSize(options.glyphSizes[i]);
      button->useForegroundHover();
      button->setTooltip(labels[i]);
      button->setCustomPalette(viewButtonPalette);
      sizeSquareToolbarButton(*button, options.buttonSize);
      viewSelector->addChild(std::move(button));
    }
    if (options.showTrailingDivider)
      viewSelector->addChild(makeColumnMarker(colorSpecFromRole(ColorRole::OutlineVariant)));
    return viewSelector;
  }

  inline void addWindowResizeAreas(
      Flex& root,
      std::array<InputArea*, kWindowResizeHandles.size()>& outAreas,
      InputDispatcher& dispatcher,
      const std::function<xdg_toplevel*()>& toplevel,
      const WaylandConnection& wayland
  ) {
    for (std::size_t i = 0; i < kWindowResizeHandles.size(); ++i) {
      const auto [edge, cursor] = kWindowResizeHandles[i];
      auto area = std::make_unique<InputArea>();
      area->setParticipatesInLayout(false);
      area->setAcceptedButtons(InputArea::buttonMask(BTN_LEFT));
      area->setCursorShape(cursor);
      area->setOnPress(
          [&dispatcher, toplevel, &wayland, edge](const InputArea::PointerData& event) {
            if (event.pressed && event.serial && wayland.seat()) {
              if (auto* handle = toplevel()) {
                dispatcher.cancelPointerCapture();
                xdg_toplevel_resize(handle, wayland.seat(), event.serial, edge);
              }
            }
          }
      );
      outAreas[i] = static_cast<InputArea*>(root.addChild(std::move(area)));
    }
  }

  inline void layoutWindowResizeAreas(
      Renderer& renderer,
      const std::array<InputArea*, kWindowResizeHandles.size()>& areas,
      float width,
      float height
  ) {
    constexpr float corner = kWindowResizeCorner;
    constexpr float inset = kWindowResizeInset;
    const std::array<LayoutRect, kWindowResizeHandles.size()> bounds{{
        {corner, 0.0F, std::max(0.0F, width - 2.0F * corner), inset},
        {corner, height - inset, std::max(0.0F, width - 2.0F * corner), inset},
        {0.0F, corner, inset, std::max(0.0F, height - 2.0F * corner)},
        {width - inset, corner, inset, std::max(0.0F, height - 2.0F * corner)},
        {0.0F, 0.0F, corner, corner},
        {width - corner, 0.0F, corner, corner},
        {0.0F, height - corner, corner, corner},
        {width - corner, height - corner, corner, corner},
    }};
    for (std::size_t i = 0; i < bounds.size(); ++i) {
      if (areas[i] != nullptr)
        areas[i]->arrange(renderer, bounds[i]);
    }
  }

} // namespace filemanager::chrome

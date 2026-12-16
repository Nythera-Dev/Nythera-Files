#include "filemanager/settings/configure_view.h"

#include "filemanager/settings/settings_presentation.h"
#include "filemanager/ui/standard_toggle.h"
#include "filemanager/views/file_view_zoom.h"
#include "ui/controls/button.h"
#include "ui/controls/input.h"
#include "ui/controls/select.h"
#include "ui/controls/slider.h"
#include "ui/controls/stepper.h"
#include "util/string_utils.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <ranges>

namespace filemanager {
  namespace {
    std::string sortLabel(FileDialogSortField field) {
      switch (field) {
      case FileDialogSortField::Name:
        return "Name";
      case FileDialogSortField::Size:
        return "Size";
      case FileDialogSortField::Type:
        return "Type";
      case FileDialogSortField::Modified:
        return "Modified";
      case FileDialogSortField::Created:
        return "Created";
      case FileDialogSortField::Accessed:
        return "Accessed";
      case FileDialogSortField::Location:
        return "Location";
      }
      if (const auto column = metadataSortColumn(field))
        return std::string(kViewColumnLabels[viewColumnIndex(*column)]);
      return {};
    }

    struct Editor {
      const SettingsPageContext& ctx;
      const ConfigureViewContext& target;

      bool modified(std::string_view key) const {
        return ctx.settings.hasPreferenceKey(target.keyPath(key));
      }

      void
      row(Flex& card,
          std::string_view key,
          std::string title,
          std::unique_ptr<Node> control,
          std::string subtitle = {}) const {
        const auto path = target.keyPath(key);
        const bool directoryMode = key == "view_mode";
        const auto legacyMode =
            directoryMode ? target.keyPath("grid_view") : nythera::config::ConfigKeyPath{};
        const bool changed = ctx.settings.hasPreferenceKey(path)
            || (directoryMode && ctx.settings.hasPreferenceKey(legacyMode));
        if (target.inherited && !changed) {
          if (!subtitle.empty())
            subtitle += ' ';
          subtitle += "Inherits the applicable default.";
        }
        addPreferenceRow(
            card,
            ctx,
            {
                .title = std::move(title),
                .subtitle = std::move(subtitle),
                .control = std::move(control),
                .scale = ctx.scale,
                .showReset = changed,
                .onReset = key == "list_column_widths"
                    ? target.resetWidths
                    : std::function<void()>([mutate = ctx.mutate, path, legacyMode, directoryMode] {
                        mutate([&](FileManagerSettings& settings) {
                          if (directoryMode) {
                            const std::array keys{path, legacyMode};
                            return settings.resetKeys(keys);
                          }
                          return settings.reset(path);
                        });
                      }),
            }
        );
      }

      auto setter(auto member) const {
        return [edit = target.edit, member](auto value) {
          edit([member, value](TabViewState& next) {
            next.*member = static_cast<std::remove_reference_t<decltype(next.*member)>>(value);
          });
        };
      }

      std::unique_ptr<Node> choice(
          std::vector<std::string> options,
          std::size_t index,
          std::function<void(std::size_t)> change
      ) const {
        return ui::select({
            .options = std::move(options),
            .selectedIndex = index,
            .fontSize = Style::fontSizeCaption * ctx.scale,
            .controlHeight = Style::controlHeightSm * ctx.scale,
            .width = 160.0F * ctx.scale,
            .onSelectionChanged = [change =
                                       std::move(change)](std::size_t selected, std::string_view) {
              change(selected);
            },
        });
      }

      std::unique_ptr<Node>
      toggle(bool value, std::function<void(bool)> change, bool enabled = true) const {
        return makeStandardToggle(
            {.checked = value, .enabled = enabled, .onChange = std::move(change)}
        );
      }

      std::unique_ptr<Stepper> number(
          int min,
          int max,
          int step,
          int value,
          std::string suffix,
          std::function<void(int)> change
      ) const {
        return ui::stepper({
            .minValue = min,
            .maxValue = max,
            .step = step,
            .value = value,
            .scale = ctx.scale,
            .valueSuffix = std::move(suffix),
            .width = 126.0F * ctx.scale,
            .onValueCommitted = std::move(change),
        });
      }

      std::unique_ptr<Node> columnWidth(ViewColumn column) const {
        constexpr int maxWidth = 10000;
        const int minWidth = column == ViewColumn::Name ? 0 : 32;
        const float scale = ctx.scale;
        const auto start = std::clamp(
            static_cast<int>(std::lround(target.view.widths[column])),
            minWidth,
            maxWidth
        );
        Input* input = nullptr;
        auto field = ui::input({
            .out = &input,
            .value = std::to_string(start),
            .fontSize = Style::fontSizeCaption * scale,
            .controlHeight = Style::controlHeightSm * scale,
            .horizontalPadding = Style::spaceXs * scale,
            .textAlign = TextAlign::Center,
            .width = 64.0F * scale,
            .submitOnFocusLoss = true,
        });
        Slider* slider = nullptr;
        auto track = ui::slider({
            .out = &slider,
            .minValue = static_cast<double>(minWidth),
            .maxValue = static_cast<double>(maxWidth),
            .step = 1.0,
            .value = static_cast<double>(start),
            .trackHeight = Style::sliderTrackHeight * scale,
            .thumbSize = Style::sliderThumbSize * scale,
            .controlHeight = Style::controlHeight * scale,
            .width = Style::sliderDefaultWidth * scale,
            .onValueChanged = [input](double value) {
              input->setInvalid(false);
              input->setValue(std::to_string(std::lround(value)));
            },
        });
        const auto commit = [edit = target.editWidths, column](int value) {
          edit([=](ViewColumns& widths) { widths[column] = static_cast<float>(value); });
        };
        slider->setOnDragEnd([slider, commit, last = slider->value()] mutable {
          const auto value = slider->value();
          if (value != last) {
            last = value;
            commit(static_cast<int>(value));
          }
        });
        input->setOnChange([input](const std::string&) { input->setInvalid(false); });
        input->setOnSubmit([slider, input, commit, minWidth](const std::string& text) {
          const auto trimmed = StringUtils::trimRightView(StringUtils::trimLeftView(text));
          int value = 0;
          const auto [end, error] =
              std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), value);
          if (error != std::errc{}
              || end != trimmed.data() + trimmed.size()
              || value < minWidth
              || value > maxWidth) {
            input->setInvalid(true);
            return;
          }
          const bool changed = slider->value() != value;
          slider->setValue(value);
          input->setValue(std::to_string(value));
          input->setInvalid(false);
          if (changed)
            commit(value);
        });
        return ui::row(
            {.align = FlexAlign::Center, .gap = Style::spaceSm * scale},
            std::move(track),
            std::move(field),
            ui::label(
                {.text = "px",
                 .fontSize = Style::fontSizeCaption * scale,
                 .color = colorSpecFromRole(ColorRole::OnSurfaceVariant)}
            )
        );
      }

      std::unique_ptr<Node>
      moveButton(ViewColumn column, std::size_t to, bool up, bool enabled) const {
        return ui::button({
            .glyph = up ? "arrow-up" : "arrow-down",
            .enabled = enabled,
            .variant = ButtonVariant::Ghost,
            .tooltip = up ? "Move column up" : "Move column down",
            .minHeight = Style::controlHeightSm * ctx.scale,
            .padding = Style::spaceXs * ctx.scale,
            .onClick = [edit = target.edit,
                        column,
                        to] { edit([=](TabViewState& next) { next.columns.move(column, to); }); },
            .configure = &Button::useForegroundHover,
        });
      }
    };
  } // namespace

  void buildConfigureView(
      Flex& parent,
      const SettingsPageContext& ctx,
      const ConfigureViewContext& target,
      std::string_view title
  ) {
    const Editor ui{ctx, target};
    const auto& view = target.view;
    constexpr std::array viewKeys{
        "grid_view",
        "sort_field",
        "sort_descending",
        "folders_first",
        "hidden_last",
        "list_view_scale",
        "grid_view_scale"
    };
    const bool anyViewModified = target.extraViewModified
        || (target.includeColumnView && ui.modified("view_mode"))
        || (target.includeShowHidden && ui.modified("show_hidden"))
        || std::ranges::any_of(viewKeys, [&](auto key) { return ui.modified(key); });
    if (!ctx.modifiedOnly || anyViewModified) {
      auto& card = *addPreferenceCard(parent, title, "layout-grid", ctx.scale, ctx.cards);
      if (target.includeColumnView) {
        ui.row(
            card,
            "view_mode",
            "Default view",
            ui.choice(
                {"List", "Grid", "Column"},
                static_cast<std::size_t>(view.mode()),
                [edit = target.edit](std::size_t selected) {
                  edit([mode = static_cast<BrowseViewMode>(selected)](TabViewState& next) {
                    next.setMode(mode);
                  });
                }
            )
        );
      } else {
        ui.row(
            card,
            "grid_view",
            "Default view",
            ui.choice({"List", "Grid"}, view.gridMode, ui.setter(&TabViewState::gridMode))
        );
      }
      std::vector<std::string> sorts;
      std::ranges::transform(target.sortFields, std::back_inserter(sorts), sortLabel);
      const auto selected = std::ranges::find(target.sortFields, view.sortField);
      ui.row(
          card,
          "sort_field",
          "Sort by",
          ui.choice(
              std::move(sorts),
              static_cast<std::size_t>(selected - target.sortFields.begin()),
              [fields = target.sortFields,
               set = ui.setter(&TabViewState::sortField)](std::size_t index) {
                set(fields.at(index));
              }
          )
      );
      ui.row(
          card,
          "sort_descending",
          "Sort direction",
          ui.choice(
              {"Ascending", "Descending"},
              view.sortOrder == FileDialogSortOrder::Descending,
              [set = ui.setter(&TabViewState::sortOrder)](std::size_t index) {
                set(index == 0 ? FileDialogSortOrder::Ascending : FileDialogSortOrder::Descending);
              }
          )
      );
      ui.row(
          card,
          "folders_first",
          "Folders first",
          ui.toggle(view.foldersFirst, ui.setter(&TabViewState::foldersFirst))
      );
      ui.row(
          card,
          "hidden_last",
          "Hidden items last",
          ui.toggle(view.hiddenLast, ui.setter(&TabViewState::hiddenLast))
      );
      if (target.includeShowHidden) {
        ui.row(
            card,
            "show_hidden",
            "Show hidden items",
            ui.toggle(view.showHidden, ui.setter(&TabViewState::showHidden))
        );
      }
      const auto scale = [&](std::string_view key,
                             std::string label,
                             float TabViewState::* member) {
        ui.row(
            card,
            key,
            std::move(label),
            ui.number(
                static_cast<int>(std::lround(view_zoom::kMinScale * 100.0F)),
                static_cast<int>(std::lround(view_zoom::kMaxScale * 100.0F)),
                5,
                static_cast<int>(std::lround(view_zoom::clamp(view.*member) * 100.0F)),
                "%",
                [set = ui.setter(member)](int value) { set(static_cast<float>(value) / 100.0F); }
            )
        );
      };
      scale("list_view_scale", "List scale", &TabViewState::viewScale);
      scale("grid_view_scale", "Grid scale", &TabViewState::gridScale);
      if (target.appendViewRows)
        target.appendViewRows(card);
    }

    const bool layoutModified = ui.modified("list_column_layout");
    const bool widthsModified = ui.modified("list_column_widths");
    if (ctx.modifiedOnly && !layoutModified && !widthsModified && !ui.modified("list_side_padding"))
      return;
    auto& card = *addPreferenceCard(parent, "List Columns", "columns", ctx.scale, ctx.cards);
    if (!ctx.modifiedOnly || layoutModified) {
      ui.row(
          card,
          "list_column_layout",
          "Enabled columns",
          nullptr,
          "Use the arrows to reorder enabled columns."
      );
      const auto displayed = view.columns.displayed();
      const auto appendColumn = [&](Flex& section,
                                    ViewColumn column,
                                    std::optional<std::size_t> position) {
        const auto index = viewColumnIndex(column);
        auto controls = ::ui::row({.align = FlexAlign::Center, .gap = Style::spaceXs * ctx.scale});
        if (position) {
          const auto pos = *position;
          controls->addChild(ui.moveButton(column, pos > 0 ? pos - 1 : 0, true, pos > 0));
          controls->addChild(ui.moveButton(column, pos + 1, false, pos + 1 < displayed.size()));
        }
        controls->addChild(makeStandardToggle({
            .checked = position.has_value(),
            .enabled = column != ViewColumn::Name,
            .size = StandardToggleSize::Compact,
            .onChange =
                [edit = target.edit, index](bool checked) {
                  edit([=](TabViewState& next) { next.columns.visible[index] = checked; });
                },
            .tabFocusKey = "list-column:" + std::to_string(index),
        }));
        (void)::ui::makeSettingsRow(
            section,
            {.title = std::string(target.columnLabels[index]),
             .control = std::move(controls),
             .scale = ctx.scale,
             .titleWeight = position ? FontWeight::Bold : FontWeight::Normal,
             .justify = FlexJustify::SpaceBetween,
             .labelIndent = position ? 1.0F : 2.0F * Style::spaceLg,
             .controlsGap = Style::spaceSm,
             .rowGap = Style::spaceXs,
             .paddingV = 2.0F,
             .minHeight = Style::controlHeight}
        );
      };

      for (std::size_t i = 0; i < displayed.size(); ++i)
        if (std::ranges::contains(target.availableColumns, displayed[i]))
          appendColumn(card, displayed[i], i);

      card.addChild(
          ::ui::separator(
              {.color = colorSpecFromRole(ColorRole::OutlineVariant),
               .spacing = Style::spaceXs * ctx.scale,
               .orientation = SeparatorOrientation::HorizontalRule}
          )
      );
      card.addChild(
          ::ui::label(
              {.text = "Available columns",
               .fontSize = Style::fontSizeBody * ctx.scale,
               .fontWeight = FontWeight::Bold,
               .color = colorSpecFromRole(ColorRole::OnSurface)}
          )
      );

      const auto appendCategory = [&](const ColumnGroup& group) {
        const auto belongs = [&](ViewColumn column) {
          return column >= group.first
              && column <= group.last
              && !view.columns.visible[viewColumnIndex(column)];
        };
        if (std::ranges::none_of(target.availableColumns, belongs))
          return;

        auto category = makeExpandableSettingsCategory(group.label, ctx.scale);
        auto* toggle = category.toggle.get();
        auto* content = category.content.get();
        toggle->setFontSize(Style::fontSizeBody * ctx.scale);
        toggle->inputArea()->setTabFocusKey("list-column-category:" + std::string(group.label));
        auto* expanded = ctx.expandedColumnCategories;
        ExpandableSettingsCategory::setExpanded(
            *toggle,
            *content,
            expanded && expanded->contains(group.label)
        );
        toggle->setOnClick([toggle, content, expanded, label = group.label] {
          const bool open = !content->visible();
          if (expanded) {
            if (open)
              expanded->insert(label);
            else
              expanded->erase(label);
          }
          ExpandableSettingsCategory::setExpanded(*toggle, *content, open);
        });
        for (auto column : target.availableColumns)
          if (belongs(column))
            appendColumn(*content, column, std::nullopt);
        card.addChild(std::move(category.toggle));
        card.addChild(std::move(category.content));
      };
      appendCategory({"General", ViewColumn::Name, ViewColumn::MimeType});
      for (const auto& group : kMetadataColumnGroups)
        appendCategory(group);
    }
    ui.row(
        card,
        "list_side_padding",
        "Side padding",
        ui.number(
            0,
            48,
            1,
            static_cast<int>(std::lround(view.sidePadding)),
            " px",
            ui.setter(&TabViewState::sidePadding)
        )
    );
    const bool custom = !sameViewField(view.widths, ViewColumns{});
    ui.row(
        card,
        "list_column_widths",
        "Column widths",
        ui.choice(
            {"Automatic", "Custom"},
            custom,
            [edit = target.editWidths, reset = target.resetWidths](std::size_t index) {
              if (index == 0 && reset) {
                reset();
                return;
              }
              edit([=](ViewColumns& widths) {
                widths = ViewColumns{};
                if (index == 1)
                  widths[ViewColumn::Name] = 240.0F;
              });
            }
        ),
        "Automatic widths stretch Name and use standard widths for the other columns."
    );
    if (custom && (!ctx.modifiedOnly || widthsModified)) {
      for (auto column : view.columns.displayed()) {
        if (!std::ranges::contains(target.availableColumns, column))
          continue;
        addPreferenceRow(
            card,
            ctx,
            {.title = std::string(target.columnLabels[viewColumnIndex(column)]),
             .subtitle = column == ViewColumn::Name ? "0 lets Name stretch to fill the list." : "",
             .control = ui.columnWidth(column),
             .scale = ctx.scale},
            1.F,
            widthsModified
        );
      }
    }
  }
} // namespace filemanager

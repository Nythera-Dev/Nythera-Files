#include "filemanager/config/inherited_preferences.h"
#include "filemanager/settings/settings_pages.h"
#include "filemanager/settings/settings_presentation.h"
#include "ui/builders.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "ui/controls/keybind_recorder.h"
#include "ui/controls/label.h"
#include "ui/controls/select.h"
#include "ui/controls/separator.h"
#include "ui/style.h"
#include "util/string_utils.h"

#include <algorithm>
#include <array>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace filemanager {

  namespace {
    class ShortcutTableRow final : public Flex {
    public:
      ShortcutTableRow(float scale, float resetWidth)
          : m_maxBindingWidth(150.0F * scale), m_resetWidth(resetWidth) {
        setAlign(FlexAlign::Center);
        setGap(Style::spaceSm * scale);
      }

      void addBindingColumn(std::size_t index, std::unique_ptr<Flex> column) {
        column->setMinWidth(m_maxBindingWidth);
        column->setMaxWidth(m_maxBindingWidth);
        m_columns.at(index) = column.get();
        addChild(std::move(column));
      }

    protected:
      LayoutSize doMeasure(Renderer& renderer, const LayoutConstraints& constraints) override {
        if (constraints.hasMaxWidth)
          sizeBindingColumns(constraints.maxWidth);
        return Flex::doMeasure(renderer, constraints);
      }

      void doArrange(Renderer& renderer, const LayoutRect& rect) override {
        sizeBindingColumns(rect.width);
        Flex::doArrange(renderer, rect);
      }

    private:
      void sizeBindingColumns(float width) {
        const float available = width - 3.0F * gap() - m_resetWidth;
        // Keep the existing proportions on narrow windows and give extra width to Action.
        const float bindingWidth = std::clamp(available / 3.5F, 1.0F, m_maxBindingWidth);
        for (auto* column : m_columns) {
          column->setMinWidth(bindingWidth);
          column->setMaxWidth(bindingWidth);
        }
      }

      float m_maxBindingWidth;
      float m_resetWidth;
      std::array<Flex*, 2> m_columns{};
    };
  } // namespace

  void buildShortcutsSettingsPage(Flex& parent, const SettingsPageContext& ctx) {
    auto* editingCard = addPreferenceCard(parent, "Text Editing Shortcuts", "keyboard", ctx);

    const auto override = ctx.settings.readlineShortcutsOverride();
    const bool shellDefault = ctx.settings.inheritedPreferences().config().readlineShortcuts;
    std::vector<std::string> options{
        std::string("Inherit from Shell (") + (shellDefault ? "enabled" : "disabled") + ")",
        "Enabled",
        "Disabled",
    };
    const std::size_t selectedIndex = !override ? 0 : (*override ? 1 : 2);

    addPreferenceRow(
        *editingCard,
        ctx,
        {
            .title = "Readline shortcuts in text inputs",
            .subtitle = "Enable Emacs/Readline editing keys (Ctrl+A, Ctrl+E, Ctrl+K, Ctrl+W) in "
                        "path and search "
                        "inputs.",
            .control = ui::select({
                .options = std::move(options),
                .selectedIndex = selectedIndex,
                .fontSize = Style::fontSizeCaption * ctx.scale,
                .controlHeight = Style::controlHeightSm * ctx.scale,
                .width = 220.0F * ctx.scale,
                .onSelectionChanged =
                    [mutate = ctx.mutate](std::size_t index, std::string_view) {
                      std::optional<bool> next;
                      if (index == 1)
                        next = true;
                      else if (index == 2)
                        next = false;
                      mutate([next](FileManagerSettings& settings) {
                        return settings.setReadlineShortcuts(next);
                      });
                    },
            }),
            .scale = ctx.scale,
            .showReset = override.has_value(),
            .onReset = [mutate = ctx.mutate] {
              mutate([](FileManagerSettings& settings) {
                return settings.reset({"files", "readline_shortcuts"});
              });
            },
        }
    );

    if (!ctx.shortcutEditor)
      return;
    auto& state = *ctx.shortcutEditor;
    const auto& overrides = ctx.settings.shortcutOverrides();
    if (ctx.modifiedOnly && overrides.empty())
      return;

    auto* card = addPreferenceCard(parent, "Application Shortcuts", "keyboard", ctx);
    const auto button =
        [scale = ctx.scale](std::string text, std::function<void()> action, bool enabled = true) {
          return ui::button({
              .text = std::move(text),
              .fontSize = Style::fontSizeCaption * scale,
              .controlHeight = Style::controlHeightSm * scale,
              .enabled = enabled,
              .onClick = std::move(action),
          });
        };
    auto toolbar = ui::row({.gap = Style::spaceSm * ctx.scale});
    toolbar->addChild(button("Import…", [choose = ctx.chooseFile, mutate = ctx.mutate] {
      choose(
          {.extensions = {"toml"}, .title = "Import Shortcuts (Replaces Current Assignments)"},
          [mutate](auto path) {
            mutate([&path](FileManagerSettings& settings) {
              return settings.importShortcuts(path);
            });
          }
      );
    }));
    toolbar->addChild(button(
        "Export…",
        [choose = ctx.chooseFile, status = ctx.showStatus, &settings = ctx.settings] {
          choose(
              {.mode = FileDialogMode::Save,
               .extensions = {"toml"},
               .defaultFilename = "nythera-files-shortcuts.toml",
               .title = "Export Shortcuts"},
              [status, &settings](const auto& path) {
                std::string error;
                const bool ok = settings.exportShortcuts(path, error);
                status(ok ? "Shortcuts exported" : std::move(error), !ok);
              }
          );
        }
    ));
    toolbar->addChild(button(
        "Restore All Shortcuts",
        [mutate = ctx.mutate] {
          mutate([](FileManagerSettings& settings) { return settings.resetShortcuts({}); });
        },
        !overrides.empty()
    ));
    card->addChild(std::move(toolbar));

    const float iconWidth = 24.0F * ctx.scale;
    const auto tableRow = [scale = ctx.scale] {
      return ui::row({.align = FlexAlign::Center, .gap = Style::spaceSm * scale});
    };
    const auto actionCell = [scale = ctx.scale, iconWidth](std::string text, bool heading = false) {
      return ui::row(
          {.align = FlexAlign::Center,
           .flexGrow = 1.0F,
           .configure = [inset = Style::spaceXs * scale, indent = heading ? 0.0F : iconWidth](
                            Flex& cell
                        ) { cell.setPadding(0.0F, inset, 0.0F, inset + indent); }},
          ui::label(
              {.text = std::move(text),
               .fontSize = (heading ? Style::fontSizeBody : Style::fontSizeCaption) * scale,
               .fontWeight = heading ? FontWeight::Bold : FontWeight::Normal,
               .color =
                   colorSpecFromRole(heading ? ColorRole::OnSurfaceVariant : ColorRole::OnSurface),
               .maxLines = 1,
               .ellipsize = TextEllipsize::End,
               .flexGrow = 1.0F}
          )
      );
    };
    const auto iconButton = [scale = ctx.scale, iconWidth](
                                std::string glyph,
                                std::string tooltip,
                                std::string focusKey,
                                std::function<void()> action
                            ) {
      return ui::button({
          .glyph = std::move(glyph),
          .glyphSize = 14.0F * scale,
          .controlHeight = iconWidth,
          .variant = ButtonVariant::Ghost,
          .tooltip = std::move(tooltip),
          .minWidth = iconWidth,
          .maxWidth = iconWidth,
          .padding = 0.0F,
          .onClick = std::move(action),
          .configure = [key = std::move(focusKey)](Button& icon) {
            icon.inputArea()->setTabFocusKey(key);
          },
      });
    };

    struct FilterRow {
      Flex* row;
      std::string text;
    };
    struct Group {
      Flex* header;
      Flex* body;
      Button* toggle;
      std::string title;
      std::vector<FilterRow> rows;
    };
    auto groups = std::make_shared<std::vector<Group>>();
    const auto searchCollapsed = std::make_shared<std::set<std::string>>();
    const auto filter = [groups, &state, searchCollapsed] {
      const auto query = StringUtils::toLower(StringUtils::trim(state.query));
      for (auto& group : *groups) {
        bool any = false;
        for (auto& row : group.rows) {
          const bool match = row.text.contains(query);
          row.row->setVisible(match);
          row.row->setParticipatesInLayout(match);
          any |= match;
        }
        const bool open = any
            && (query.empty() ? state.expanded[group.title]
                              : !searchCollapsed->contains(group.title));
        group.header->setVisible(any);
        group.header->setParticipatesInLayout(any);
        ExpandableSettingsCategory::setExpanded(*group.toggle, *group.body, open);
      }
    };
    card->addChild(
        ui::input({
            .value = state.query,
            .placeholder = "Search actions or bindings",
            .clearButtonEnabled = true,
            .onChange =
                [&state, filter, searchCollapsed](const std::string& value) {
                  searchCollapsed->clear();
                  state.query = value;
                  filter();
                },
            .configure = [](Input& input) { input.inputArea()->setTabFocusKey("shortcut-search"); },
        })
    );

    auto table = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceXs * ctx.scale});
    auto headings = std::make_unique<ShortcutTableRow>(ctx.scale, iconWidth);
    headings->addChild(actionCell("Action", true));
    headings->addChild(ui::row({.minWidth = iconWidth, .maxWidth = iconWidth}));
    constexpr std::array titles{"Primary", "Alternative"};
    for (std::size_t i = 0; i < titles.size(); ++i) {
      headings->addBindingColumn(
          i,
          ui::row(
              {.align = FlexAlign::Center,
               .justify = FlexJustify::End,
               .paddingH = Style::spaceSm * ctx.scale},
              ui::label(
                  {.text = titles[i],
                   .fontSize = Style::fontSizeBody * ctx.scale,
                   .fontWeight = FontWeight::Bold,
                   .color = colorSpecFromRole(ColorRole::OnSurfaceVariant)}
              )
          )
      );
    }
    table->addChild(
        ui::column(
            {.align = FlexAlign::Stretch},
            std::move(headings),
            ui::separator(
                {.color = colorSpecFromRole(ColorRole::OutlineVariant),
                 .spacing = 0.0F,
                 .orientation = SeparatorOrientation::HorizontalRule}
            )
        )
    );
    auto* tableBody = static_cast<Flex*>(card->addChild(std::move(table)));

    for (const auto& action : ctx.settings.shortcutActions()) {
      const bool overridden = overrides.contains(action.id);
      if (ctx.modifiedOnly && !overridden)
        continue;
      auto group = std::ranges::find(*groups, action.category, &Group::title);
      if (group == groups->end()) {
        const std::string category(action.category);
        auto header = tableRow();
        auto expandable = makeExpandableSettingsCategory(category, ctx.scale);
        auto* toggle = expandable.toggle.get();
        toggle->setOnClick([&state, category, filter, searchCollapsed] {
          if (StringUtils::trim(state.query).empty())
            state.expanded[category] = !state.expanded[category];
          else if (!searchCollapsed->erase(category))
            searchCollapsed->insert(category);
          filter();
        });
        header->addChild(std::move(expandable.toggle));
        const bool changed =
            std::ranges::any_of(ctx.settings.shortcutActions(), [&](const auto& other) {
              return other.category == category && overrides.contains(other.id);
            });
        if (changed) {
          header->addChild(iconButton(
              "restore",
              "Restore " + category + " shortcuts",
              "shortcut-category-reset-" + category,
              [mutate = ctx.mutate, category] {
                mutate([&](FileManagerSettings& settings) {
                  return settings.resetShortcuts(category);
                });
              }
          ));
        }
        groups->push_back({header.get(), expandable.content.get(), toggle, category, {}});
        group = std::prev(groups->end());
        tableBody->addChild(std::move(header));
        tableBody->addChild(std::move(expandable.content));
      }

      auto row = ui::column({.align = FlexAlign::Stretch, .gap = Style::spaceXs * ctx.scale});
      auto cells = std::make_unique<ShortcutTableRow>(ctx.scale, iconWidth);
      cells->addChild(actionCell(action.label));
      if (overridden) {
        cells->addChild(iconButton(
            "restore",
            "Restore " + action.label + " defaults",
            "shortcut-action-reset-" + action.id,
            [id = action.id, mutate = ctx.mutate] {
              mutate([&](FileManagerSettings& settings) {
                return settings.resetShortcuts({}, id);
              });
            }
        ));
      } else {
        cells->addChild(ui::row({.minWidth = iconWidth, .maxWidth = iconWidth}));
      }
      const auto& keys = shortcuts::effective(action, overrides);
      std::string terms = action.label + " " + action.id + " " + group->title;
      for (std::size_t i = 0; i < keys.size(); ++i) {
        auto recorder = std::make_unique<KeybindRecorder>();
        recorder->setScale(ctx.scale);
        recorder->setChord(keys[i]);
        recorder->setModifierPolicy(ModifierPolicy::Optional);
        recorder->setUnsetPlaceholder("Unbound");
        recorder->setRecordingPlaceholder("Press a key");
        recorder->setTabFocusKey("shortcut-" + action.id + "-" + std::to_string(i));
        const shortcuts::Slot slot{action.id, i};
        if (keys[i])
          terms += " " + keyChordDisplayLabel(*keys[i]) + " " + keyChordToString(*keys[i]);
        recorder->setOnCommit([slot,
                               &state,
                               rebuild = ctx.rebuild,
                               mutate = ctx.mutate,
                               &settings = ctx.settings](KeyChord chord) {
          chord = shortcuts::normalize(chord);
          if (shortcuts::valid(chord)
              && !shortcuts::conflicts(
                      settings.shortcutActions(),
                      settings.shortcutOverrides(),
                      slot,
                      chord
              )
                      .empty()) {
            state.pending = std::pair{slot, chord};
            rebuild();
            return;
          }
          state.pending.reset();
          mutate([&](FileManagerSettings& prefs) { return prefs.setShortcut(slot, chord); });
        });
        if (keys[i]) {
          auto clear = iconButton(
              "x",
              i == 0 ? "Clear primary binding" : "Clear alternative binding",
              "shortcut-clear-" + action.id + "-" + std::to_string(i),
              [slot, &state, mutate = ctx.mutate] {
                state.pending.reset();
                mutate([&](FileManagerSettings& settings) {
                  return settings.setShortcut(slot, std::nullopt);
                });
              }
          );
          // Keep the clear target inside the recorder frame and above its full-width capture area.
          clear->setZIndex(2);
          recorder->addChild(std::move(clear));
        }
        cells->addBindingColumn(i, std::move(recorder));
      }
      row->addChild(std::move(cells));
      if (state.pending && state.pending->first.id == action.id) {
        const auto [slot, chord] = *state.pending;
        const auto collisions =
            shortcuts::conflicts(ctx.settings.shortcutActions(), overrides, slot, chord);
        std::string message = keyChordDisplayLabel(chord) + " is assigned to ";
        for (std::size_t i = 0; i < collisions.size(); ++i) {
          const auto found = std::ranges::find(
              ctx.settings.shortcutActions(),
              collisions[i].id,
              &shortcuts::Definition::id
          );
          if (i)
            message += ", ";
          message +=
              found == ctx.settings.shortcutActions().end() ? collisions[i].id : found->label;
          message += collisions[i].index == 0 ? " (primary)" : " (alternative)";
        }
        auto conflictButtons = ui::row({.gap = Style::spaceSm * ctx.scale});
        conflictButtons->addChild(button("Reassign", [slot, chord, &state, mutate = ctx.mutate] {
          state.pending.reset();
          mutate([&](FileManagerSettings& settings) {
            return settings.setShortcut(slot, chord, true);
          });
        }));
        conflictButtons->addChild(button("Cancel", [&state, rebuild = ctx.rebuild] {
          state.pending.reset();
          rebuild();
        }));
        addPreferenceRow(
            *row,
            ctx,
            {.title = std::move(message),
             .control = std::move(conflictButtons),
             .scale = ctx.scale},
            0.0F,
            true
        );
      }

      group->rows.push_back({row.get(), StringUtils::toLower(terms)});
      group->body->addChild(std::move(row));
    }
    filter();
  }

} // namespace filemanager

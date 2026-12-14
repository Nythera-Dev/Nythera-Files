#include "filemanager/search/fzf_search.h"
#include "filemanager/search/search_scope.h"
#include "filemanager/settings/configure_view.h"
#include "filemanager/settings/preference_rows.h"
#include "filemanager/settings/settings_pages.h"
#include "filemanager/settings/settings_presentation.h"
#include "filemanager/views/view_columns.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/list_editor.h"
#include "ui/style.h"

#include <algorithm>
#include <array>
#include <format>
#include <vector>

namespace filemanager {

  void buildSearchSettingsPage(Flex& parent, const SettingsPageContext& ctx) {
    const auto& searchSettings = ctx.settings.searchSettings();

    // 1. Search Defaults
    const bool showDefaultsCard = !ctx.modifiedOnly
        || ctx.settings.hasPreferenceKey({"files", "search_default_scope"})
        || ctx.settings.hasPreferenceKey({"files", "search_default_custom_scope"})
        || ctx.settings.hasPreferenceKey({"files", "search_default_mode"})
        || ctx.settings.hasPreferenceKey({"files", "fzf_search"});
    if (showDefaultsCard) {
      auto& defaultsCard = *addPreferenceCard(parent, "Search Defaults", "search", ctx);
      std::vector<std::string> scopeLabels;
      scopeLabels.reserve(kSearchScopeLabels.size());
      for (const auto label : kSearchScopeLabels)
        scopeLabels.emplace_back(label);
      choicePreference(
          defaultsCard,
          ctx,
          "Default search scope",
          "Initial scope selected when opening Search in a folder.",
          {"files", "search_default_scope"},
          scopeLabels,
          {SearchScope::Recursive,
           SearchScope::Folder,
           SearchScope::Home,
           SearchScope::Local,
           SearchScope::All,
           SearchScope::Custom},
          ctx.settings.searchDefaultScope(),
          &FileManagerSettings::setSearchDefaultScope
      );

      if (ctx.settings.searchDefaultScope() == SearchScope::Custom
          || ctx.settings.hasPreferenceKey({"files", "search_default_custom_scope"})) {
        const auto currentCustom = ctx.settings.searchDefaultCustomScope();
        if (searchSettings.profiles.empty()) {
          preferenceRow(
              defaultsCard,
              ctx,
              "Default custom scope",
              "Create a custom search scope below to use it as the default.",
              {"files", "search_default_custom_scope"},
              ui::label({
                  .text = currentCustom.empty() ? "No custom scopes" : currentCustom,
                  .fontSize = Style::fontSizeCaption * ctx.scale,
                  .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              })
          );
        } else {
          std::vector<std::string> profileNames;
          profileNames.reserve(searchSettings.profiles.size());
          for (const auto& profile : searchSettings.profiles)
            profileNames.push_back(profile.name);
          const auto found = std::ranges::find(profileNames, currentCustom);
          const std::size_t selected = found != profileNames.end()
              ? static_cast<std::size_t>(found - profileNames.begin())
              : 0;
          preferenceRow(
              defaultsCard,
              ctx,
              "Default custom scope",
              "Saved custom scope selected when opening Search with Custom scopes as default.",
              {"files", "search_default_custom_scope"},
              ui::select({
                  .options = std::move(profileNames),
                  .selectedIndex = selected,
                  .fontSize = Style::fontSizeCaption * ctx.scale,
                  .controlHeight = Style::controlHeightSm * ctx.scale,
                  .width = 195.F * ctx.scale,
                  .onSelectionChanged = [mutate = ctx.mutate](std::size_t, std::string_view label) {
                    mutate([name = std::string(label)](FileManagerSettings& settings) {
                      return settings.setSearchDefaultCustomScope(name);
                    });
                  },
              })
          );
        }
      }

      std::vector<std::string> modeLabels;
      modeLabels.reserve(kSearchModeLabels.size());
      for (const auto label : kSearchModeLabels)
        modeLabels.emplace_back(label);
      choicePreference(
          defaultsCard,
          ctx,
          "Default matching mode",
          "Matching strategy used when fzf search starts without an explicit prefix operator.",
          {"files", "search_default_mode"},
          modeLabels,
          {SearchMode::Contiguous,
           SearchMode::Fuzzy,
           SearchMode::StartsWith,
           SearchMode::EndsWith,
           SearchMode::Exclude,
           SearchMode::Exact,
           SearchMode::None},
          ctx.settings.searchDefaultMode(),
          &FileManagerSettings::setSearchDefaultMode
      );
      togglePreference(
          defaultsCard,
          ctx,
          "Enable fzf matching",
          "Use fzf for fast interactive filtering and ranked search results when installed.",
          {"files", "fzf_search"},
          ctx.settings.fzfSearchEnabled(),
          &FileManagerSettings::setFzfSearchEnabled
      );
    }

    // 2. Global Search
    const bool showGlobalCard = !ctx.modifiedOnly
        || ctx.settings.hasPreferenceKey({"files", "search_global_include_system"})
        || ctx.settings.hasPreferenceKey({"files", "search_global_include_internal"})
        || ctx.settings.hasPreferenceKey({"files", "search_global_include_removable"})
        || ctx.settings.hasPreferenceKey({"files", "search_global_include_network"});
    if (showGlobalCard) {
      auto& globalCard = *addPreferenceCard(parent, "Global Search", "world", ctx);
      togglePreference(
          globalCard,
          ctx,
          "Include root and system paths",
          "Include the root filesystem (/) when searching Local drives or All drives.",
          {"files", "search_global_include_system"},
          ctx.settings.searchGlobalIncludeSystem(),
          &FileManagerSettings::setSearchGlobalIncludeSystem
      );
      togglePreference(
          globalCard,
          ctx,
          "Include mounted internal filesystems",
          "Include mounted internal partitions when searching Local drives or All drives.",
          {"files", "search_global_include_internal"},
          ctx.settings.searchGlobalIncludeInternal(),
          &FileManagerSettings::setSearchGlobalIncludeInternal
      );
      togglePreference(
          globalCard,
          ctx,
          "Include mounted removable filesystems",
          "Include mounted USB drives, SD cards, and optical media when searching Local drives or "
          "All drives.",
          {"files", "search_global_include_removable"},
          ctx.settings.searchGlobalIncludeRemovable(),
          &FileManagerSettings::setSearchGlobalIncludeRemovable
      );
      togglePreference(
          globalCard,
          ctx,
          "Include mounted network filesystems",
          "Include mounted SMB, NFS, SSHFS, and GVfs network locations when searching All drives.",
          {"files", "search_global_include_network"},
          ctx.settings.searchGlobalIncludeNetwork(),
          &FileManagerSettings::setSearchGlobalIncludeNetwork
      );
    }

    // 3. Global Search Exclusions
    auto* exclusionsCard = addPreferenceCard(parent, "Global Search Exclusions", "filter-off", ctx);
    if (!ctx.modifiedOnly || !searchSettings.exclusions.empty()) {
      exclusionsCard->addChild(
          ui::label({
              .text = "Absolute paths excluded from all searches and custom search scopes.",
              .fontSize = Style::fontSizeCaption * ctx.scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              .maxLines = 0,
          })
      );

      std::vector<std::string> exclusionItems;
      exclusionItems.reserve(searchSettings.exclusions.size());
      for (const auto& path : searchSettings.exclusions)
        exclusionItems.push_back(path.string());

      auto editor = std::make_unique<ListEditor>();
      editor->setScale(ctx.scale);
      editor->setAddPlaceholder("/path/to/exclude");
      editor->setItems(exclusionItems);
      editor->setOnAddRequested([mutateSearch = ctx.mutateSearch,
                                 showStatus = ctx.showStatus,
                                 exclusions = searchSettings.exclusions](const std::string& text) {
        if (!validSearchLocation(text)) {
          if (showStatus)
            showStatus("Excluded paths must be non-empty absolute paths.", true);
          return;
        }
        auto next = exclusions;
        std::filesystem::path candidate(text);
        if (std::ranges::contains(next, candidate)) {
          if (showStatus)
            showStatus("That path is already in global exclusions.", false);
          return;
        }
        next.push_back(std::move(candidate));
        mutateSearch([next = std::move(next)](FileManagerSettings& settings) {
          return settings.saveSearchExclusions(next);
        });
      });
      editor->setOnRemoveRequested([mutateSearch = ctx.mutateSearch,
                                    exclusions = searchSettings.exclusions](std::size_t index) {
        if (index >= exclusions.size())
          return;
        auto next = exclusions;
        next.erase(next.begin() + static_cast<std::ptrdiff_t>(index));
        mutateSearch([next = std::move(next)](FileManagerSettings& settings) {
          return settings.saveSearchExclusions(next);
        });
      });
      exclusionsCard->addChild(std::move(editor));

      if (!searchSettings.exclusions.empty()) {
        addPreferenceRow(
            *exclusionsCard,
            ctx,
            {
                .title = "Clear global exclusions",
                .subtitle = "Remove all globally excluded search paths.",
                .control = ui::button({
                    .text = "Clear Exclusions",
                    .fontSize = Style::fontSizeCaption * ctx.scale,
                    .variant = ButtonVariant::Default,
                    .minHeight = Style::controlHeightSm * ctx.scale,
                    .paddingV = Style::spaceXs * ctx.scale,
                    .paddingH = Style::spaceSm * ctx.scale,
                    .radius = Style::scaledRadiusSm(ctx.scale),
                    .onClick =
                        [mutateSearch = ctx.mutateSearch] {
                          mutateSearch([](FileManagerSettings& settings) {
                            return settings.saveSearchExclusions({});
                          });
                        },
                }),
                .scale = ctx.scale,
            },
            0.F,
            true
        );
      }
    }

    // 4. Custom Search Scopes
    auto* profilesCard = addPreferenceCard(parent, "Custom Search Scopes", "folder-search", ctx);
    addPreferenceRow(
        *profilesCard,
        ctx,
        {
            .title = "Named search scopes",
            .subtitle = "Configure custom included paths, per-scope exclusions, and root "
                        "cross-mount options.",
            .control = ui::row(
                {.align = FlexAlign::Center, .gap = Style::spaceXs * ctx.scale},
                ui::button({
                    .text = "New Scope…",
                    .fontSize = Style::fontSizeCaption * ctx.scale,
                    .variant = ButtonVariant::Default,
                    .minHeight = Style::controlHeightSm * ctx.scale,
                    .paddingV = Style::spaceXs * ctx.scale,
                    .paddingH = Style::spaceSm * ctx.scale,
                    .radius = Style::scaledRadiusSm(ctx.scale),
                    .onClick =
                        [edit = ctx.editCustomSearch] {
                          if (edit)
                            edit(std::nullopt);
                        },
                }),
                ui::button({
                    .text = "Manage Scopes…",
                    .fontSize = Style::fontSizeCaption * ctx.scale,
                    .variant = ButtonVariant::Default,
                    .minHeight = Style::controlHeightSm * ctx.scale,
                    .paddingV = Style::spaceXs * ctx.scale,
                    .paddingH = Style::spaceSm * ctx.scale,
                    .radius = Style::scaledRadiusSm(ctx.scale),
                    .onClick =
                        [manage = ctx.manageCustomSearches] {
                          if (manage)
                            manage();
                        },
                })
            ),
            .scale = ctx.scale,
        },
        0.F,
        !searchSettings.profiles.empty()
    );

    if (!ctx.modifiedOnly || !searchSettings.profiles.empty()) {
      if (searchSettings.profiles.empty()) {
        profilesCard->addChild(
            ui::label({
                .text = "No custom search scopes defined.",
                .fontSize = Style::fontSizeCaption * ctx.scale,
                .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
            })
        );
      } else {
        for (const auto& profile : searchSettings.profiles) {
          std::string subtitle = std::format(
              "{} included path{} · {} excluded",
              profile.included.size(),
              profile.included.size() == 1 ? "" : "s",
              profile.excluded.size()
          );
          if (explicitlyIncludesRoot(profile.included))
            subtitle +=
                profile.includeMounts ? " · Crosses mounts from /" : " · Single filesystem from /";
          addPreferenceRow(
              *profilesCard,
              ctx,
              {
                  .title = profile.name,
                  .subtitle = std::move(subtitle),
                  .control = ui::row(
                      {.align = FlexAlign::Center, .gap = Style::spaceXs * ctx.scale},
                      ui::button({
                          .glyph = "edit",
                          .glyphSize = Style::fontSizeCaption * ctx.scale,
                          .variant = ButtonVariant::Ghost,
                          .tooltip = "Edit custom search scope",
                          .minWidth = Style::controlHeightSm * ctx.scale,
                          .minHeight = Style::controlHeightSm * ctx.scale,
                          .padding = Style::spaceXs * ctx.scale,
                          .radius = Style::scaledRadiusSm(ctx.scale),
                          .onClick =
                              [edit = ctx.editCustomSearch, profile] {
                                if (edit)
                                  edit(profile);
                              },
                          .configure = &Button::useForegroundHover,
                      }),
                      ui::button({
                          .glyph = "trash",
                          .glyphSize = Style::fontSizeCaption * ctx.scale,
                          .variant = ButtonVariant::Ghost,
                          .tooltip = "Remove custom search scope",
                          .minWidth = Style::controlHeightSm * ctx.scale,
                          .minHeight = Style::controlHeightSm * ctx.scale,
                          .padding = Style::spaceXs * ctx.scale,
                          .radius = Style::scaledRadiusSm(ctx.scale),
                          .onClick =
                              [mutateSearch = ctx.mutateSearch, profile] {
                                mutateSearch([profile](FileManagerSettings& settings) {
                                  return settings.editCustomSearch(profile, std::nullopt);
                                });
                              },
                          .configure = &Button::useForegroundHover,
                      })
                  ),
                  .scale = ctx.scale,
              },
              0.F,
              true
          );
        }
      }
    }

    // 5. Search Results Presentation (shared ConfigureView editor)
    const auto searchColumns = [] {
      std::vector<ViewColumn> columns;
      for (const auto column : kDefaultSearchViewColumnLayout.order)
        if (column != ViewColumn::Accessed)
          columns.push_back(column);
      return columns;
    }();
    const auto searchView = ctx.settings.loadSearchView();
    buildConfigureView(
        parent,
        ctx,
        {
            .view = searchView,
            .sortFields = availableViewSortFields(true),
            .columnLabels = kSearchViewColumnLabels,
            .availableColumns = searchColumns,
            .includeShowHidden = false,
            .includeColumnView = false,
            .extraViewModified =
                ctx.settings.hasPreferenceKey({"files", "search_thumbnail_policy"}),
            .keyPath = [](std::string_view key) { return FileManagerSettings::searchViewKey(key); },
            .edit =
                [mutate = ctx.mutate](auto update) {
                  mutate([&](FileManagerSettings& settings) {
                    const auto previous = settings.loadSearchView();
                    auto next = previous;
                    update(next);
                    return settings.saveSearchView(next, previous);
                  });
                },
            .editWidths =
                [mutate = ctx.mutate, widths = searchView.widths](auto update) {
                  mutate([&](FileManagerSettings& settings) {
                    const auto previous = settings.loadSearchView();
                    auto next = previous;
                    next.widths = widths;
                    update(next.widths);
                    return settings.saveSearchView(next, previous);
                  });
                },
            .resetWidths =
                [mutate = ctx.mutate] {
                  mutate([](FileManagerSettings& settings) {
                    return settings.reset({"files", "search_column_widths"});
                  });
                },
            .appendViewRows =
                [&ctx](Flex& card) {
                  choicePreference(
                      card,
                      ctx,
                      "Generate thumbnails",
                      "Control where thumbnails are generated for search results.",
                      {"files", "search_thumbnail_policy"},
                      {"Never", "Local Filesystems Only", "All Filesystems"},
                      {ThumbnailPolicy::Never, ThumbnailPolicy::Local, ThumbnailPolicy::All},
                      ctx.settings.searchThumbnailPolicy(),
                      &FileManagerSettings::setSearchThumbnailPolicy
                  );
                },
        },
        "Search Results Presentation"
    );

    if (ctx.settings.hasPreferenceKey({"files", "search_view_scale"})) {
      auto& legacyCard = *addPreferenceCard(parent, "Legacy Search Scale", "zoom-in", ctx);
      addPreferenceRow(
          legacyCard,
          ctx,
          {
              .title = "Shared search fallback scale",
              .subtitle = "Used when a search list or grid scale has no separate default.",
              .control = ui::label(
                  {.text = std::format("{:.0f}%", ctx.settings.loadViewScale(1.0F, true) * 100.0F)}
              ),
              .scale = ctx.scale,
              .showReset = true,
              .onReset = [mutate = ctx.mutate] {
                mutate([](FileManagerSettings& settings) {
                  return settings.reset({"files", "search_view_scale"});
                });
              },
          }
      );
    }

    // 6. Search History
    const bool showHistoryCard = !ctx.modifiedOnly
        || ctx.settings.hasPreferenceKey({"files", "search_history_enabled"})
        || ctx.settings.hasPreferenceKey({"files", "search_history_retention"});
    if (showHistoryCard) {
      auto& historyCard = *addPreferenceCard(parent, "Search History", "history", ctx);
      const bool historyEnabled = ctx.settings.searchHistoryEnabled();
      togglePreference(
          historyCard,
          ctx,
          "Record search history",
          "Remember recent search queries for quick recall. Administrator Mode searches are never "
          "recorded.",
          {"files", "search_history_enabled"},
          historyEnabled,
          &FileManagerSettings::setSearchHistoryEnabled
      );
      choicePreference(
          historyCard,
          ctx,
          "Keep search history for",
          {},
          {"files", "search_history_retention"},
          {"7 days", "30 days", "90 days", "Indefinitely"},
          {RecentRetention::Days7,
           RecentRetention::Days30,
           RecentRetention::Days90,
           RecentRetention::Indefinite},
          ctx.settings.searchHistoryRetention(),
          &FileManagerSettings::setSearchHistoryRetention,
          historyEnabled
      );
      addPreferenceRow(
          historyCard,
          ctx,
          {
              .title = "Clear search history",
              .subtitle = "Remove all saved search queries across Files windows.",
              .control = ui::button({
                  .text = "Clear History",
                  .fontSize = Style::fontSizeCaption * ctx.scale,
                  .variant = ButtonVariant::Default,
                  .minHeight = Style::controlHeightSm * ctx.scale,
                  .paddingV = Style::spaceXs * ctx.scale,
                  .paddingH = Style::spaceSm * ctx.scale,
                  .radius = Style::scaledRadiusSm(ctx.scale),
                  .onClick =
                      [clear = ctx.clearSearchHistory, status = ctx.showStatus] {
                        const bool ok = clear && clear();
                        if (status)
                          status(
                              ok ? "Search history cleared" : "Could not clear search history",
                              !ok
                          );
                      },
              }),
              .scale = ctx.scale,
          }
      );
    }
  }

} // namespace filemanager

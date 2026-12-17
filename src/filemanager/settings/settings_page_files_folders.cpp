#include "filemanager/directory/folder_icon_store.h"
#include "filemanager/settings/configure_view.h"
#include "filemanager/settings/preference_rows.h"
#include "filemanager/settings/settings_presentation.h"
#include "filemanager/ui/standard_toggle.h"
#include "ui/controls/button.h"
#include "ui/controls/input.h"
#include "ui/controls/select.h"
#include "ui/controls/stepper.h"

#include <algorithm>
#include <chrono>
#include <format>

namespace filemanager {
  namespace {
    auto viewButton(
        const SettingsPageContext& ctx,
        std::string title,
        std::function<void()> click,
        bool enabled = true
    ) {
      return ui::button({
          .text = std::move(title),
          .fontSize = Style::fontSizeCaption * ctx.scale,
          .enabled = enabled,
          .variant = ButtonVariant::Default,
          .minHeight = Style::controlHeightSm * ctx.scale,
          .paddingV = Style::spaceXs * ctx.scale,
          .paddingH = Style::spaceSm * ctx.scale,
          .radius = Style::scaledRadiusSm(ctx.scale),
          .onClick = std::move(click),
      });
    }

    void addViewEditor(
        Flex& parent,
        const SettingsPageContext& ctx,
        const std::string& id,
        std::string_view title
    ) {
      const auto view = ctx.settings.loadDirectoryView(id);
      buildConfigureView(
          parent,
          ctx,
          {
              .view = view,
              .sortFields = availableViewSortFields(false),
              .inherited = !id.empty(),
              .keyPath = [id](
                             std::string_view key
                         ) { return FileManagerSettings::directoryViewKey(id, key); },
              .edit =
                  [mutate = ctx.mutate, id](auto update) {
                    mutate([&](FileManagerSettings& settings) {
                      const auto previous = settings.loadDirectoryView(id);
                      auto next = previous;
                      update(next);
                      return settings.saveDirectoryView(id, next, previous);
                    });
                  },
              .editWidths =
                  [mutate = ctx.mutate, id](auto update) {
                    mutate([&](FileManagerSettings& settings) {
                      const auto previous = settings.loadDirectoryView(id);
                      auto next = previous;
                      update(next.widths);
                      return settings.saveDirectoryView(id, next, previous);
                    });
                  },
              .resetWidths =
                  [mutate = ctx.mutate, id] {
                    mutate([&](FileManagerSettings& settings) {
                      return settings.reset(
                          FileManagerSettings::directoryViewKey(id, "list_column_widths")
                      );
                    });
                  },
          },
          title
      );
    }

    FolderViewTarget customFolderTarget(const std::string& id) {
      const std::filesystem::path path(id);
      const auto name = path.has_filename() ? path.filename().native() : id;
      return {id, sanitizeFilenameForDisplay(name), path};
    }

    void addFolderViews(Flex& parent, const SettingsPageContext& ctx) {
      const auto overrides = ctx.settings.folderViewOverrides();
      const nythera::config::ConfigKeyPath autoSaveKey{"files", "auto_save_folder_view"};
      const auto autoSaveModified = ctx.settings.hasPreferenceKey(autoSaveKey);
      if (ctx.modifiedOnly && overrides.empty() && !autoSaveModified)
        return;
      auto& card = *addPreferenceCard(parent, "Folder Views", "folder", ctx);
      addPreferenceRow(
          card,
          ctx,
          {
              .title = "Automatically save folder views",
              .subtitle = "Remember view changes made while browsing a folder.",
              .control = makeStandardToggle({
                  .checked = ctx.settings.autoSaveFolderView(),
                  .onChange =
                      [mutate = ctx.mutate](bool enabled) {
                        mutate([=](FileManagerSettings& settings) {
                          return settings.setAutoSaveFolderView(enabled);
                        });
                      },
              }),
              .scale = ctx.scale,
              .showReset = autoSaveModified,
              .onReset = [mutate = ctx.mutate, autoSaveKey] {
                mutate([&](FileManagerSettings& settings) { return settings.reset(autoSaveKey); });
              },
          }
      );
      const auto addFolder =
          [&](const FolderViewTarget& folder, std::string title, std::string subtitle) {
            const bool modified = std::ranges::contains(overrides, folder.id);
            addPreferenceRow(
                card,
                ctx,
                {
                    .title = std::move(title),
                    .subtitle = std::move(subtitle),
                    .control = viewButton(
                        ctx,
                        "Configure",
                        [open = ctx.configureFolderView, folder] { open(folder); },
                        !folder.path.empty() || modified
                    ),
                    .scale = ctx.scale,
                    .showReset = modified,
                    .onReset = [mutate = ctx.mutate, id = folder.id] {
                      mutate([&](FileManagerSettings& settings) {
                        return settings.resetFolderView(id);
                      });
                    },
                }
            );
          };
      for (const auto& folder : standardViewFolders()) {
        const std::string name(folder.label);
        addFolder(
            {std::string(folder.id), name, folder.path},
            name,
            folder.path.empty() ? "No XDG folder configured."
                                : sanitizeFilenameForDisplay(folder.path.native())
        );
      }
      for (const auto& id : overrides) {
        if (id.starts_with('/'))
          addFolder(customFolderTarget(id), sanitizeFilenameForDisplay(id), {});
      }
      if (!ctx.modifiedOnly) {
        card.addChild(viewButton(
            ctx,
            "Choose Custom Folder…",
            [choose = ctx.chooseFile, open = ctx.configureFolderView, settings = &ctx.settings] {
              choose(
                  {.mode = FileDialogMode::SelectFolder,
                   .title = "Choose Folder for View Settings"},
                  [open, settings](const std::filesystem::path& path) {
                    auto id = FileManagerSettings::folderViewId(settings->preferences(), path);
                    if (id.empty())
                      return;
                    for (const auto& standard : standardViewFolders()) {
                      if (standard.id == id) {
                        open({std::move(id), std::string(standard.label), path});
                        return;
                      }
                    }
                    open(customFolderTarget(id));
                  }
              );
            }
        ));
      }
    }
  } // namespace

  void buildFolderViewEditor(
      Flex& parent,
      const SettingsPageContext& ctx,
      const FolderViewTarget& folder
  ) {
    const auto key = FileManagerSettings::directoryViewKey(folder.id, "include_subfolders");
    addPreferenceRow(
        parent,
        ctx,
        {
            .title = "Include subfolders",
            .subtitle = "Apply this folder’s configured defaults to its descendants.",
            .control = makeStandardToggle({
                .checked = ctx.settings.includeSubfolders(folder.id),
                .onChange =
                    [mutate = ctx.mutate, id = folder.id](bool enabled) {
                      mutate([&](FileManagerSettings& settings) {
                        return settings.setIncludeSubfolders(id, enabled);
                      });
                    },
            }),
            .scale = ctx.scale,
            .showReset = ctx.settings.hasPreferenceKey(key),
            .onReset =
                [mutate = ctx.mutate, key] {
                  mutate([&](FileManagerSettings& settings) { return settings.reset(key); });
                },
        },
        0.0F,
        true
    );
    addViewEditor(parent, ctx, folder.id, "View Defaults");
  }

  void buildFilesFoldersSettingsPage(Flex& parent, const SettingsPageContext& ctx) {
    addViewEditor(parent, ctx, {}, "Configure View — Global Defaults");
    if (ctx.settings.hasPreferenceKey({"files", "view_scale"})) {
      auto& card = *addPreferenceCard(parent, "Legacy View Scale", "zoom-in", ctx);
      addPreferenceRow(
          card,
          ctx,
          {
              .title = "Shared fallback scale",
              .subtitle = "Used when a list or grid scale has no separate default.",
              .control = ui::label(
                  {.text = std::format("{:.0f}%", ctx.settings.loadViewScale() * 100.0F)}
              ),
              .scale = ctx.scale,
              .showReset = true,
              .onReset = [mutate = ctx.mutate] {
                mutate([](FileManagerSettings& settings) {
                  return settings.reset({"files", "view_scale"});
                });
              },
          }
      );
    }
    addFolderViews(parent, ctx);

    const nythera::config::ConfigKeyPath storageKey{"files", "folder_icon_storage"};
    const bool storageModified = ctx.settings.hasPreferenceKey(storageKey);
    if (!ctx.modifiedOnly || storageModified) {
      using enum folder_icons::StoragePreference;
      auto& card = *addPreferenceCard(parent, "Folder Icons", "folder", ctx);
      addPreferenceRow(
          card,
          ctx,
          {
              .title = "Custom icon storage",
              .subtitle = "Store choices locally or write them to each folder’s .directory file.",
              .control = ui::select({
                  .options = std::vector<std::string>{"Local", "Directory"},
                  .selectedIndex = ctx.settings.folderIconStorage() == Directory ? 1U : 0U,
                  .fontSize = Style::fontSizeCaption * ctx.scale,
                  .controlHeight = Style::controlHeightSm * ctx.scale,
                  .width = 180.0F * ctx.scale,
                  .onSelectionChanged =
                      [mutate = ctx.mutate](std::size_t index, std::string_view) {
                        mutate([index](FileManagerSettings& settings) {
                          return settings.setFolderIconStorage(index == 0 ? Local : Directory);
                        });
                      },
              }),
              .scale = ctx.scale,
              .showReset = storageModified,
              .onReset = [mutate = ctx.mutate, storageKey] {
                mutate([&](FileManagerSettings& settings) { return settings.reset(storageKey); });
              },
          }
      );
    }

    const bool showPreviewCard = !ctx.modifiedOnly
        || ctx.settings.hasPreferenceKey({"files", "preview_mode"})
        || ctx.settings.hasPreferenceKey({"files", "thumbnail_policy"})
        || ctx.settings.hasPreferenceKey({"files", "thumbnail_max_file_mib"});
    if (showPreviewCard) {
      auto* previewCard = addPreferenceCard(parent, "Preview & Thumbnails", "photo", ctx);
      const auto previewMode = ctx.settings.previewMode();
      const std::size_t previewIndex = previewMode == PreviewMode::Hidden ? 0
          : previewMode == PreviewMode::Information                       ? 1
                                                                          : 2;
      addPreferenceRow(
          *previewCard,
          ctx,
          {
              .title = "Preview pane",
              .subtitle = "Choose whether the side preview pane shows full previews, metadata "
                          "only, or stays hidden.",
              .control = ui::select({
                  .options = std::vector<std::string>{"Hidden", "Information Only", "Full Preview"},
                  .selectedIndex = previewIndex,
                  .fontSize = Style::fontSizeCaption * ctx.scale,
                  .controlHeight = Style::controlHeightSm * ctx.scale,
                  .width = 180.0F * ctx.scale,
                  .onSelectionChanged =
                      [mutate = ctx.mutate](std::size_t index, std::string_view) {
                        const auto mode = index == 0 ? PreviewMode::Hidden
                            : index == 1             ? PreviewMode::Information
                                                     : PreviewMode::Full;
                        mutate([mode](FileManagerSettings& settings) {
                          return settings.setPreviewMode(mode);
                        });
                      },
              }),
              .scale = ctx.scale,
              .showReset = ctx.settings.hasPreferenceKey({"files", "preview_mode"}),
              .onReset = [mutate = ctx.mutate] {
                mutate([](FileManagerSettings& settings) {
                  return settings.reset({"files", "preview_mode"});
                });
              },
          }
      );

      const auto policy = ctx.settings.thumbnailPolicy();
      const std::size_t policyIndex = policy == ThumbnailPolicy::Never ? 0
          : policy == ThumbnailPolicy::Local                           ? 1
                                                                       : 2;
      addPreferenceRow(
          *previewCard,
          ctx,
          {
              .title = "Generate thumbnails",
              .subtitle =
                  "Control where thumbnails are generated for images, videos, and documents.",
              .control = ui::select({
                  .options = std::vector<
                      std::string>{"Never", "Local Filesystems Only", "All Filesystems"},
                  .selectedIndex = policyIndex,
                  .fontSize = Style::fontSizeCaption * ctx.scale,
                  .controlHeight = Style::controlHeightSm * ctx.scale,
                  .width = 200.0F * ctx.scale,
                  .onSelectionChanged =
                      [mutate = ctx.mutate](std::size_t index, std::string_view) {
                        const auto next = index == 0 ? ThumbnailPolicy::Never
                            : index == 1             ? ThumbnailPolicy::Local
                                                     : ThumbnailPolicy::All;
                        mutate([next](FileManagerSettings& settings) {
                          return settings.setThumbnailPolicy(next);
                        });
                      },
              }),
              .scale = ctx.scale,
              .showReset = ctx.settings.hasPreferenceKey({"files", "thumbnail_policy"}),
              .onReset = [mutate = ctx.mutate] {
                mutate([](FileManagerSettings& settings) {
                  return settings.reset({"files", "thumbnail_policy"});
                });
              },
          }
      );

      auto maxSizeStepper = std::make_unique<Stepper>();
      maxSizeStepper->setScale(ctx.scale);
      maxSizeStepper->setRange(1, 64);
      maxSizeStepper->setStep(1);
      maxSizeStepper->setValueSuffix(" MiB");
      maxSizeStepper->setValue(ctx.settings.thumbnailMaxFileMiB());
      maxSizeStepper->setOnValueCommitted([mutate = ctx.mutate](int value) {
        mutate([value](FileManagerSettings& settings) {
          return settings.setThumbnailMaxFileMiB(value);
        });
      });
      addPreferenceRow(
          *previewCard,
          ctx,
          {
              .title = "Maximum thumbnail source file size",
              .subtitle =
                  "Skip generating thumbnails for files larger than this limit (1 – 64 MiB).",
              .control = std::move(maxSizeStepper),
              .scale = ctx.scale,
              .showReset = ctx.settings.hasPreferenceKey({"files", "thumbnail_max_file_mib"}),
              .onReset = [mutate = ctx.mutate] {
                mutate([](FileManagerSettings& settings) {
                  return settings.reset({"files", "thumbnail_max_file_mib"});
                });
              },
          }
      );
    }

    if (!ctx.modifiedOnly
        || ctx.settings.hasPreferenceKey({"files", "metadata_scope"})
        || ctx.settings.hasPreferenceKey({"files", "metadata_cache"})
        || ctx.settings.hasPreferenceKey({"files", "metadata_prefetch"})) {
      auto& card = *addPreferenceCard(parent, "Metadata", "file-description", ctx);
      using enum nythera::metadata::Scope;
      choicePreference(
          card,
          ctx,
          "Extract extended metadata",
          "Choose where Files reads extended metadata for columns.",
          {"files", "metadata_scope"},
          {"Local Filesystems Only", "All Filesystems", "Never"},
          {Local, All, Never},
          ctx.settings.metadataScope(),
          &FileManagerSettings::setMetadataScope
      );
      togglePreference(
          card,
          ctx,
          "Persistent metadata cache",
          "Reuse extracted metadata across Files sessions.",
          {"files", "metadata_cache"},
          ctx.settings.metadataCache(),
          &FileManagerSettings::setMetadataCache
      );
      togglePreference(
          card,
          ctx,
          "Prefetch metadata",
          "Read metadata for one additional viewport as you browse.",
          {"files", "metadata_prefetch"},
          ctx.settings.metadataPrefetch(),
          &FileManagerSettings::setMetadataPrefetch
      );
    }

    const bool showSizeDateCard = !ctx.modifiedOnly
        || ctx.settings.hasPreferenceKey({"files", "size_format"})
        || ctx.settings.hasPreferenceKey({"files", "show_folder_item_count"})
        || ctx.settings.hasPreferenceKey({"files", "date_format"})
        || ctx.settings.hasPreferenceKey({"files", "date_custom_format"});
    if (showSizeDateCard) {
      auto& displayCard = *addPreferenceCard(parent, "Size & Date Display", "clock", ctx);
      choicePreference(
          displayCard,
          ctx,
          "Size units",
          "Choose between binary (1024-based KiB, MiB) and decimal (1000-based kB, MB) size "
          "formatting.",
          {"files", "size_format"},
          {"Binary (KiB, MiB)", "Decimal (kB, MB)"},
          {SizeFormat::Binary, SizeFormat::Decimal},
          ctx.settings.sizeFormat(),
          &FileManagerSettings::setSizeFormat
      );
      togglePreference(
          displayCard,
          ctx,
          "Show folder item counts",
          "Display the number of immediate items inside each folder in the Size column.",
          {"files", "show_folder_item_count"},
          ctx.settings.showFolderItemCount(),
          &FileManagerSettings::setShowFolderItemCount
      );
      choicePreference(
          displayCard,
          ctx,
          "Date and time format",
          "Choose how file timestamps appear across views and Properties. Sorting always uses "
          "exact timestamps.",
          {"files", "date_format"},
          {"Adaptive", "Relative", "Locale", "ISO (YYYY-MM-DD HH:MM)", "Custom"},
          {DateTimeFormat::Adaptive,
           DateTimeFormat::Relative,
           DateTimeFormat::Locale,
           DateTimeFormat::Iso,
           DateTimeFormat::Custom},
          ctx.settings.dateFormat(),
          &FileManagerSettings::setDateFormat
      );
      const bool customDateSelected = ctx.settings.dateFormat() == DateTimeFormat::Custom;
      if (customDateSelected || ctx.settings.hasPreferenceKey({"files", "date_custom_format"})) {
        const auto customFormat = ctx.settings.dateCustomFormat();
        const auto nowSeconds = std::chrono::duration_cast<std::chrono::seconds>(
                                    std::chrono::system_clock::now().time_since_epoch()
        )
                                    .count();
        const auto preview = nythera::files::formatUnixTimestamp(
            nowSeconds,
            {.sizeUnits = ctx.settings.sizeFormat(),
             .dateFormat = DateTimeFormat::Custom,
             .customDateFormat = customFormat},
            nowSeconds
        );
        preferenceRow(
            displayCard,
            ctx,
            "Custom date format",
            std::format(
                "strftime format string (for example %Y-%m-%d %H:%M). Preview: {}",
                preview
            ),
            {"files", "date_custom_format"},
            ui::input({
                .value = customFormat,
                .placeholder = std::string(nythera::files::kDefaultCustomDateFormat),
                .width = 195.0F * ctx.scale,
                .onSubmit =
                    [mutate = ctx.mutate](const std::string& value) {
                      mutate([value](FileManagerSettings& settings) {
                        return settings.setDateCustomFormat(value);
                      });
                    },
            }),
            true,
            16.0F
        );
      }
    }

    const bool showWastebinCard = !ctx.modifiedOnly
        || ctx.settings.hasPreferenceKey({"files", "confirm_move_to_wastebin"})
        || ctx.settings.hasPreferenceKey({"files", "confirm_empty_wastebin"})
        || ctx.settings.hasPreferenceKey({"files", "wastebin_auto_cleanup_enabled"})
        || ctx.settings.hasPreferenceKey({"files", "wastebin_auto_cleanup_days"});
    if (showWastebinCard) {
      auto& wastebinCard = *addPreferenceCard(parent, "Wastebin", "trash", ctx);
      togglePreference(
          wastebinCard,
          ctx,
          "Confirm before moving to Wastebin",
          "Ask for confirmation before moving selected items to the Wastebin.",
          {"files", "confirm_move_to_wastebin"},
          ctx.settings.confirmMoveToWastebin(),
          &FileManagerSettings::setConfirmMoveToWastebin
      );
      togglePreference(
          wastebinCard,
          ctx,
          "Confirm before emptying Wastebin",
          "Ask for confirmation before permanently deleting all items in the Wastebin.",
          {"files", "confirm_empty_wastebin"},
          ctx.settings.confirmEmptyWastebin(),
          &FileManagerSettings::setConfirmEmptyWastebin
      );
      const bool autoCleanupEnabled = ctx.settings.wastebinAutoCleanupEnabled();
      togglePreference(
          wastebinCard,
          ctx,
          "Automatically empty old Wastebin items",
          "Periodically remove Wastebin items older than the configured retention age.",
          {"files", "wastebin_auto_cleanup_enabled"},
          autoCleanupEnabled,
          &FileManagerSettings::setWastebinAutoCleanupEnabled
      );
      auto cleanupDaysStepper = std::make_unique<Stepper>();
      cleanupDaysStepper->setScale(ctx.scale);
      cleanupDaysStepper->setRange(kMinWastebinAutoCleanupDays, kMaxWastebinAutoCleanupDays);
      cleanupDaysStepper->setStep(1);
      cleanupDaysStepper->setValueSuffix(" days");
      cleanupDaysStepper->setEnabled(autoCleanupEnabled);
      cleanupDaysStepper->setValue(ctx.settings.wastebinAutoCleanupDays());
      cleanupDaysStepper->setOnValueCommitted([mutate = ctx.mutate](int value) {
        mutate([value](FileManagerSettings& settings) {
          return settings.setWastebinAutoCleanupDays(value);
        });
      });
      preferenceRow(
          wastebinCard,
          ctx,
          "Delete items older than",
          "Items in the Wastebin older than this many days are permanently removed (1 – 365 days).",
          {"files", "wastebin_auto_cleanup_days"},
          std::move(cleanupDaysStepper),
          autoCleanupEnabled,
          16.0F
      );
    }

    const bool showUndoCard = !ctx.modifiedOnly
        || ctx.settings.hasPreferenceKey({"files", "undo_redo_enabled"})
        || ctx.settings.hasPreferenceKey({"files", "undo_history_limit"});
    if (showUndoCard) {
      auto& undoCard = *addPreferenceCard(parent, "Undo & Redo", "history", ctx);
      const bool undoEnabled = ctx.settings.undoRedoEnabled();
      togglePreference(
          undoCard,
          ctx,
          "Enable Undo and Redo",
          "Record local file operations for Undo and Redo. Administrator Mode operations are never "
          "recorded.",
          {"files", "undo_redo_enabled"},
          undoEnabled,
          &FileManagerSettings::setUndoRedoEnabled
      );
      auto historyStepper = std::make_unique<Stepper>();
      historyStepper->setScale(ctx.scale);
      historyStepper->setRange(kMinUndoHistoryLimit, kMaxUndoHistoryLimit);
      historyStepper->setStep(1);
      historyStepper->setValueSuffix(" steps");
      historyStepper->setEnabled(undoEnabled);
      historyStepper->setValue(ctx.settings.undoHistoryLimit());
      historyStepper->setOnValueCommitted([mutate = ctx.mutate](int value) {
        mutate([value](FileManagerSettings& settings) {
          return settings.setUndoHistoryLimit(value);
        });
      });
      preferenceRow(
          undoCard,
          ctx,
          "History length",
          "Maximum number of local operations kept for Undo and Redo (1 – 256 steps).",
          {"files", "undo_history_limit"},
          std::move(historyStepper),
          undoEnabled,
          16.0F
      );
    }
  }

} // namespace filemanager

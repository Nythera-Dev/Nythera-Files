#include "filemanager/settings/configure_view.h"
#include "filemanager/settings/settings_presentation.h"
#include "ui/controls/button.h"
#include "ui/controls/select.h"
#include "ui/controls/stepper.h"
#include "ui/controls/toggle.h"

#include <algorithm>
#include <format>

namespace filemanager {
  namespace {
    auto
    viewButton(const SettingsPageContext& ctx, std::string title, std::function<void()> click, bool enabled = true) {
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

    void addViewEditor(Flex& parent, const SettingsPageContext& ctx, const std::string& id, std::string_view title) {
      using Field = FileDialogSortField;
      auto view = ctx.settings.loadDirectoryView(id);
      const auto* liveWidths = !id.empty() && ctx.currentFolderWidths && ctx.currentFolderWidths->first == id
          ? &ctx.currentFolderWidths->second
          : nullptr;
      const bool hasTemporaryWidths = liveWidths && !sameViewField(view.widths, *liveWidths);
      if (liveWidths)
        view.widths = *liveWidths;
      buildConfigureView(
          parent, ctx,
          {
              .view = view,
              .sortFields = {Field::Name, Field::Size, Field::Type, Field::Modified, Field::Created, Field::Accessed},
              .inherited = !id.empty(),
              .hasTemporaryWidths = hasTemporaryWidths,
              .keyPath = [id](std::string_view key) { return FileManagerSettings::directoryViewKey(id, key); },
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
                  [mutate = ctx.mutate, apply = ctx.applyFolderWidths, id, widths = view.widths](auto update) {
                    if (mutate([&](FileManagerSettings& settings) {
                          const auto previous = settings.loadDirectoryView(id);
                          auto next = previous;
                          next.widths = widths;
                          update(next.widths);
                          return settings.saveDirectoryView(id, next, previous);
                        })
                        && apply
                        && !id.empty())
                      apply(id);
                  },
              .resetWidths =
                  [mutate = ctx.mutate, apply = ctx.applyFolderWidths, id] {
                    if (mutate([&](FileManagerSettings& settings) {
                          return settings.reset(FileManagerSettings::directoryViewKey(id, "list_column_widths"));
                        })
                        && apply
                        && !id.empty())
                      apply(id);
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
      auto& card = *addPreferenceCard(parent, "Folder Views", "folder", ctx.scale);
      addPreferenceRow(
          card, ctx,
          {
              .title = "Automatically save folder views",
              .subtitle = "Remember view changes made while browsing a folder.",
              .control = ui::toggle({
                  .checked = ctx.settings.autoSaveFolderView(),
                  .scale = ctx.scale,
                  .onChange =
                      [mutate = ctx.mutate](bool enabled) {
                        mutate([=](FileManagerSettings& settings) { return settings.setAutoSaveFolderView(enabled); });
                      },
              }),
              .scale = ctx.scale,
              .showReset = autoSaveModified,
              .onReset = [mutate = ctx.mutate, autoSaveKey] {
                mutate([&](FileManagerSettings& settings) { return settings.reset(autoSaveKey); });
              },
          }
      );
      const auto addFolder = [&](FolderViewTarget folder, std::string title, std::string subtitle) {
        const bool modified = std::ranges::contains(overrides, folder.id);
        addPreferenceRow(
            card, ctx,
            {
                .title = std::move(title),
                .subtitle = std::move(subtitle),
                .control = viewButton(
                    ctx, "Configure", [open = ctx.configureFolderView, folder] { open(folder); },
                    !folder.path.empty() || modified
                ),
                .scale = ctx.scale,
                .showReset = modified,
                .onReset = [mutate = ctx.mutate, id = folder.id] {
                  mutate([&](FileManagerSettings& settings) { return settings.resetFolderView(id); });
                },
            }
        );
      };
      for (const auto& folder : standardViewFolders()) {
        const std::string name(folder.label);
        addFolder(
            {std::string(folder.id), name, folder.path}, name,
            folder.path.empty() ? "No XDG folder configured." : sanitizeFilenameForDisplay(folder.path.native())
        );
      }
      for (const auto& id : overrides) {
        if (id.starts_with('/'))
          addFolder(customFolderTarget(id), sanitizeFilenameForDisplay(id), {});
      }
      const auto activeId = ctx.currentFolderWidths ? ctx.currentFolderWidths->first : std::string{};
      if (activeId.starts_with('/') && !std::ranges::contains(overrides, activeId))
        addFolder(customFolderTarget(activeId), sanitizeFilenameForDisplay(activeId), "Current folder");
      if (!ctx.modifiedOnly) {
        card.addChild(viewButton(
            ctx, "Choose Custom Folder…",
            [choose = ctx.chooseFile, open = ctx.configureFolderView, settings = &ctx.settings] {
              choose(
                  {.mode = FileDialogMode::SelectFolder, .title = "Choose Folder for View Preferences"},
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

  void buildFolderViewEditor(Flex& parent, const SettingsPageContext& ctx, const FolderViewTarget& folder) {
    addViewEditor(parent, ctx, folder.id, "View Defaults");
  }

  void buildFilesFoldersSettingsPage(Flex& parent, const SettingsPageContext& ctx) {
    addViewEditor(parent, ctx, {}, "Configure View — Global Defaults");
    if (ctx.settings.hasPreferenceKey({"files", "view_scale"})) {
      auto& card = *addPreferenceCard(parent, "Legacy View Scale", "zoom-in", ctx.scale);
      addPreferenceRow(
          card, ctx,
          {
              .title = "Shared fallback scale",
              .subtitle = "Used when a list or grid scale has no separate default.",
              .control = ui::label({.text = std::format("{:.0f}%", ctx.settings.loadViewScale() * 100.0F)}),
              .scale = ctx.scale,
              .showReset = true,
              .onReset = [mutate = ctx.mutate] {
                mutate([](FileManagerSettings& settings) { return settings.reset({"files", "view_scale"}); });
              },
          }
      );
    }
    addFolderViews(parent, ctx);

    if (ctx.modifiedOnly
        && !ctx.settings.hasPreferenceKey({"files", "preview_mode"})
        && !ctx.settings.hasPreferenceKey({"files", "thumbnail_policy"})
        && !ctx.settings.hasPreferenceKey({"files", "thumbnail_max_file_mib"}))
      return;
    auto* previewCard = addPreferenceCard(parent, "Preview & Thumbnails", "photo", ctx.scale);
    const auto previewMode = ctx.settings.previewMode();
    const std::size_t previewIndex = previewMode == PreviewMode::Hidden ? 0
        : previewMode == PreviewMode::Information                       ? 1
                                                                        : 2;
    addPreferenceRow(
        *previewCard, ctx,
        {
            .title = "Preview pane",
            .subtitle = "Choose whether the side preview pane shows full previews, metadata only, or stays hidden.",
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
                      mutate([mode](FileManagerSettings& settings) { return settings.setPreviewMode(mode); });
                    },
            }),
            .scale = ctx.scale,
            .showReset = ctx.settings.hasPreferenceKey({"files", "preview_mode"}),
            .onReset = [mutate = ctx.mutate] {
              mutate([](FileManagerSettings& settings) { return settings.reset({"files", "preview_mode"}); });
            },
        }
    );

    const auto policy = ctx.settings.thumbnailPolicy();
    const std::size_t policyIndex = policy == ThumbnailPolicy::Never ? 0 : policy == ThumbnailPolicy::Local ? 1 : 2;
    addPreferenceRow(
        *previewCard, ctx,
        {
            .title = "Generate thumbnails",
            .subtitle = "Control where thumbnails are generated for images, videos, and documents.",
            .control = ui::select({
                .options = std::vector<std::string>{"Never", "Local Filesystems Only", "All Filesystems"},
                .selectedIndex = policyIndex,
                .fontSize = Style::fontSizeCaption * ctx.scale,
                .controlHeight = Style::controlHeightSm * ctx.scale,
                .width = 200.0F * ctx.scale,
                .onSelectionChanged =
                    [mutate = ctx.mutate](std::size_t index, std::string_view) {
                      const auto next = index == 0 ? ThumbnailPolicy::Never
                          : index == 1             ? ThumbnailPolicy::Local
                                                   : ThumbnailPolicy::All;
                      mutate([next](FileManagerSettings& settings) { return settings.setThumbnailPolicy(next); });
                    },
            }),
            .scale = ctx.scale,
            .showReset = ctx.settings.hasPreferenceKey({"files", "thumbnail_policy"}),
            .onReset = [mutate = ctx.mutate] {
              mutate([](FileManagerSettings& settings) { return settings.reset({"files", "thumbnail_policy"}); });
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
      mutate([value](FileManagerSettings& settings) { return settings.setThumbnailMaxFileMiB(value); });
    });
    addPreferenceRow(
        *previewCard, ctx,
        {
            .title = "Maximum thumbnail source file size",
            .subtitle = "Skip generating thumbnails for files larger than this limit (1 – 64 MiB).",
            .control = std::move(maxSizeStepper),
            .scale = ctx.scale,
            .showReset = ctx.settings.hasPreferenceKey({"files", "thumbnail_max_file_mib"}),
            .onReset = [mutate = ctx.mutate] {
              mutate([](FileManagerSettings& settings) { return settings.reset({"files", "thumbnail_max_file_mib"}); });
            },
        }
    );
  }

} // namespace filemanager

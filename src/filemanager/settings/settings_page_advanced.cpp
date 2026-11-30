#include "core/log_file.h"
#include "filemanager/application_associations.h"
#include "filemanager/checksum.h"
#include "filemanager/settings/diagnostic_report.h"
#include "filemanager/settings/preference_rows.h"
#include "filemanager/settings/settings_presentation.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/stepper.h"
#include "ui/style.h"

#include <algorithm>
#include <glib.h>

namespace filemanager {
  namespace {

    std::string openTextFile(const std::filesystem::path& path) {
      if (path.empty())
        return "The file location is unavailable.";
      const auto app = application_associations::systemDefault("text/plain");
      if (!app)
        return "No default text application is available.";
      const std::shared_ptr<GFile> file(g_file_new_for_path(path.c_str()), g_object_unref);
      GList files{.data = file.get()};
      GError* error = nullptr;
      if (g_app_info_launch(app.get(), &files, nullptr, &error))
        return {};
      const std::string message = error ? error->message : "Could not open the file.";
      g_clear_error(&error);
      return message;
    }

    void addDiagnosticsAndLocations(Flex& parent, Flex& logging, const SettingsPageContext& ctx) {
      const auto actionRow = [&](Flex& card, std::string title, std::string subtitle, std::string button,
                                 std::function<void()> action) {
        addPreferenceRow(
            card, ctx,
            {
                .title = std::move(title),
                .subtitle = std::move(subtitle),
                .control = ui::button({
                    .text = std::move(button),
                    .fontSize = Style::fontSizeCaption * ctx.scale,
                    .onClick = std::move(action),
                }),
                .scale = ctx.scale,
            }
        );
      };
      const auto openFile = [status = ctx.showStatus](const auto& path) {
        if (auto error = openTextFile(path); !error.empty())
          status(std::move(error), true);
      };
      const auto openFolder = [open = ctx.openDirectory, status = ctx.showStatus](const auto& path) {
        std::error_code ec;
        if (path.empty() || !std::filesystem::is_directory(path, ec) || !open || !open(path))
          status("Could not open the folder.", true);
      };

      actionRow(logging, "Current log", {}, "Open", [openFile] { openFile(currentLogFilePath()); });
      actionRow(logging, "Log folder", {}, "Open", [openFolder] { openFolder(currentLogFilePath().parent_path()); });

      auto& diagnostics = *addPreferenceCard(parent, "Diagnostics", "stethoscope", ctx.scale, ctx.cards);
      actionRow(diagnostics, "Diagnostic report", {}, "Export…", [choose = ctx.chooseFile, status = ctx.showStatus] {
        choose(
            {.mode = FileDialogMode::Save,
             .extensions = {"txt"},
             .defaultFilename = "nythera-files-diagnostics.txt",
             .title = "Export Diagnostic Report"},
            [status](const auto& path) {
              const bool saved = exportDiagnosticReport(path);
              status(saved ? "Diagnostic report exported." : "Could not save the diagnostic report.", !saved);
            }
        );
      });

      auto& locations = *addPreferenceCard(parent, "Locations", "folder", ctx.scale, ctx.cards);
      const auto configPath = [&](const char* name) {
        return ctx.settings.configDir().empty() ? std::filesystem::path{} : ctx.settings.configDir() / name;
      };
      const auto fileRow = [&](std::string label, const std::filesystem::path& path) {
        actionRow(locations, std::move(label), path.empty() ? "Unavailable" : path.string(), "Open", [openFile, path] {
          openFile(path);
        });
      };
      fileRow("Configuration file", configPath("config.toml"));
      fileRow("Theme file", configPath("theme.toml"));
      fileRow("Runtime state file", ctx.statePath);
      const auto cache = std::filesystem::path(g_get_user_cache_dir()) / "nythera-files";
      actionRow(locations, "Cache directory", cache.string(), "Open", [openFolder, cache, status = ctx.showStatus] {
        std::error_code error;
        std::filesystem::create_directories(cache, error);
        if (error) {
          status("Could not open the cache directory.", true);
          return;
        }
        openFolder(cache);
      });
    }

  } // namespace

  void buildAdvancedSettingsPage(Flex& parent, const SettingsPageContext& ctx) {
    auto* adminCard = addPreferenceCard(parent, "Administrator Mode", "shield", ctx.scale, ctx.cards);

    togglePreference(
        *adminCard, ctx, "Enable Administrator Mode", "Allow Administrator Mode for supported file operations.",
        {"files", "admin_mode_enabled"}, ctx.settings.adminModeEnabled(), &FileManagerSettings::setAdminModeEnabled
    );

    const int timeoutMinutes = std::clamp(ctx.settings.adminInactivityTimeoutSeconds() / 60, 1, 60);
    auto timeoutStepper = std::make_unique<Stepper>();
    timeoutStepper->setScale(ctx.scale);
    timeoutStepper->setRange(1, 60);
    timeoutStepper->setStep(1);
    timeoutStepper->setValueSuffix(" min");
    timeoutStepper->setValue(timeoutMinutes);
    timeoutStepper->setOnValueCommitted([mutate = ctx.mutate](int minutes) {
      const int seconds = std::clamp(minutes, 1, 60) * 60;
      mutate([seconds](FileManagerSettings& settings) { return settings.setAdminInactivityTimeoutSeconds(seconds); });
    });

    addPreferenceRow(
        *adminCard, ctx,
        {
            .title = "Inactivity timeout",
            .subtitle = "End an elevated session after this period of inactivity. Applies to new sessions.",
            .control = std::move(timeoutStepper),
            .scale = ctx.scale,
            .showReset = ctx.settings.hasPreferenceKey({"files", "admin_inactivity_timeout_seconds"}),
            .onReset = [mutate = ctx.mutate] {
              mutate([](FileManagerSettings& settings) {
                return settings.reset({"files", "admin_inactivity_timeout_seconds"});
              });
            },
        }
    );

    auto* transferCard = addPreferenceCard(parent, "Transfer Verification", "shield-check", ctx.scale, ctx.cards);
    togglePreference(
        *transferCard, ctx, "Verify transfer checksums", "Compare file contents before publishing copied files.",
        {"files", "verify_transfer_checksums"}, ctx.settings.verifyTransferChecksums(),
        &FileManagerSettings::setVerifyTransferChecksums
    );
    const std::vector algorithms(std::begin(checksum::automaticAlgorithms), std::end(checksum::automaticAlgorithms));
    std::vector<std::string> labels;
    for (const auto algorithm : algorithms)
      labels.emplace_back(checksum::label(algorithm));
    choicePreference(
        *transferCard, ctx, "Checksum algorithm", "XXH3-128 is non-cryptographic.",
        {"files", "transfer_checksum_algorithm"}, std::move(labels), algorithms,
        ctx.settings.transferChecksumAlgorithm(), &FileManagerSettings::setTransferChecksumAlgorithm
    );

    auto& cacheCard = *addPreferenceCard(parent, "Cache Management", "database", ctx.scale, ctx.cards);
    const auto budget = [&](std::string title, std::string subtitle, const char* key, int value, int minimum,
                            bool (FileManagerSettings::*set)(int)) {
      auto stepper = std::make_unique<Stepper>();
      stepper->setScale(ctx.scale);
      stepper->setRange(minimum, 8192);
      stepper->setStep(16);
      stepper->setValueSuffix(" MiB");
      stepper->setValue(value);
      stepper->setOnValueCommitted([mutate = ctx.mutate, set](int mib) {
        mutate([set, mib](FileManagerSettings& settings) { return (settings.*set)(mib); });
      });
      addPreferenceRow(
          cacheCard, ctx,
          {
              .title = std::move(title),
              .subtitle = std::move(subtitle),
              .control = std::move(stepper),
              .scale = ctx.scale,
              .showReset = ctx.settings.hasPreferenceKey({"files", key}),
              .onReset = [mutate = ctx.mutate, key] {
                mutate([key](FileManagerSettings& settings) { return settings.reset({"files", key}); });
              },
          }
      );
    };
    budget(
        "Files thumbnail budget", "Oldest Files thumbnails are removed first.", "thumbnail_cache_mib",
        ctx.settings.thumbnailCacheMiB(), 16, &FileManagerSettings::setThumbnailCacheMiB
    );
    budget(
        "Metadata cache budget",
        "Least recently used metadata is removed first. Entries expire after 90 days of inactivity.",
        "metadata_cache_mib", ctx.settings.metadataCacheMiB(), 1, &FileManagerSettings::setMetadataCacheMiB
    );

    auto& logging = *addPreferenceCard(parent, "Logging", "file-text", ctx.scale, ctx.cards);
    choicePreference(
        logging, ctx, "Logging level", "Minimum severity written to disk.", {"files", "log_level"},
        {"Debug", "Info", "Warn", "Error"},
        std::vector{LogLevel::Debug, LogLevel::Info, LogLevel::Warn, LogLevel::Error}, ctx.settings.diskLogLevel(),
        &FileManagerSettings::setDiskLogLevel
    );
    if (!ctx.modifiedOnly)
      addDiagnosticsAndLocations(parent, logging, ctx);

    if (ctx.modifiedOnly)
      return;
    const auto controls = [&](std::optional<FilesCache> cache) {
      auto row = ui::row({.align = FlexAlign::Center, .gap = Style::spaceXs * ctx.scale});
      for (const bool clear : {false, true}) {
        row->addChild(
            ui::button({
                .text = clear ? (cache ? "Clear" : "Clear All") : "Check Usage",
                .fontSize = Style::fontSizeCaption * ctx.scale,
                .enabled = !ctx.cacheBusy && static_cast<bool>(ctx.manageCaches),
                .variant = clear ? ButtonVariant::Destructive : ButtonVariant::Default,
                .minHeight = Style::controlHeightSm * ctx.scale,
                .paddingV = Style::spaceXs * ctx.scale,
                .paddingH = Style::spaceSm * ctx.scale,
                .radius = Style::scaledRadiusSm(ctx.scale),
                .onClick = [manage = ctx.manageCaches, cache, clear] { manage(cache, clear); },
            })
        );
      }
      return row;
    };
    constexpr std::array names{"Freedesktop thumbnails", "Metadata", "Ripgrep-all extraction"};
    constexpr std::array descriptions{
        "Files thumbnails stored in the shared cache.",
        "Extracted file metadata, including SQLite sidecars.",
        "Dedicated to Files. Ripgrep-all manages its size.",
    };
    for (std::size_t i = 0; i < names.size(); ++i) {
      std::string subtitle = descriptions[i];
      if (ctx.cacheMessages && !(*ctx.cacheMessages)[i].empty())
        subtitle = (*ctx.cacheMessages)[i];
      addPreferenceRow(
          cacheCard, ctx,
          {
              .title = names[i],
              .subtitle = std::move(subtitle),
              .control = controls(static_cast<FilesCache>(i)),
              .scale = ctx.scale,
          }
      );
    }
    addPreferenceRow(
        cacheCard, ctx,
        {
            .title = "All Files caches",
            .control = controls(std::nullopt),
            .scale = ctx.scale,
        }
    );

    auto& dependencies = *addPreferenceCard(parent, "Optional Dependencies", "packages", ctx.scale, ctx.cards);
    if (ctx.optionalDependenciesSection)
      *ctx.optionalDependenciesSection = static_cast<Flex*>(dependencies.parent());
    const auto optionalRow = [&](OptionalDependency tool, const char* name, const char* feature, const char* package) {
      std::string state = ctx.dependencyRefreshPending ? "Checking…" : "Unknown";
      auto color = colorSpecFromRole(ColorRole::OnSurfaceVariant);
      bool missing = false;
      if (ctx.dependencyStatus) {
        missing = !(*ctx.dependencyStatus)[static_cast<std::size_t>(tool)];
        state = missing ? "Missing" : "Available";
        color = missing ? colorSpecFromRole(ColorRole::Error)
                        : fixedColorSpec(isResolvedLightTheme() ? hex("#16803C") : hex("#4ADE80"));
      }
      auto group = ui::column({.align = FlexAlign::Stretch});
      addPreferenceRow(
          *group, ctx,
          {
              .title = name,
              .subtitle = feature,
              .control = ui::label({
                  .text = std::move(state),
                  .fontSize = Style::fontSizeCaption * ctx.scale,
                  .color = color,
              }),
              .scale = ctx.scale,
          }
      );
      if (missing) {
        group->addChild(
            ui::label({
                .text = std::string("Requires: ") + package,
                .fontSize = Style::fontSizeCaption * ctx.scale,
                .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
                .maxLines = 0,
            })
        );
      }
      dependencies.addChild(std::move(group));
    };
#ifdef NYTHERA_FILES_ARCHIVES
    optionalRow(
        OptionalDependency::SevenZip, "7-Zip", "Open, extract, and create password-protected 7z archives.", "7zip"
    );
#endif
    optionalRow(
        OptionalDependency::VideoFilmstrip, "ffmpegthumbnailer", "Filmstrip borders on video thumbnails.",
        "ffmpegthumbnailer"
    );
    optionalRow(OptionalDependency::Fzf, "fzf", "Fuzzy matching and advanced filename search modes.", "fzf");
    optionalRow(OptionalDependency::Ripgrep, "Ripgrep", "Search plain-text file contents.", "ripgrep");
    optionalRow(
        OptionalDependency::RipgrepAll, "Ripgrep-all",
        "Search extracted text from supported files and archives. Uses Ripgrep.", "ripgrep-all"
    );
    optionalRow(
        OptionalDependency::Pandoc, "Pandoc", "Search text in additional document formats such as DOCX and EPUB.",
        "pandoc"
    );
    addPreferenceRow(
        dependencies, ctx,
        {
            .title = "Dependency availability",
            .control = ui::button({
                .text = ctx.dependencyRefreshPending ? "Checking…" : "Refresh",
                .fontSize = Style::fontSizeCaption * ctx.scale,
                .enabled = !ctx.dependencyRefreshPending && static_cast<bool>(ctx.refreshDependencies),
                .onClick = ctx.refreshDependencies,
            }),
            .scale = ctx.scale,
        }
    );
  }

} // namespace filemanager

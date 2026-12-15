#include "filemanager/integrations/file_launch_controller.h"

#include "core/log.h"
#include "filemanager/archive/file_archive_actions.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/inherited_preferences.h"
#include "filemanager/integrations/application_associations.h"
#include "filemanager/interaction/file_interaction.h"
#include "filemanager/interaction/file_selection_colors.h"
#include "filemanager/properties/property_operations.h"
#include "render/render_context.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <gio/gdesktopappinfo.h>
#include <tuple>
#include <unordered_set>

namespace filemanager {

  namespace {

    std::string archiveType(const FileEntry& entry) {
      if (external_tools::archiveMime(entry.type))
        return entry.type;
      g_autofree char* guessed = g_content_type_guess(entry.name.c_str(), nullptr, 0, nullptr);
      return guessed && external_tools::archiveMime(guessed) ? guessed : std::string{};
    }

    bool unavailable(const GError* error) {
      return g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)
          || g_error_matches(error, G_SPAWN_ERROR, G_SPAWN_ERROR_NOENT);
    }

    bool launchToolChoice(
        const external_tools::Choice& choice,
        const external_tools::Choice& fallback,
        external_tools::Tool tool,
        std::span<const std::string> targets,
        GError** error
    ) {
      if (choice.app && external_tools::launch(choice, tool, targets, error))
        return true;
      if (!fallback.app || (choice.app && !unavailable(*error)))
        return false;
      g_clear_error(error);
      return external_tools::launch(fallback, tool, targets, error);
    }

    ContextMenuControlEntry applicationMenuEntry(std::int32_t id, GAppInfo* app) {
      ContextMenuControlEntry entry{
          .id = id,
          .label = FileLaunchController::applicationDisplayName(app)
      };
      entry.iconNames = FileLaunchController::applicationIconNames(app);
      return entry;
    }

  } // namespace

  FileLaunchController::FileLaunchController(
      WaylandConnection& wayland,
      RenderContext& renderContext,
      TabManager& tabs,
      ProtectedFileManager& protectedFiles,
      FileManagerSettings& settings,
      Callbacks callbacks
  )
      : m_wayland(wayland),
        m_renderContext(renderContext),
        m_tabs(tabs),
        m_protectedFiles(protectedFiles),
        m_settings(settings),
        m_callbacks(std::move(callbacks)) {}

  FileLaunchController::~FileLaunchController() {
    if (m_alive)
      *m_alive = false;
    closeApplicationPicker();
  }

  std::string FileLaunchController::applicationDisplayName(GAppInfo* app) {
    const char* name = app ? g_app_info_get_display_name(app) : nullptr;
    if (!name || !*name)
      name = app ? g_app_info_get_name(app) : nullptr;
    return name ? name : "Unknown application";
  }

  std::vector<std::string> FileLaunchController::applicationIconNames(GAppInfo* app) {
    std::vector<std::string> names;
    GIcon* icon = app ? g_app_info_get_icon(app) : nullptr;
    if (icon && G_IS_THEMED_ICON(icon)) {
      const char* const* themedNames = g_themed_icon_get_names(G_THEMED_ICON(icon));
      for (std::size_t i = 0; themedNames && themedNames[i]; ++i)
        names.emplace_back(themedNames[i]);
    }
    return names;
  }

  void FileLaunchController::initializePicker(
      AppearanceProvider& appearance,
      LayerPopupHostRegistry& pickerHosts
  ) {
    m_applicationPicker = std::make_unique<SearchPickerPopup>();
    m_applicationPicker->initialize(m_wayland, appearance, m_renderContext, pickerHosts);
  }

  void FileLaunchController::closeApplicationPicker() {
    if (auto request = std::exchange(m_applicationMimeRequest, {}))
      g_cancellable_cancel(request.get());
    if (m_applicationPicker)
      m_applicationPicker->close();
  }

  bool FileLaunchController::isApplicationPickerOpen() const {
    return m_applicationPicker && m_applicationPicker->isOpen();
  }

  bool FileLaunchController::handleAppPickerPointer(const PointerEvent& event) {
    return m_applicationPicker && m_applicationPicker->onPointerEvent(event);
  }

  bool FileLaunchController::handleKeyboard(const KeyboardEvent& event) {
    if (m_applicationPicker
        && m_applicationPicker->isOpen()
        && m_wayland.lastKeyboardSurface() == m_applicationPicker->wlSurface()) {
      m_applicationPicker->onKeyboardEvent(event);
      return true;
    }
    return false;
  }

  void FileLaunchController::clearOpenWithApplications() { m_openWithApplications.clear(); }

  void FileLaunchController::appendOpenWithEntries(
      const FileEntry& target,
      std::vector<ContextMenuControlEntry>& entries
  ) {
    std::vector<ContextMenuControlEntry> alternatives;
    std::string mimeStorage = target.type;
    if (mimeStorage.empty()) {
      if (gchar* guessed =
              g_content_type_guess(target.absPath.filename().c_str(), nullptr, 0, nullptr)) {
        mimeStorage = guessed;
        g_free(guessed);
      }
    }
    if (!mimeStorage.empty()) {
      const char* mime = mimeStorage.c_str();
      auto defaultApp =
          application_associations::effectiveDefault(mime, m_settings.fileAssociation(mime));
      const auto& tab = m_tabs.activeTab();
      const bool defaultIsMain =
          defaultApp && (!canRouteArchive(tab, target) || archiveType(target).empty());
      if (defaultIsMain) {
        entries.front() = applicationMenuEntry(menu_id::kOpen, defaultApp.get());
        entries.front().label = "Open with " + applicationDisplayName(defaultApp.get());
        entries.front().gutterIconNames = std::move(entries.front().iconNames);
        entries.front().iconNames.clear();
      }

      GList* compatible = g_app_info_get_all_for_type(mime);
      for (GList* item = compatible; item; item = item->next) {
        auto* app = G_APP_INFO(item->data);
        if (!g_app_info_get_id(app) || (defaultIsMain && g_app_info_equal(defaultApp.get(), app))) {
          g_object_unref(app);
          continue;
        }
        const auto appId =
            static_cast<std::int32_t>(menu_id::kFirstOpenWithApp + m_openWithApplications.size());
        alternatives.push_back(applicationMenuEntry(appId, app));
        m_openWithApplications.emplace_back(app, g_object_unref);
      }
      g_list_free(compatible);
    }
    ContextMenuControlEntry openWith{
        .id = menu_id::kOpenWithSubmenu,
        .label = "Open With",
        .hasSubmenu = true
    };
    openWith.submenuEntries = std::move(alternatives);
    openWith.submenuEntries.push_back(
        {.id = menu_id::kOpenWithOther, .label = "Other Application…"}
    );
    entries.insert(entries.begin() + 1, std::move(openWith));
  }

  void FileLaunchController::openApplicationChooser(const std::filesystem::path& target) {
    const auto& tab = m_tabs.activeTab();
    const auto& session = tab.session;
    if (!m_applicationPicker
        || target.empty()
        || session.browsingTrash()
        || !tab.capabilities().canLaunchApps)
      return;
    const auto targetEntry = std::ranges::find(session.entries(), target, &FileEntry::absPath);
    std::string mime = targetEntry != session.entries().end() ? targetEntry->type : std::string{};
    if (mime.empty()) {
      g_autofree char* guessed =
          g_content_type_guess(target.filename().c_str(), nullptr, 0, nullptr);
      if (guessed)
        mime = guessed;
    }
    closeApplicationPicker();
    if (!session.search().active()) {
      showApplicationChooser(std::move(mime), target);
      return;
    }

    // The chooser uses the actual MIME type for recommendations and for setting the default app.
    struct Request {
      FileLaunchController* owner;
      std::weak_ptr<bool> alive;
      std::shared_ptr<GCancellable> cancel;
      TabId tabId;
      std::uint64_t navigation;
      std::string query;
      std::filesystem::path path;
    };
    m_applicationMimeRequest = std::shared_ptr<GCancellable>(g_cancellable_new(), g_object_unref);
    g_autoptr(GFile) file = g_file_new_for_path(target.c_str());
    g_file_query_info_async(
        file,
        G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
        G_FILE_QUERY_INFO_NONE,
        G_PRIORITY_DEFAULT,
        m_applicationMimeRequest.get(),
        [](GObject* source, GAsyncResult* result, gpointer data) {
          const std::unique_ptr<Request> request(static_cast<Request*>(data));
          g_autoptr(GFileInfo) info = g_file_query_info_finish(G_FILE(source), result, nullptr);
          if (g_cancellable_is_cancelled(request->cancel.get()))
            return;
          const auto locked = request->alive.lock();
          if (!locked || !*locked)
            return;
          auto& self = *request->owner;
          self.m_applicationMimeRequest.reset();
          const auto& active = self.m_tabs.activeTab();
          if (active.id != request->tabId
              || active.session.navigationGeneration() != request->navigation
              || !active.session.search().active()
              || active.session.search().query() != request->query
              || !self.m_applicationPicker
              || !active.capabilities().canLaunchApps)
            return;
          const auto* detectedType = info
              ? g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE)
              : nullptr;
          self.showApplicationChooser(detectedType ? detectedType : "", request->path);
        },
        new Request{
            this,
            m_alive,
            m_applicationMimeRequest,
            tab.id,
            session.navigationGeneration(),
            session.search().query(),
            target
        }
    );
  }

  void FileLaunchController::showApplicationChooser(
      std::string mime,
      const std::filesystem::path& target
  ) {
    const auto& tab = m_tabs.activeTab();
    m_applicationChooserMime = std::move(mime);
    m_applicationChooserApps.clear();
    std::vector<SearchPickerOption> options;
    for (auto& [app, compatible] :
         application_associations::applicationChoices(m_applicationChooserMime)) {
      options.push_back({
          .value = std::to_string(m_applicationChooserApps.size()),
          .label = applicationDisplayName(app.get()),
          .description = compatible ? "Compatible with this file" : "Installed application",
          .iconNames = applicationIconNames(app.get()),
          .compatible = compatible,
          .filledSelectionForeground = kFilledPrimarySelectionText,
      });
      m_applicationChooserApps.push_back(std::move(app));
    }
    m_applicationPicker->setOnSelectWithOption(
        [this, tabId = tab.id, target](const std::string& value, bool setAsDefault) {
          const auto* origin = m_tabs.findTab(tabId);
          if (!origin || !origin->capabilities().canLaunchApps)
            return;
          std::size_t index = 0;
          const auto [end, error] =
              std::from_chars(value.data(), value.data() + value.size(), index);
          if (error != std::errc{}
              || end != value.data() + value.size()
              || index >= m_applicationChooserApps.size()) {
            if (m_callbacks.onStatus)
              m_callbacks.onStatus("The selected application is no longer available");
            return;
          }
          GAppInfo* app = m_applicationChooserApps[index].get();
          if (setAsDefault) {
            GError* defaultError = nullptr;
            if (!filemanager::savePropertyDefaultApplication(
                    app,
                    m_applicationChooserMime,
                    &defaultError
                )) {
              if (m_callbacks.onStatus)
                m_callbacks.onStatus(
                    defaultError ? defaultError->message : "Could not save the default application"
                );
              g_clear_error(&defaultError);
            }
          }
          if (launchProtectedApplication(*origin, app, target))
            return;
          GError* launchError = nullptr;
          if (!launchApplicationForFile(app, target, &launchError)) {
            if (m_callbacks.onStatus)
              m_callbacks.onStatus(
                  launchError ? launchError->message
                              : "Could not open this file with the selected application"
              );
          } else {
            recordLocalOpen(*origin, target);
            if (!setAsDefault && m_callbacks.onStatus)
              m_callbacks.onStatus("");
          }
          g_clear_error(&launchError);
        }
    );
    auto* surface = m_callbacks.mainSurface ? m_callbacks.mainSurface() : nullptr;
    SearchPickerPopupRequest request{
        .title = "Open With",
        .options = std::move(options),
        .placeholder = "Search applications…",
        .emptyText = "No matching applications",
        .optionToggleChecked = false,
        .showCancelButton = true,
        .explicitConfirmation = true,
        .showAllApplicationsToggle = true,
        .preferredWidth = 500.0F,
        .preferredHeight = 500.0F,
        .nativeWindow = true,
        .nativeAppId = "dev.nythera.FileManager.OpenWith",
        .nativeParent = surface ? surface->xdgToplevel() : nullptr,
        .nativeParentSurface = surface ? surface->wlSurface() : nullptr
    };
    if (!m_applicationChooserMime.empty())
      request.optionToggleLabel = "Set as system default for this file type";
    m_applicationPicker->open(std::move(request));
  }

  bool
  FileLaunchController::launchOpenWithApp(std::size_t index, const std::filesystem::path& target) {
    const auto& tab = m_tabs.activeTab();
    if (!tab.capabilities().canLaunchApps
        || index >= m_openWithApplications.size()
        || target.empty())
      return false;
    if (launchProtectedApplication(tab, m_openWithApplications[index].get(), target))
      return true;
    GError* error = nullptr;
    if (!launchApplicationForFile(m_openWithApplications[index].get(), target, &error)) {
      if (m_callbacks.onStatus)
        m_callbacks.onStatus(
            error ? error->message : "Could not open this file with the selected application"
        );
    } else {
      recordLocalOpen(tab, target);
      if (m_callbacks.onStatus)
        m_callbacks.onStatus("");
    }
    g_clear_error(&error);
    return true;
  }

  void
  FileLaunchController::recordLocalOpen(const BrowserTab& tab, const std::filesystem::path& path) {
    if (m_callbacks.onFileOpened
        && !tab.administratorBrowsing
        && !tab.hasActiveAdminSession()
        && !tab.session.browsingTrash()
        && !tab.session.browsingArchive())
      m_callbacks.onFileOpened(path);
  }

  std::vector<std::string>
  FileLaunchController::externalToolTargets(external_tools::Tool tool) const {
    const auto& tab = m_tabs.activeTab();
    const auto& session = tab.session;
    if (session.browsingTrash() || !tab.capabilities().canRunExternalTools || session.loading())
      return {};
    if (tool == external_tools::Tool::Archive) {
      const auto path = tab.selectedPath();
      if (!path || tab.selectedPaths().size() != 1)
        return {};
      const auto entry = std::ranges::find(session.entries(), *path, &FileEntry::absPath);
      if (entry == session.entries().end()
          || !canRouteArchive(tab, *entry)
          || archiveType(*entry).empty())
        return {};
      return {path->string()};
    }
    if (tool == external_tools::Tool::Compare) {
      if (!m_callbacks.selectedPaths || !m_callbacks.selectedPathsOrdered)
        return {};
      const auto& selectedPaths = m_callbacks.selectedPaths();
      if (selectedPaths.size() != 2)
        return {};
      auto paths = m_callbacks.selectedPathsOrdered();
      if (tab.hasActiveAdminSession() && std::ranges::any_of(paths, [&](const std::string& path) {
            if (userCanReadPath(path)) {
              std::error_code error;
              return !std::filesystem::is_regular_file(path, error);
            }
            const auto entry = std::ranges::find(
                session.entries(),
                std::filesystem::path(path),
                &FileEntry::absPath
            );
            return entry == session.entries().end()
                || entry->isDir
                || (!entry->isSymlink && entry->type.starts_with("inode/"));
          }))
        return {};
      return paths;
    }
    return !tab.administratorBrowsing || userCanReadPath(session.path(), true)
        ? std::vector{session.path().string()}
        : std::vector<std::string>{};
  }

  std::vector<ContextMenuControlEntry> FileLaunchController::externalToolMenuRows() {
    namespace tools = external_tools;
    const auto& tab = m_tabs.activeTab();
    const auto caps = tab.capabilities();
    const auto archiveTargets = externalToolTargets(tools::Tool::Archive);
    const auto archiveEntry = archiveTargets.empty()
        ? tab.session.entries().end()
        : std::ranges::find(
              tab.session.entries(),
              std::filesystem::path(archiveTargets.front()),
              &FileEntry::absPath
          );
    const auto mime =
        archiveEntry == tab.session.entries().end() ? std::string{} : archiveType(*archiveEntry);
    const auto applications = tools::discover(mime);
    constexpr std::array labels{
        "Open Terminal Here",
        "Analyse Disk Usage…",
        "Compare Files…",
        "Open in Archive Manager…"
    };
    constexpr std::array fallbackGlyphs{"terminal-2", "chart-pie", "file-diff", "archive"};
    const auto iconsFor = [](GDesktopAppInfo* app) {
      auto names = applicationIconNames(G_APP_INFO(app));
      if (GIcon* icon = g_app_info_get_icon(G_APP_INFO(app)); G_IS_FILE_ICON(icon)) {
        if (char* path = g_file_get_path(g_file_icon_get_file(G_FILE_ICON(icon)))) {
          names.emplace_back(path);
          g_free(path);
        }
      }
      return names;
    };

    m_externalTools.clear();
    std::vector<ContextMenuControlEntry> rows;
    for (std::size_t i = 0; i < labels.size(); ++i) {
      const auto tool = static_cast<tools::Tool>(i);
      const auto& apps = applications[i];
      const auto targets =
          tool == tools::Tool::Archive ? archiveTargets : externalToolTargets(tool);
      const auto preferred = tools::preferredChoice(
          apps,
          tool,
          m_settings.toolPreference(tool),
          tool == tools::Tool::Archive && !mime.empty() ? mime.c_str() : nullptr
      );
      ContextMenuControlEntry entry{
          .id = tool == tools::Tool::Archive ? menu_id::kExternalArchiveToolRow
                                             : menu_id::kFirstToolMenuRow + static_cast<int>(i),
          .label = labels[i],
          .enabled = caps.canRunExternalTools
              && (preferred.app || !apps.choices.empty())
              && (tools::validTargets(tool, targets)
                  || (tool == tools::Tool::Compare
                      && tab.hasActiveAdminSession()
                      && targets.size() == 2)),
          .hasSubmenu = true,
          .attachSubmenuContent = true,
          .splitSubmenu = true,
          .gutterFallbackGlyph = fallbackGlyphs[i],
      };
      if (preferred.app)
        entry.gutterIconNames = iconsFor(preferred.app.get());
      if (entry.enabled) {
        if (preferred.app) {
          entry.id = menu_id::kFirstExternalToolApp + static_cast<int>(m_externalTools.size());
          entry.activateMainSection = true;
          m_externalTools.push_back({tool, {}, true});
        }
        for (const auto& choice : apps.choices) {
          const auto id = menu_id::kFirstExternalToolApp + static_cast<int>(m_externalTools.size());
          m_externalTools.push_back({tool, choice});
          entry.submenuEntries.push_back({
              .id = id,
              .label = applicationDisplayName(G_APP_INFO(choice.app.get())),
              .gutterIconNames = iconsFor(choice.app.get()),
              .gutterFallbackGlyph = fallbackGlyphs[i],
          });
        }
      }
      if (entry.submenuEntries.empty()) {
        entry.hasSubmenu = false;
        entry.splitSubmenu = false;
      }
      rows.push_back(std::move(entry));
    }
    return rows;
  }

  std::pair<external_tools::Choice, external_tools::Choice>
  FileLaunchController::primaryToolChoices(
      external_tools::Tool tool,
      const std::string& mime
  ) const {
    const auto apps = external_tools::discover(mime)[static_cast<std::size_t>(tool)];
    auto choice = external_tools::explicitChoice(
        tool,
        m_settings.toolPreference(tool),
        mime.empty() ? nullptr : mime.c_str()
    );
    auto fallback = external_tools::preferredChoice(apps, tool, {});
    if (!fallback.app && !apps.choices.empty())
      fallback = apps.choices.front();
    return {std::move(choice), std::move(fallback)};
  }

  void FileLaunchController::openTerminalHere(const std::filesystem::path& directory) {
    constexpr auto tool = external_tools::Tool::Terminal;
    const auto& tab = m_tabs.activeTab();
    const std::array targets{directory.native()};
    if (!tab.capabilities().canRunExternalTools
        || tab.session.loading()
        || (tab.administratorBrowsing && !userCanReadPath(directory, true))
        || !external_tools::validTargets(tool, targets)) {
      if (m_callbacks.onStatus)
        m_callbacks.onStatus("Could not open a terminal in this folder");
      return;
    }
    const auto [choice, fallback] = primaryToolChoices(tool);
    g_autoptr(GError) error = nullptr;
    const bool launched = launchToolChoice(choice, fallback, tool, targets, &error);
    if (m_callbacks.onStatus)
      m_callbacks.onStatus(
          launched    ? ""
              : error ? error->message
                      : "No terminal application is available"
      );
  }

  bool FileLaunchController::launchExternalTool(std::size_t index) {
    if (!m_tabs.activeTab().capabilities().canRunExternalTools || index >= m_externalTools.size())
      return false;
    auto [tool, choice, primary] = m_externalTools[index];
    const auto targets = externalToolTargets(tool);
    const auto& tab = m_tabs.activeTab();
    external_tools::Choice fallback;
    if (primary) {
      std::string mime;
      if (tool == external_tools::Tool::Archive && !targets.empty()) {
        const auto entry = std::ranges::find(
            tab.session.entries(),
            std::filesystem::path(targets.front()),
            &FileEntry::absPath
        );
        if (entry != tab.session.entries().end())
          mime = archiveType(*entry);
      }
      std::tie(choice, fallback) = primaryToolChoices(tool, mime);
    }
    if (tab.hasActiveAdminSession()
        && tool == external_tools::Tool::Compare
        && targets.size() == 2
        && std::ranges::any_of(targets, [](const auto& path) { return !userCanReadPath(path); })) {
      auto prepare = [this, id = tab.id](
                         const std::filesystem::path& path,
                         std::function<void(const std::filesystem::path&)> ready
                     ) {
        if (userCanReadPath(path))
          ready(path);
        else
          m_protectedFiles.openFile(id, path, std::move(ready));
      };
      prepare(
          targets.front(),
          [prepare, second = targets.back(), choice, fallback, status = m_callbacks.onStatus](
              const auto& first
          ) {
            prepare(second, [first, choice, fallback, status](const auto& last) {
              const std::array paths{first.string(), last.string()};
              g_autoptr(GError) error = nullptr;
              const bool launched =
                  launchToolChoice(choice, fallback, external_tools::Tool::Compare, paths, &error);
              if (status)
                status(
                    launched
                        ? "Opened comparison. Use Save Changes Back for edited temporary copies."
                        : (error ? error->message : "Could not open the comparison.")
                );
            });
          }
      );
      return true;
    }
    GError* error = nullptr;
    if (launchToolChoice(choice, fallback, tool, targets, &error)) {
      if (m_callbacks.onStatus)
        m_callbacks.onStatus("");
    } else if (m_callbacks.onStatus) {
      m_callbacks.onStatus(error ? error->message : "Could not launch the selected tool");
    }
    g_clear_error(&error);
    return true;
  }

  bool FileLaunchController::openArchiveExternally(
      const BrowserTab& tab,
      const FileEntry& entry,
      bool nativeAvailable,
      bool afterNativeFailure
  ) {
    namespace tools = external_tools;
    if (!canRouteArchive(tab, entry, afterNativeFailure)
        || (nativeAvailable && !m_settings.preferExternalArchives()))
      return false;
    const auto mime = archiveType(entry);
    const std::array targets{entry.absPath.string()};
    if (mime.empty() || !tools::validTargets(tools::Tool::Archive, targets))
      return false;
    constexpr auto tool = tools::Tool::Archive;
    const auto apps = tools::discover(mime)[static_cast<std::size_t>(tool)];
    auto choice = tools::explicitChoice(tool, m_settings.toolPreference(tool), mime.c_str());
    if (!choice.app) {
      const auto id = m_settings.fileAssociation(mime);
      choice =
          tools::explicitChoice(tool, {tools::Preference::Mode::Application, id}, mime.c_str());
    }
    const auto fallback = tools::preferredChoice(apps, tool, {});
    if (archiveOpenRoute(
            nativeAvailable,
            m_settings.preferExternalArchives(),
            choice.app || fallback.app
        )
        != ArchiveOpenRoute::External)
      return false;
    g_autoptr(GError) error = nullptr;
    if (!launchToolChoice(choice, fallback, tool, targets, &error))
      return false;
    recordLocalOpen(tab, entry.absPath);
    if (m_callbacks.onStatus)
      m_callbacks.onStatus("");
    return true;
  }

  bool FileLaunchController::launchProtectedApplication(
      const BrowserTab& tab,
      GAppInfo* app,
      const std::filesystem::path& path
  ) {
    if (!tab.administratorBrowsing || userCanReadPath(path))
      return false;
    auto application = std::shared_ptr<GAppInfo>(G_APP_INFO(g_object_ref(app)), g_object_unref);
    m_protectedFiles.openFile(
        tab.id,
        path,
        [application, status = m_callbacks.onStatus](const auto& temporary) {
          g_autoptr(GError) error = nullptr;
          const bool opened = launchApplicationForFile(application.get(), temporary, &error);
          if (status)
            status(
                opened ? "Opened a temporary copy. Use Save Changes Back to update the original."
                       : (error ? error->message : "Could not open the temporary copy.")
            );
        }
    );
    return true;
  }

  void FileLaunchController::openProtectedFileWithDefault(
      TabId tabId,
      const std::filesystem::path& path
  ) {
    m_protectedFiles.openFile(tabId, path, [this, tabId](const auto& temporary) {
      g_autoptr(GFile) file = g_file_new_for_path(temporary.c_str());
      launchFileUri(
          tabId,
          file,
          "Opened a temporary copy. Use Save Changes Back to update the original."
      );
    });
  }

  void FileLaunchController::launchFileUri(
      TabId tabId,
      GFile* target,
      std::string success,
      std::function<void()> onSuccess
  ) {
    struct LaunchRequest {
      FileLaunchController* controller;
      std::weak_ptr<bool> alive;
      TabId tabId;
      std::string success;
      std::function<void()> onSuccess;
      std::string uriText;

      void finish(bool launched, const GError* error) {
        if (launched) {
          Logger("files-launch").debug("Application launch completed for '{}'", uriText);
        } else {
          Logger("files-launch")
              .warn(
                  "Application launch failed for '{}': {}",
                  uriText,
                  error ? error->message : "unknown error"
              );
        }
        if (const auto locked = alive.lock(); locked && *locked) {
          if (launched && onSuccess)
            onSuccess();
          std::string message =
              launched ? std::move(success) : (error ? error->message : "Could not open this file");
          if (tabId == controller->m_tabs.activeTabId()) {
            if (controller->m_callbacks.onStatus)
              controller->m_callbacks.onStatus(std::move(message));
          } else if (auto* tab = controller->m_tabs.findTab(tabId)) {
            tab->lastStatusMessage = std::move(message);
          }
        }
      }

      static void launch(
          LaunchRequest* pending,
          GFile* file,
          const std::string& mime = {},
          bool inferredMime = false
      ) {
        const auto life = pending->alive.lock();
        if (!life || !*life) {
          delete pending;
          return;
        }
        g_autofree char* uri = g_file_get_uri(file);
        g_autofree char* localPath = g_file_get_path(file);
        pending->uriText = uri ? uri : "";
        const auto appOverride = application_associations::installedApplication(
            pending->controller->m_settings.fileAssociation(mime),
            !localPath
        );
        const auto app = appOverride ? appOverride
            : inferredMime           ? application_associations::systemDefault(mime, !localPath)
                                     : application_associations::App{};
        if (app) {
          const char* appId = g_app_info_get_id(app.get());
          Logger("files-launch")
              .debug(
                  "Launching '{}' with application '{}'",
                  pending->uriText,
                  appId ? appId : "unknown"
              );
          if (!appOverride && inferredMime && localPath) {
            g_autoptr(GError) error = nullptr;
            const bool launched =
                pending->controller->launchApplicationForFile(app.get(), localPath, &error);
            pending->finish(launched, error);
            delete pending;
            return;
          }
          GList uris{uri, nullptr, nullptr};
          g_app_info_launch_uris_async(
              app.get(),
              &uris,
              nullptr,
              nullptr,
              [](GObject* source, GAsyncResult* result, gpointer data) {
                std::unique_ptr<LaunchRequest> request(static_cast<LaunchRequest*>(data));
                g_autoptr(GError) error = nullptr;
                const bool launched =
                    g_app_info_launch_uris_finish(G_APP_INFO(source), result, &error);
                request->finish(launched, error);
              },
              pending
          );
          return;
        }
        Logger("files-launch").debug("Launching '{}' with default application", pending->uriText);
        g_app_info_launch_default_for_uri_async(
            uri,
            nullptr,
            nullptr,
            [](GObject*, GAsyncResult* result, gpointer data) {
              std::unique_ptr<LaunchRequest> request(static_cast<LaunchRequest*>(data));
              g_autoptr(GError) error = nullptr;
              const bool launched = g_app_info_launch_default_for_uri_finish(result, &error);
              request->finish(launched, error);
            },
            pending
        );
      }
    };

    auto* request =
        new LaunchRequest{this, m_alive, tabId, std::move(success), std::move(onSuccess)};
    g_file_query_info_async(
        target,
        G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
        G_FILE_QUERY_INFO_NONE,
        G_PRIORITY_DEFAULT,
        nullptr,
        [](GObject* source, GAsyncResult* result, gpointer data) {
          auto* file = G_FILE(source);
          g_autoptr(GFileInfo) info = g_file_query_info_finish(file, result, nullptr);
          const char* mime = info ? g_file_info_get_content_type(info) : nullptr;
          const bool zeroSize = mime && g_str_equal(mime, "application/x-zerosize");
          g_autofree char* basename = !mime || zeroSize ? g_file_get_basename(file) : nullptr;
          g_autofree char* guessed =
              basename ? g_content_type_guess(basename, nullptr, 0, nullptr) : nullptr;
          LaunchRequest::launch(
              static_cast<LaunchRequest*>(data),
              file,
              !mime || zeroSize ? (guessed ? guessed : "") : mime,
              zeroSize
          );
        },
        request
    );
  }

  bool FileLaunchController::launchApplicationForFile(
      GAppInfo* app,
      const std::filesystem::path& path,
      GError** error
  ) {
    if (!app || path.empty()) {
      g_set_error_literal(
          error,
          G_IO_ERROR,
          G_IO_ERROR_INVALID_ARGUMENT,
          "No application or file was selected."
      );
      return false;
    }
    GFile* file = g_file_new_for_path(path.c_str());
    GList files{file, nullptr, nullptr};
    char* uri = g_file_get_uri(file);
    GList uris{uri, nullptr, nullptr};
    const char* appId = g_app_info_get_id(app);
    Logger("files-launch")
        .debug("Launching '{}' with application '{}'", path.string(), appId ? appId : "unknown");
    const gboolean launched = g_app_info_supports_files(app)
        ? g_app_info_launch(app, &files, nullptr, error)
        : g_app_info_launch_uris(app, &uris, nullptr, error);
    if (launched == FALSE) {
      Logger("files-launch")
          .warn(
              "Application launch failed for '{}' ({}): {}",
              path.string(),
              appId ? appId : "unknown",
              (error && *error) ? (*error)->message : "unknown error"
          );
    }
    g_free(uri);
    g_object_unref(file);
    return launched == TRUE;
  }

} // namespace filemanager

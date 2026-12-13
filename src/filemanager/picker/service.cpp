#include "filemanager/picker/service.h"

#include "app/main_loop.h"
#include "app/timer_poll_source.h"
#include "config/config_poll_source.h"
#include "config/config_service.h"
#include "core/files/display_text.h"
#include "core/input/key_symbols.h"
#include "core/input/keybind_matcher.h"
#include "core/timer_manager.h"
#include "core/ui_phase.h"
#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/app/gio_poll_source.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/config/recent_activity_store.h"
#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/interaction/file_interaction.h"
#include "filemanager/picker/address_bar_preferences.h"
#include "filemanager/picker/chooser_policy.h"
#include "filemanager/places/places_model.h"
#include "filemanager/preview/file_preview.h"
#include "filemanager/preview/thumbnail_provider.h"
#include "filemanager/ui/standard_toggle.h"
#include "filemanager/views/file_list_columns.h"
#include "filemanager/views/file_list_header.h"
#include "filemanager/views/file_view_items.h"
#include "filemanager/views/file_view_zoom.h"
#include "filemanager/views/folder_columns.h"
#include "filemanager/window/files_appearance_controller.h"
#include "filemanager/window/files_window_chrome.h"
#include "filemanager/window/window_move_area.h"
#include "filemanager/workspace/browser_tab.h"
#include "i18n/i18n_service.h"
#include "net/http_client.h"
#include "render/gl_shared_context.h"
#include "render/render_context.h"
#include "render/scene/input_area.h"
#include "render/scene/input_dispatcher.h"
#include "theme/theme_service.h"
#include "ui/builders.h"
#include "ui/controls/context_menu_popup.h"
#include "ui/controls/joined_action_row.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/select_dropdown_popup.h"
#include "ui/controls/separator.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/dialogs/file_entry_row.h"
#include "ui/dialogs/file_entry_tile.h"
#include "ui/dialogs/file_icon.h"
#include "ui/tooltip/tooltip_manager.h"
#include "wayland/key_repeat_poll_source.h"
#include "wayland/text_input_service.h"
#include "wayland/toplevel_surface.h"
#include "wayland/wayland_connection.h"
#include "wayland/wayland_extension.h"
#include "xdg-foreign-unstable-v2-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <clocale>
#include <cmath>
#include <format>
#include <linux/input-event-codes.h>
#include <ranges>
#include <stdexcept>
#include <unordered_set>

namespace filemanager::picker {
  namespace fs = std::filesystem;

  namespace {
    constexpr float kSidebarWidth = 180.0F;

    class ForeignParent final : public WaylandExtension {
    public:
      explicit ForeignParent(WaylandConnection&) {}
      void onGlobal(wl_registry* registry, std::uint32_t name, std::string_view interface, std::uint32_t) override {
        if (!m_importer && interface == zxdg_importer_v2_interface.name) {
          m_name = name;
          m_importer = static_cast<zxdg_importer_v2*>(wl_registry_bind(registry, name, &zxdg_importer_v2_interface, 1));
        }
      }
      void onGlobalRemove(std::uint32_t name) override {
        if (name == m_name)
          releaseGlobals();
      }
      void releaseGlobals() override {
        if (m_importer)
          zxdg_importer_v2_destroy(std::exchange(m_importer, nullptr));
      }
      zxdg_imported_v2* import(std::string_view handle) const {
        if (!m_importer || !handle.starts_with("wayland:") || handle.size() == 8)
          return nullptr;
        return zxdg_importer_v2_import_toplevel(m_importer, std::string(handle.substr(8)).c_str());
      }

    private:
      zxdg_importer_v2* m_importer = nullptr;
      std::uint32_t m_name = 0;
    };

    void showNode(Node& node, bool show) {
      node.setVisible(show);
      node.setParticipatesInLayout(show);
    }

    std::unique_ptr<Button> makeToolbarButton(
        std::string_view text, std::string_view glyph, std::string_view tooltip, std::function<void()> action,
        Button** out = nullptr
    ) {
      auto button = chrome::makeGhostToolbarButton(text, std::move(action), out);
      if (!glyph.empty())
        button->setGlyph(glyph);
      if (!tooltip.empty())
        button->setTooltip(tooltip);
      return button;
    }

    struct Environment {
      ConfigService config{ConfigService::SettingsAccess::InheritanceOnly};
      FileManagerSettings settings{config};
      FilesRuntimeState state;
      PlacesModel places;
      RecentActivityStore recent;
      WaylandConnection wayland;
      TextInputService textInput;
      GlSharedContext gl;
      RenderContext render;
      HttpClient http;
      nythera::theme::ThemeService theme{config, http};
      FileWatcher watcher;
      FilesAppearanceController appearance{config, settings, theme,
                                           render, watcher,  [this] {
        appearance.applyThemeAndAppearance(); }};
      ThumbnailService thumbnails{
          ThumbnailService::CacheBackend::FreedesktopPng, preview::provideThumbnail, "Nythera Files"
      };
      unsigned workers = 0;

      Environment() {
        const auto stateDir = state.stateDir();
        recent.setStoragePath(stateDir / "history/recent_activity.json");
        recent.setLockPath(stateDir / "locks/recent_activity.json.lock");
        recent.setRetention(settings.recentRetention());
        wayland.setTextInputService(&textInput);
        wayland.connect();
        if (!wayland.hasXdgShell())
          throw std::runtime_error("The file picker needs a Wayland session with xdg-shell.");
        gl.initialize(wayland.display());
        render.initialize(gl);
        render.setTextBaseDirection(i18n::Service::instance().rtl());
        TooltipManager::instance().initialize(wayland, &config, &render);
        appearance.applyThemeAndAppearance();
        theme.setResolvedCallback([this](const auto& palette, std::string_view) {
          appearance.applyFilesPalette(palette);
        });
      }
      ~Environment() { TooltipManager::instance().shutdown(); }
    };

    TabViewState initialView(const PickerPreferences& preferences) {
      TabViewState view;
      view.setMode(static_cast<BrowseViewMode>(preferences.view));
      view.showHidden = preferences.hidden;
      view.sortField = preferences.sortField;
      view.sortOrder = preferences.descending ? FileDialogSortOrder::Descending : FileDialogSortOrder::Ascending;
      view.viewScale = view.gridScale = static_cast<float>(preferences.zoom) / 100.F;
      return view;
    }

    class PickerWindow final : public VirtualGridAdapter {
    public:
      PickerWindow(Environment& environment, FileChooserRequest request, std::shared_ptr<FileChooserCall> call);
      ~PickerWindow() override;
      wl_surface* surface() const { return m_surface.wlSurface(); }
      bool ownsKeyboard(wl_surface* focused) const {
        return focused == surface()
            || m_previewDialog.ownsSurface(focused)
            || m_addressBarPopup.ownsSurface(focused)
            || (m_dropdown.isSelectDropdownOpen() && focused == m_dropdown.wlSurface());
      }
      bool closed() const { return m_closed && m_sync == nullptr; }
      bool pointer(const PointerEvent& event);
      void keyboard(const KeyboardEvent& event);
      void newInput(std::uint32_t serial) {
        m_addressBarMenu.cancelListing();
        m_addressBarInputSerial = serial;
      }
      void reloadAddressBarSettings();
      void refreshPlaces() {
        m_placesDirty = true;
        m_surface.requestLayout();
      }
      void redraw() {
        m_surface.requestUpdate();
        if (m_previewDialog.isOpen())
          m_previewDialog.requestLayout();
      }
      void stop();

    private:
      DirectorySession::Callbacks directoryCallbacks();
      AddressBarMenuController::Callbacks addressBarMenuCallbacks();
      void build();
      std::unique_ptr<Flex> buildAppBar();
      void addWindowResizeAreas(Flex& root);
      void layoutWindowDragAreas(Renderer& renderer, float width, float height);
      void frame(bool layout);
      void updatePlaces();
      void updatePlacesSelection();
      void updateCrumbs();
      void updateNavigationControls();
      void setLocationEditMode(bool editing);
      void toggleSearchBar(std::optional<bool> show = std::nullopt);
      void toggleNewFolderBar(std::optional<bool> show = std::nullopt);
      void togglePreview();
      void syncViewSelector();
      void applyViewScale();
      void refreshEntries();
      const FileEntry* previewEntry() const;
      void openQuickLook();
      void navigate(const fs::path& path, bool history = true);
      void revisit(bool forward);
      void search(const std::string& query);
      void select(std::optional<std::size_t> index);
      void activate(std::size_t index);
      void selectionChanged();
      void setView(BrowseViewMode mode);
      void setFilter(std::size_t index);
      void setShowAllFiles(bool show);
      void accept();
      void showError(const std::string& message);
      void finish(std::vector<fs::path> paths, const fs::path& directory);
      void createFolder(const std::string& name);
      void endModal(std::function<void(bool)> ready);
      bool isOpen() const { return m_request.mode == FileChooserMode::Open; }
      bool folderOnly() const { return m_request.directory || m_request.mode == FileChooserMode::SaveFiles; }
      bool multiple() const { return isOpen() && m_request.multiple; }
      bool gridMode() const { return m_listHeader.gridMode(); }
      bool filterEntry(const FileEntry& item) const;
      const FileEntry& entry(std::size_t index) const { return m_tab.session.entries().at(m_visible.at(index)); }
      std::size_t itemCount() const override { return m_visible.size(); }
      std::optional<bool> selectedState(std::size_t index) const override {
        return m_tab.isPathSelected(entry(index).absPath.string());
      }
      std::unique_ptr<Node> createTile() override;
      void bindTile(Node& tile, std::size_t index, bool selected, bool hovered) override;
      void onActivate(std::size_t index) override;
      std::string itemTooltip(std::size_t index) const override {
        return sanitizeFilenameForDisplay(entry(index).name);
      }
      std::vector<fs::path> selected() const;
      fs::path destination() const;

      Environment& m_env;
      FileChooserRequest m_request;
      std::shared_ptr<FileChooserCall> m_call;
      PickerPreferences m_preferences;
      BrowserTab m_tab;
      AnimationManager m_animations;
      ToplevelSurface m_surface;
      InputDispatcher m_input;
      SelectDropdownPopup m_dropdown;
      ContextMenuPopup m_addressBarPopup;
      AddressBarMenuController m_addressBarMenu;
      FileListHeaderController m_listHeader;
      FilePreview m_preview;
      ModalDialogHost m_previewDialog;
      FilePreview m_quickLook;
      Flex* m_quickLookContent = nullptr;
      std::unique_ptr<Flex> m_root;
      std::unique_ptr<FolderColumns> m_columns;
      Flex* m_appBar = nullptr;
      InputArea* m_windowMoveArea = nullptr;
      std::array<InputArea*, chrome::kWindowResizeHandles.size()> m_windowResizeAreas{};
      Flex* m_places = nullptr;
      std::vector<std::pair<Button*, fs::path>> m_placeButtons;
      AddressBar* m_addressBar = nullptr;
      Separator* m_headerDivider = nullptr;
      Flex* m_searchBar = nullptr;
      Flex* m_newFolderBar = nullptr;
      Flex* m_previewDivider = nullptr;
      Flex* m_previewNode = nullptr;
      VirtualGridView* m_grid = nullptr;
      Input* m_search = nullptr;
      Input* m_name = nullptr;
      Input* m_newFolder = nullptr;
      Button* m_backButton = nullptr;
      Button* m_forwardButton = nullptr;
      Button* m_upButton = nullptr;
      std::array<Button*, 3> m_viewButtons{};
      Button* m_searchButton = nullptr;
      Button* m_newFolderButton = nullptr;
      Button* m_previewButton = nullptr;
      Button* m_accept = nullptr;
      Label* m_status = nullptr;
      Renderer* m_renderer = nullptr;
      std::vector<std::size_t> m_visible;
      std::vector<FileFilter> m_filters;
      std::size_t m_activeFilter = 0;
      std::vector<std::pair<std::string, std::string>> m_choices;
      std::optional<SaveTargets> m_confirm;
      std::optional<fs::path> m_lastClickPath;
      std::uint32_t m_clickTime = 0;
      std::uint32_t m_lastClickTime = 0;
      std::uint32_t m_modifiers = 0;
      std::uint32_t m_pointerSerial = 0;
      std::uint32_t m_addressBarInputSerial = 0;
      zxdg_imported_v2* m_parent = nullptr;
      ToplevelSurface::ModalManager m_modalManager;
      ToplevelSurface::ModalHint m_modal;
      wl_callback* m_sync = nullptr;
      std::function<void(bool)> m_modalReply;
      std::shared_ptr<int> m_alive = std::make_shared<int>(0);
      bool m_closed = false;
      bool m_placesDirty = true;
      bool m_crumbsDirty = true;
      bool m_editingLocation = false;
      bool m_checkingStart = false;
      bool m_fallbackHome = false;
      std::optional<std::string> m_nativeName;
      bool m_busy = false;
      bool m_pointerSelection = false;
      bool m_showAllFiles = false;
      std::string m_acceptLabel;
    };

    PickerWindow::PickerWindow(Environment& env, FileChooserRequest request, std::shared_ptr<FileChooserCall> call)
        : m_env(env), m_request(std::move(request)), m_call(std::move(call)),
          m_preferences(env.settings.pickerPreferences()),
          m_tab(1, fs::path(g_get_home_dir()), initialView(m_preferences), directoryCallbacks(), {}),
          m_surface(env.wayland), m_dropdown(env.wayland, env.render), m_addressBarPopup(env.wayland, env.render),
          m_addressBarMenu(addressBarMenuCallbacks()),
          m_listHeader(
              env.settings, env.wayland, m_input,
              FileListHeaderController::Callbacks{
                  .onViewStateChanged =
                      [this] {
                        m_tab.viewState.setMode(m_listHeader.mode());
                        m_tab.viewState.sortField = m_listHeader.sortField();
                        m_tab.viewState.sortOrder = m_listHeader.sortOrder();
                        m_tab.viewState.viewScale = m_listHeader.viewScale();
                        if (m_listHeader.gridMode())
                          m_tab.viewState.gridScale = m_listHeader.viewScale();
                      },
                  .onResizePreviewChanged = [this] { m_surface.requestLayout(); },
                  .onSortChanged =
                      [this] {
                        m_tab.viewState.sortField = m_listHeader.sortField();
                        m_tab.viewState.sortOrder = m_listHeader.sortOrder();
                        m_tab.session.sortEntries();
                        refreshEntries();
                      },
                  .onViewModeOrScaleChanged = [this] { applyViewScale(); },
                  .onRequestLayout = [this] { m_surface.requestLayout(); },
                  .onRequestRedraw = [this] { redraw(); },
                  .onStatus = [this](const std::string& status) { showError(status); },
                  .canHandlePointer = [this] { return !m_closed && !m_previewDialog.isOpen(); },
                  .canAdjustScale = [this] { return !m_closed; },
                  .pointerSerial = [this] { return m_pointerSerial; },
                  .measureColumn = {},
                  .openHeaderMenu = {},
              }
          ),
          m_preview(env.thumbnails, [this] { redraw(); }), m_previewDialog(
                                                               env.wayland, env.render, env.settings, env.state,
                                                               {.defaultParent = [this] { return &m_surface; },
                                                                .isMainWindowOpen = [this] { return !m_closed; },
                                                                .mainSurface = [this] { return &m_surface; }}
                                                           ),
          m_quickLook(env.thumbnails, [this] { m_previewDialog.requestLayout(); }) {
      if (m_request.currentFilter) {
        auto i = std::ranges::find(m_request.filters, *m_request.currentFilter);
        m_activeFilter = static_cast<std::size_t>(i - m_request.filters.begin());
        if (i == m_request.filters.end())
          m_request.filters.push_back(*m_request.currentFilter);
      }
      for (const auto& filter : m_request.filters)
        m_filters.emplace_back(filter.patterns);
      if (!m_request.currentFilter && m_request.mode == FileChooserMode::Save)
        m_activeFilter = matchingChooserFilter(m_request.currentName, m_filters, 0).value_or(0);
      m_acceptLabel = m_request.acceptLabel.empty() ? (isOpen() ? (folderOnly() ? "Select" : "Open") : "Save")
                                                    : m_request.acceptLabel;

      m_surface.setRenderContext(&env.render);
      m_surface.setAnimationManager(&m_animations);
      m_surface.setConfigureCallback([this](std::uint32_t, std::uint32_t) { m_surface.requestLayout(); });
      m_surface.setClosedCallback([this] { stop(); });
      m_surface.setPrepareFrameCallback([this](bool update, bool layout) {
        if (update || layout)
          frame(layout);
      });
      const auto& outputs = env.wayland.outputs();
      if (!m_surface.initialize(
              outputs.empty() ? nullptr : outputs.front().output,
              {.width = 960,
               .height = 620,
               .minWidth = 640,
               .minHeight = 440,
               .title = m_request.title.empty() ? m_acceptLabel + " — Nythera Files" : m_request.title,
               .appId = "dev.nythera.FileManager.Picker"}
          ))
        throw std::runtime_error("Could not create the file picker window.");
      m_input.setTextInputContext(surface(), &env.textInput);
      m_input.setCursorShapeCallback([this](std::uint32_t serial, std::uint32_t shape) {
        m_env.wayland.setCursorShape(serial, static_cast<wp_cursor_shape_device_v1_shape>(shape));
      });
      m_listHeader.loadInitialState();
      m_listHeader.setDirectoryScales(m_tab.viewState.viewScale, m_tab.viewState.gridScale);
      m_listHeader.applyTabViewState(m_tab.viewState, false);
      build();
      m_tab.applyBrowsingViewOptions();
      auto start = m_request.currentFolder;
      if (!start && m_preferences.startLast)
        start = env.state.loadLastPickerFolder();
      m_checkingStart = start && *start != fs::path(g_get_home_dir());
      navigate(start.value_or(fs::path(g_get_home_dir())), false);

      m_parent = env.wayland.extension<ForeignParent>().import(m_request.parentWindow);
      if (m_parent) {
        static const zxdg_imported_v2_listener listener{.destroyed = [](void* data, zxdg_imported_v2* imported) {
          auto& window = *static_cast<PickerWindow*>(data);
          zxdg_imported_v2_destroy(imported);
          window.m_parent = nullptr;
          window.m_modal.reset();
        }};
        zxdg_imported_v2_add_listener(m_parent, &listener, this);
        zxdg_imported_v2_set_parent_of(m_parent, surface());
        if (m_request.modal) {
          m_modalManager = ToplevelSurface::bindModalManager(env.wayland);
          m_modal = m_surface.createModalHint(m_modalManager.get());
        }
      }
      m_call->setCloseCallback([this] { m_closed = true; });
      m_call->setReplyBarrier([this](auto ready) { endModal(std::move(ready)); });
    }

    PickerWindow::~PickerWindow() {
      m_call->setCloseCallback({});
      m_call->setReplyBarrier({});
      m_alive.reset();
      m_addressBarMenu.close();
      m_tab.shutdown();
      m_previewDialog.forceCloseImmediate();
      m_quickLook.detach();
      m_preview.detach();
      m_listHeader.detachUi();
      m_dropdown.closeSelectDropdown();
      m_input.setTextInputContext(nullptr, nullptr);
      m_input.setSceneRoot(nullptr);
      m_surface.setSceneRoot(nullptr);
      if (m_sync)
        wl_callback_destroy(m_sync);
      if (m_modalReply)
        m_modalReply(false);
      m_modal.reset();
      if (m_parent)
        zxdg_imported_v2_destroy(m_parent);
    }

    void PickerWindow::endModal(std::function<void(bool)> ready) {
      m_addressBarMenu.close();
      if (!m_modal) {
        ready(true);
        return;
      }
      m_modal.reset();
      m_sync = wl_display_sync(m_env.wayland.display());
      if (!m_sync) {
        ready(false);
        return;
      }
      m_modalReply = std::move(ready);
      static const wl_callback_listener listener{.done = [](void* data, wl_callback* callback, std::uint32_t) {
        auto& window = *static_cast<PickerWindow*>(data);
        wl_callback_destroy(callback);
        window.m_sync = nullptr;
        std::exchange(window.m_modalReply, {})(true);
      }};
      wl_callback_add_listener(m_sync, &listener, this);
    }

    void PickerWindow::stop() {
      m_call->cancel();
      m_closed = true;
    }

    AddressBarMenuController::Callbacks PickerWindow::addressBarMenuCallbacks() {
      using Context = AddressBarMenuController::Context;
      return {
          .currentContext = [this] -> std::optional<Context> {
            if (m_closed || m_crumbsDirty)
              return std::nullopt;
            return Context{
                m_tab.id, m_tab.session.location(), m_addressBarInputSerial,
                !m_dropdown.isSelectDropdownOpen() && !m_previewDialog.isOpen()
            };
          },
          .listChildren = [this](
                              const auto& parent, auto complete
                          ) { return m_tab.session.listChildDirectories(parent, std::move(complete)); },
          .showPopup =
              [this](auto rows, const Node& trigger, auto serial, bool keyboard, auto activate) {
                m_input.pointerLeave();
                TooltipManager::instance().forceDestroy();
                m_addressBarPopup.setHighlightOnOpen(keyboard);
                m_addressBarPopup.setOnActivate([activate = std::move(activate)](const auto& entry) {
                  activate(entry.id);
                });
                auto request =
                    addressBarMenuRequest(std::move(rows), trigger, serial, static_cast<float>(m_surface.width()));
                request.parent = {
                    .xdgSurface = m_surface.xdgSurface(),
                    .output = m_env.wayland.outputForSurface(surface()),
                    .wlSurface = surface(),
                };
                m_addressBarPopup.open(std::move(request));
              },
          .closePopup = [this] { m_addressBarPopup.close(); },
          .navigate = [this](const auto& child, bool) { navigate(child.target.path); },
      };
    }

    DirectorySession::Callbacks PickerWindow::directoryCallbacks() {
      return {
          .sortField = [this] { return m_tab.viewState.sortField; },
          .sortOrder = [this] { return m_tab.viewState.sortOrder; },
          .searchSortField = [this] { return m_tab.viewState.sortField; },
          .searchSortOrder = [this] { return m_tab.viewState.sortOrder; },
          .onBeforeNavigate = [this](const fs::path&, bool) { m_tab.clearSelection(); },
          .onAfterNavigatePathSet =
              [this](const fs::path&, bool) {
                m_crumbsDirty = true;
                updatePlacesSelection();
                updateNavigationControls();
                m_surface.requestLayout();
              },
          .onEnumerateStarted = [this](const fs::path&, bool) { refreshEntries(); },
          .onEntriesLoaded = [this](bool) { refreshEntries(); },
          .onEntriesChanged = [this] { refreshEntries(); },
          .onEntryChangedAt = [this](std::size_t) { refreshEntries(); },
          .onStatus = [this](const std::string& status) { showError(status); },
          .onEnumerateFailed =
              [this](const std::string& status) {
                m_fallbackHome = std::exchange(m_checkingStart, false);
                showError(status);
              },
          .recentItems =
              [this] {
                m_env.recent.load();
                return m_env.recent.recentItems();
              },
      };
    }

    std::unique_ptr<Flex> PickerWindow::buildAppBar() {
      auto appBar = std::make_unique<Flex>();
      m_appBar = appBar.get();
      chrome::styleAppBar(*appBar);

      m_windowMoveArea =
          static_cast<InputArea*>(appBar->addChild(makeWindowMoveArea(m_input, m_surface, m_env.wayland)));
      appBar->addChild(chrome::buildBrandMark());

      auto divider = std::make_unique<Box>();
      divider->setHitTestVisible(false);
      divider->setFrameSize(1.0F, 18.0F);
      divider->setFill(colorSpecFromRole(ColorRole::OutlineVariant));
      appBar->addChild(std::move(divider));

      auto titleLabel = std::make_unique<Label>();
      titleLabel->setHitTestVisible(false);
      titleLabel->setText(m_request.title.empty() ? m_acceptLabel : m_request.title);
      titleLabel->setFontSize(Style::fontSizeBody);
      titleLabel->setFontWeight(FontWeight::SemiBold);
      titleLabel->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
      titleLabel->setMaxLines(1);
      titleLabel->setFlexGrow(1.0F);
      appBar->addChild(std::move(titleLabel));

      auto closeBtn = makeToolbarButton("", "x", "Close", [this] { stop(); });
      closeBtn->useDialogCloseAction();
      appBar->addChild(std::move(closeBtn));
      return appBar;
    }

    void PickerWindow::addWindowResizeAreas(Flex& root) {
      chrome::addWindowResizeAreas(
          root, m_windowResizeAreas, m_input, [this] { return m_surface.xdgToplevel(); }, m_env.wayland
      );
    }

    void PickerWindow::layoutWindowDragAreas(Renderer& renderer, float width, float height) {
      if (m_windowMoveArea && m_appBar) {
        m_windowMoveArea->setSize(m_appBar->width(), m_appBar->height());
        m_windowMoveArea->layout(renderer);
      }
      chrome::layoutWindowResizeAreas(renderer, m_windowResizeAreas, width, height);
    }

    void PickerWindow::build() {
      m_root = std::make_unique<Flex>();
      m_root->setDirection(FlexDirection::Horizontal);
      m_root->setAlign(FlexAlign::Stretch);
      m_root->setGap(chrome::kPaneGap);
      m_root->setPadding(chrome::kWindowPadding);
      m_root->setFill(colorSpecFromRole(
          ColorRole::SurfaceContainerLow,
          detachedPanelBackgroundOpacityForTransparencyMode(m_env.settings.transparencyMode())
      ));
      m_root->setSurfaceBackground();
      m_root->setBorder(colorSpecFromRole(ColorRole::OutlineVariant, chrome::kWindowBorderOpacity), Style::borderWidth);
      m_root->setRadius(Style::scaledRadiusLg(1.0F));

      // Full-height left Places sidebar matching Nythera Files.
      auto sidebar = std::make_unique<Flex>();
      chrome::styleSidebar(*sidebar);
      sidebar->setMinWidth(kSidebarWidth);
      sidebar->setMaxWidth(kSidebarWidth);
      auto placesScroll = std::make_unique<ScrollView>();
      placesScroll->setFlexGrow(1.0F);
      placesScroll->setScrollbarVisible(true);
      m_places = placesScroll->content();
      m_places->setAlign(FlexAlign::Stretch);
      sidebar->addChild(std::move(placesScroll));
      m_root->addChild(std::move(sidebar));

      auto divider = std::make_unique<Flex>();
      divider->setMinWidth(chrome::kSidebarDividerWidth);
      divider->setMaxWidth(chrome::kSidebarDividerWidth);
      divider->setFill(clearColorSpec());
      m_root->addChild(std::move(divider));

      // Right main column: App bar + main pane (toolbar, collapsible bars, file view, picker footer).
      auto mainColumn = std::make_unique<Flex>();
      mainColumn->setDirection(FlexDirection::Vertical);
      mainColumn->setAlign(FlexAlign::Stretch);
      mainColumn->setGap(Style::spaceSm);
      mainColumn->setFlexGrow(1.0F);
      mainColumn->addChild(buildAppBar());

      auto mainPane = std::make_unique<Flex>();
      mainPane->setDirection(FlexDirection::Vertical);
      mainPane->setAlign(FlexAlign::Stretch);
      mainPane->setGap(chrome::kPaneGap);
      mainPane->setFlexGrow(1.0F);

      // Navigation toolbar matching Nythera Files.
      auto navigation = std::make_unique<Flex>();
      navigation->setAlign(FlexAlign::Center);
      navigation->setGap(2.0F);
      navigation->addChild(makeToolbarButton("‹", "", "Back", [this] { revisit(false); }, &m_backButton));
      navigation->addChild(makeToolbarButton("›", "", "Forward", [this] { revisit(true); }, &m_forwardButton));
      navigation->addChild(makeToolbarButton(
          "↑", "", "Parent folder",
          [this] {
            const auto parent = m_tab.session.path().parent_path();
            if (parent.is_absolute())
              navigate(parent);
          },
          &m_upButton
      ));
      for (Button* button : {m_backButton, m_forwardButton, m_upButton})
        button->useForegroundHover();

      auto addressBar = std::make_unique<AddressBar>(AddressBar::Actions{
          .navigate = [this](const BrowserLocation& target) { navigate(target.path); },
          .edit = [this] { setLocationEditMode(true); },
          .openMenu = [this](auto parent, auto serial) { m_addressBarMenu.open(*m_addressBar, parent, serial); },
      });
      m_addressBar = addressBar.get();
      auto& editor = addressBar->editor();
      editor.setPlaceholder("Enter a folder path");
      editor.setOnFocusGain([this] { m_editingLocation = true; });
      editor.setOnSubmit([this](const std::string& value) {
        navigate(fs::path(expandHomePath(value, g_get_home_dir())));
        setLocationEditMode(false);
      });
      editor.setOnFocusLoss([this] {
        if (m_editingLocation)
          setLocationEditMode(false);
      });
      syncAddressBarPreferences(*addressBar, m_addressBarMenu, m_env.settings, m_editingLocation);
      navigation->addChild(std::move(addressBar));

      navigation->addChild(chrome::buildSegmentedViewSelector(m_viewButtons, [this](BrowseViewMode mode) {
        setView(mode);
      }));

      auto newFolderBtn = makeToolbarButton(
          "", "folder-plus", "New Folder (Ctrl+Shift+N)", [this] { toggleNewFolderBar(); }, &m_newFolderButton
      );
      chrome::useSubtleSelection(*newFolderBtn);
      newFolderBtn->setMinWidth(chrome::kToolbarHeight);
      newFolderBtn->useForegroundHover();
      newFolderBtn->setMaxWidth(chrome::kToolbarHeight);
      navigation->addChild(std::move(newFolderBtn));

      auto searchBtn =
          makeToolbarButton("", "search", "Search (Ctrl+F)", [this] { toggleSearchBar(); }, &m_searchButton);
      chrome::useSubtleSelection(*searchBtn);
      searchBtn->useForegroundHover();
      searchBtn->setMinWidth(chrome::kToolbarHeight);
      searchBtn->setMaxWidth(chrome::kToolbarHeight);
      navigation->addChild(std::move(searchBtn));

      auto previewBtn =
          makeToolbarButton("", "layout-sidebar-right", "Preview pane", [this] { togglePreview(); }, &m_previewButton);
      chrome::useSubtleSelection(*previewBtn);
      previewBtn->useForegroundHover();
      previewBtn->setSelected(m_preferences.preview);
      previewBtn->setMinWidth(chrome::kToolbarHeight);
      previewBtn->setMaxWidth(chrome::kToolbarHeight);
      navigation->addChild(std::move(previewBtn));

      mainPane->addChild(std::move(navigation));

      // Collapsible Search bar.
      auto searchBar = std::make_unique<Flex>();
      m_searchBar = searchBar.get();
      searchBar->setAlign(FlexAlign::Center);
      searchBar->setGap(Style::spaceSm);
      searchBar->setPadding(4.0F, Style::spaceSm);
      searchBar->setFill(colorSpecFromRole(ColorRole::SurfaceContainerLow, chrome::kLocationBarOpacity));
      searchBar->setBorder(
          colorSpecFromRole(ColorRole::OutlineVariant, chrome::kHeaderDividerOpacity), Style::borderWidth
      );
      searchBar->setRadius(Style::scaledRadiusSm(1.0F));
      searchBar->addChild(
          ui::input(
              {.out = &m_search,
               .placeholder = "Search this folder",
               .flexGrow = 1.F,
               .onChange = [this](const std::string& query) { search(query); }}
          )
      );
      auto closeSearchBtn = makeToolbarButton("", "x", "Close search", [this] { toggleSearchBar(false); });
      closeSearchBtn->setMinWidth(Style::controlHeightSm);
      closeSearchBtn->useForegroundHover();
      closeSearchBtn->setMaxWidth(Style::controlHeightSm);
      closeSearchBtn->setControlHeight(Style::controlHeightSm);
      searchBar->addChild(std::move(closeSearchBtn));
      showNode(*searchBar, false);
      mainPane->addChild(std::move(searchBar));

      // Collapsible New Folder bar.
      auto newFolderBar = std::make_unique<Flex>();
      m_newFolderBar = newFolderBar.get();
      newFolderBar->setAlign(FlexAlign::Center);
      newFolderBar->setGap(Style::spaceSm);
      newFolderBar->setPadding(4.0F, Style::spaceSm);
      newFolderBar->setFill(colorSpecFromRole(ColorRole::SurfaceContainerLow, chrome::kLocationBarOpacity));
      newFolderBar->setBorder(
          colorSpecFromRole(ColorRole::OutlineVariant, chrome::kHeaderDividerOpacity), Style::borderWidth
      );
      newFolderBar->setRadius(Style::scaledRadiusSm(1.0F));
      newFolderBar->addChild(
          ui::input(
              {.out = &m_newFolder,
               .placeholder = "New folder name",
               .flexGrow = 1.F,
               .onSubmit = [this](const std::string& name) { createFolder(name); }}
          )
      );
      auto createFolderBtn = makeToolbarButton("Create", "", "Create folder", [this] {
        if (m_newFolder)
          createFolder(m_newFolder->value());
      });
      createFolderBtn->setControlHeight(Style::controlHeightSm);
      createFolderBtn->useForegroundHover();
      newFolderBar->addChild(std::move(createFolderBtn));
      auto closeFolderBtn = makeToolbarButton("", "x", "Cancel", [this] { toggleNewFolderBar(false); });
      closeFolderBtn->setMinWidth(Style::controlHeightSm);
      closeFolderBtn->useForegroundHover();
      closeFolderBtn->setMaxWidth(Style::controlHeightSm);
      closeFolderBtn->setControlHeight(Style::controlHeightSm);
      newFolderBar->addChild(std::move(closeFolderBtn));
      showNode(*newFolderBar, false);
      mainPane->addChild(std::move(newFolderBar));

      // File view row: FileListHeaderController + FolderColumns + VirtualGridView + Preview pane.
      auto fileViewRow = std::make_unique<Flex>();
      fileViewRow->setAlign(FlexAlign::Stretch);
      fileViewRow->setGap(chrome::kPaneGap);
      fileViewRow->setFlexGrow(1.0F);

      auto viewPane = std::make_unique<Flex>();
      viewPane->setDirection(FlexDirection::Vertical);
      viewPane->setAlign(FlexAlign::Stretch);
      viewPane->setGap(2.0F);
      viewPane->setFlexGrow(1.0F);

      viewPane->addChild(m_listHeader.buildHeader());
      m_headerDivider = static_cast<Separator*>(viewPane->addChild(
          ui::separator({
              .color = colorSpecFromRole(ColorRole::OutlineVariant, chrome::kHeaderDividerOpacity),
              .gradientEdges = false,
          })
      ));

      auto viewContent = std::make_unique<Flex>();
      viewContent->setDirection(FlexDirection::Horizontal);
      viewContent->setAlign(FlexAlign::Stretch);
      viewContent->setGap(Style::spaceXs);
      viewContent->setFlexGrow(1.0F);
      m_columns = std::make_unique<FolderColumns>(
          *viewContent,
          [this](const fs::path& dir, const fs::path& path) {
            if (dir != m_tab.session.path())
              navigate(dir);
            m_tab.selectSingle(path);
            selectionChanged();
          },
          [this] { m_surface.requestLayout(); }, [this](const FileEntry& item) { return filterEntry(item); }
      );
      auto grid = std::make_unique<VirtualGridView>();
      m_grid = grid.get();
      m_listHeader.attachGrid(m_grid);
      chrome::styleFileGrid(*grid);
      grid->setOnSelectionChanged([this](auto index) {
        if (!m_pointerSelection)
          select(index);
      });
      viewContent->addChild(std::move(grid));
      m_columns->attachPreview(*viewContent);
      viewPane->addChild(std::move(viewContent));
      viewPane->addChild(m_listHeader.buildHorizontalScrollbar());
      fileViewRow->addChild(std::move(viewPane));

      auto previewDivider = std::make_unique<Flex>();
      previewDivider->setMinWidth(chrome::kSidebarDividerWidth);
      previewDivider->setMaxWidth(chrome::kSidebarDividerWidth);
      previewDivider->setFill(clearColorSpec());
      m_previewDivider = static_cast<Flex*>(fileViewRow->addChild(std::move(previewDivider)));
      auto preview = m_preview.build([this] { togglePreview(); }, {}, {}, kFileListHeaderHeight);
      chrome::stylePreviewPane(*preview);
      m_previewNode = static_cast<Flex*>(fileViewRow->addChild(std::move(preview)));
      mainPane->addChild(std::move(fileViewRow));

      // Picker footer styled with Files status-strip chrome.
      auto footer = std::make_unique<Flex>();
      chrome::styleStatusStrip(*footer);
      footer->setGap(Style::spaceXs);
      footer->setPadding(Style::spaceSm, 10.0F);

      if (m_request.mode == FileChooserMode::Save) {
        auto initial = m_request.currentName;
        if (!m_filters.empty())
          initial = applyChooserFilterExtension(initial, m_filters[m_activeFilter], m_filters);
        m_nativeName = initial;
        footer->addChild(
            ui::row(
                {.align = FlexAlign::Center, .gap = Style::spaceSm},
                ui::label(
                    {.text = "Name",
                     .fontSize = Style::fontSizeCaption,
                     .color = colorSpecFromRole(ColorRole::OnSurfaceVariant)}
                ),
                ui::input(
                    {.out = &m_name,
                     .value = sanitizeFilenameForDisplay(initial),
                     .placeholder = "Filename",
                     .flexGrow = 1.F,
                     .onChange =
                         [this](const std::string&) {
                           m_nativeName.reset();
                           m_confirm.reset();
                           showError({});
                         },
                     .onSubmit = [this](const std::string&) { accept(); }}
                )
            )
        );
      }

      auto options = ui::row({.align = FlexAlign::Center, .wrap = true, .gap = Style::spaceSm});
      if (!m_filters.empty()) {
        std::vector<std::string> names;
        names.reserve(m_request.filters.size());
        for (const auto& filter : m_request.filters)
          names.push_back(filter.name);
        options->addChild(
            ui::select(
                {.options = std::move(names),
                 .selectedIndex = m_activeFilter,
                 .width = 180.F,
                 .onSelectionChanged = [this](std::size_t index, std::string_view) { setFilter(index); }}
            )
        );
        if (!folderOnly()) {
          options->addChild(
              ui::row(
                  {.align = FlexAlign::Center, .gap = Style::spaceXs},
                  ui::label(
                      {.text = "Show all files",
                       .fontSize = Style::fontSizeCaption,
                       .color = colorSpecFromRole(ColorRole::OnSurfaceVariant)}
                  ),
                  makeStandardToggle({.checked = m_showAllFiles, .onChange = [this](bool value) {
                                        setShowAllFiles(value);
                                      }})
              )
          );
        }
      }
      for (const auto& choice : m_request.choices) {
        const auto index = m_choices.size();
        auto field = ui::row({.align = FlexAlign::Center, .gap = Style::spaceXs}, ui::label({.text = choice.label}));
        if (choice.options.empty()) {
          m_choices.emplace_back(choice.id, choice.initial == "true" ? "true" : "false");
          field->addChild(
              makeStandardToggle({.checked = choice.initial == "true", .onChange = [this, index](bool value) {
                                    m_choices[index].second = value ? "true" : "false";
                                  }})
          );
        } else {
          auto found = std::ranges::find(choice.options, choice.initial, &std::pair<std::string, std::string>::first);
          if (found == choice.options.end())
            found = choice.options.begin();
          m_choices.emplace_back(choice.id, found->first);
          std::vector<std::string> labels;
          labels.reserve(choice.options.size());
          for (const auto& option : choice.options)
            labels.push_back(option.second);
          field->addChild(
              ui::select(
                  {.options = std::move(labels),
                   .selectedIndex = static_cast<std::size_t>(found - choice.options.begin()),
                   .width = 150.F,
                   .onSelectionChanged = [this, index](std::size_t item, std::string_view) {
                     m_choices[index].second = m_request.choices[index].options.at(item).first;
                   }}
              )
          );
        }
        options->addChild(std::move(field));
      }
      if (!options->children().empty())
        footer->addChild(std::move(options));

      auto footerActions = std::make_unique<JoinedActionRow>();
      auto cancel = ui::button({.text = "Cancel", .onClick = [this] { stop(); }});
      auto acceptButton = ui::button({
          .out = &m_accept,
          .text = m_acceptLabel,
          .onClick = [this] { accept(); },
      });
      footerActions->addAction(std::move(cancel));
      footerActions->addAction(std::move(acceptButton), JoinedActionRow::Action::Primary);
      footer->addChild(
          ui::row(
              {.align = FlexAlign::Center, .gap = Style::spaceSm},
              ui::label(
                  {.out = &m_status,
                   .fontSize = Style::fontSizeCaption,
                   .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
                   .maxLines = 2,
                   .flexGrow = 1.F}
              ),
              std::move(footerActions)
          )
      );
      mainPane->addChild(std::move(footer));
      mainColumn->addChild(std::move(mainPane));
      m_root->addChild(std::move(mainColumn));

      addWindowResizeAreas(*m_root);
      m_root->setPopupContext(&m_dropdown);
      m_input.setSceneRoot(m_root.get());
      m_root->setAnimationManager(&m_animations);
      m_surface.setSceneRoot(m_root.get());
      m_input.setFocus(m_name ? m_name->inputArea() : m_grid->focusArea());
      if (m_name) {
        const auto bytes = chooserStemLength(m_name->value(), m_filters);
        m_name->selectRange(0, bytes);
      }
      applyViewScale();
    }

    bool PickerWindow::filterEntry(const FileEntry& item) const {
      if (item.isDir || item.isSymlink)
        return true;
      return !folderOnly()
          && (m_showAllFiles
              || m_filters.empty()
              || m_filters[m_activeFilter].matches(item.name, item.type.empty() ? nullptr : item.type.c_str()));
    }

    void PickerWindow::refreshEntries() {
      if (!m_grid)
        return;
      const auto& entries = m_tab.session.entries();
      m_visible.clear();
      for (std::size_t i = 0; i < entries.size(); ++i) {
        if (filterEntry(entries[i]))
          m_visible.push_back(i);
      }
      m_grid->notifyDataChanged();
      m_surface.requestLayout();
    }

    void PickerWindow::updatePlaces() {
      m_placesDirty = false;
      m_placeButtons.clear();
      while (!m_places->children().empty())
        m_places->removeChild(m_places->children().back().get());

      auto places = m_env.places.discover(false);
      for (const auto& saved : m_env.settings.loadSavedPlaces())
        places.push_back(
            {.label = saved.label,
             .identity = "saved:" + saved.id,
             .path = saved.path,
             .iconNames = {"folder", "folder-symbolic"},
             .personal = true}
        );
      if (m_env.settings.recentActivityEnabled() && m_env.settings.showRecentSidebar() && isOpen()) {
        places.insert(
            places.begin(),
            Place{.label = "Recent", .identity = "personal:recent", .path = "recent:/", .personal = true}
        );
      }
      orderPlaces(places, m_env.settings.loadPlaceOrder());
      const auto hidden = m_env.settings.loadHiddenMounts();

      const std::array<std::pair<const char*, const char*>, 3> groups{
          {{"Personal", "personal_expanded"}, {"Devices", "devices_expanded"}, {"Network", "network_expanded"}}
      };
      for (const auto& [nameRaw, keyRaw] : groups) {
        const std::string name(nameRaw);
        const std::string key(keyRaw);
        if ((name == "Personal" && !m_env.settings.showPlacesPersonal())
            || (name == "Devices" && !m_env.settings.showPlacesDevices())
            || (name == "Network" && !m_env.settings.showPlacesNetwork()))
          continue;

        std::vector<const Place*> groupPlaces;
        for (const auto& place : places) {
          if ((name == "Personal" && !place.personal)
              || (name == "Devices" && (place.personal || place.network))
              || (name == "Network" && !place.network))
            continue;
          if (!place.mounted)
            continue;
          if (place.identity != "personal:recent" && !place.path.is_absolute())
            continue;
          if (!place.personal && std::ranges::find(hidden, place.identity) != hidden.end())
            continue;
          groupPlaces.push_back(&place);
        }
        if (groupPlaces.empty())
          continue;

        const bool expanded = m_env.state.placesSectionExpanded(key);
        auto group = std::make_unique<Flex>();
        group->setDirection(FlexDirection::Vertical);
        group->setAlign(FlexAlign::Stretch);
        group->setGap(2.0F);
        showNode(*group, expanded);
        Flex* groupPtr = group.get();
        auto headingPtr = std::make_shared<Button*>(nullptr);
        auto heading = makeToolbarButton(
            name, expanded ? "chevron-down" : "chevron-right", "",
            [this, key, groupPtr, headingPtr] {
              const bool expand = !m_env.state.placesSectionExpanded(key);
              static_cast<void>(m_env.state.setPlacesSectionExpanded(key, expand));
              showNode(*groupPtr, expand);
              if (*headingPtr)
                (*headingPtr)->setGlyph(expand ? "chevron-down" : "chevron-right");
              m_surface.requestLayout();
            },
            headingPtr.get()
        );
        heading->setContentAlign(ButtonContentAlign::Start);
        heading->setFontSize(Style::fontSizeBody * 1.02F);
        heading->setControlHeight(30.0F);
        m_places->addChild(std::move(heading));

        for (const auto* place : groupPlaces) {
          auto row = makeToolbarButton(
              place->label, "", place->identity == "personal:recent" ? "Recent files" : place->path.string(),
              [this, path = place->path] { navigate(path); }
          );
          row->setContentAlign(ButtonContentAlign::Start);
          row->setFocusHighlightEnabled(false);
          chrome::useSubtleSelection(*row);
          if (place->identity == "personal:recent") {
            auto icon = std::make_unique<FileIcon>();
            icon->setThemedIconNames({"document-open-recent", "document-open-recent-symbolic", "clock"});
            icon->setGlyphSize(chrome::kRecentIconSize);
            row->setLeadingIcon(std::move(icon), chrome::kRecentIconSize);
          } else if (!place->iconNames.empty()) {
            auto icon = std::make_unique<FileIcon>();
            icon->setFile(place->path, true);
            icon->setThemedIconNames(place->iconNames);
            icon->setGlyphSize(chrome::kPlaceIconSize);
            row->setLeadingIcon(std::move(icon), chrome::kPlaceIconSize);
          } else {
            row->setGlyph("folder");
          }
          m_placeButtons.emplace_back(row.get(), place->path);
          group->addChild(std::move(row));
        }
        m_places->addChild(std::move(group));
      }
      updatePlacesSelection();
    }

    void PickerWindow::updatePlacesSelection() {
      const auto& current = m_tab.session.path();
      for (auto& [button, path] : m_placeButtons) {
        if (button)
          button->setSelected(path == current);
      }
    }

    void PickerWindow::updateCrumbs() {
      m_crumbsDirty = false;
      if (!m_editingLocation)
        m_addressBar->editor().setValue(sanitizeFilenameForDisplay(m_tab.session.path().string()));
      m_addressBar->setCrumbs(addressBarCrumbs(m_tab.session));
    }

    void PickerWindow::updateNavigationControls() {
      if (m_backButton)
        m_backButton->setEnabled(!m_tab.session.backHistory().empty());
      if (m_forwardButton)
        m_forwardButton->setEnabled(!m_tab.session.forwardHistory().empty());
      if (m_upButton)
        m_upButton->setEnabled(m_tab.session.path().parent_path().is_absolute() && m_tab.session.path() != "/");
    }

    void PickerWindow::setLocationEditMode(bool editing) {
      m_editingLocation = editing;
      syncAddressBarPreferences(*m_addressBar, m_addressBarMenu, m_env.settings, editing);
      if (editing) {
        auto& editor = m_addressBar->editor();
        editor.setValue(sanitizeFilenameForDisplay(m_tab.session.path().string()));
        m_input.setFocus(editor.inputArea());
        editor.selectRange(0, editor.value().size());
      }
      if (!editing && m_grid)
        m_input.setFocus(m_grid->focusArea());
      m_surface.requestLayout();
    }

    void PickerWindow::reloadAddressBarSettings() {
      if (m_closed)
        return;
      const bool wasShowingPath = m_addressBar->showingPath();
      if (syncAddressBarPreferences(*m_addressBar, m_addressBarMenu, m_env.settings, m_editingLocation)) {
        if (!wasShowingPath && m_addressBar->showingPath())
          m_addressBar->editor().setValue(sanitizeFilenameForDisplay(m_tab.session.path().string()));
        m_surface.requestLayout();
      }
    }

    void PickerWindow::toggleSearchBar(std::optional<bool> show) {
      if (!m_searchBar)
        return;
      const bool open = show.value_or(!m_searchBar->visible());
      showNode(*m_searchBar, open);
      if (m_searchButton)
        m_searchButton->setSelected(open);
      if (open && m_search) {
        m_input.setFocus(m_search->inputArea());
      } else {
        if (m_search && !m_search->value().empty())
          m_search->setValue({});
        search({});
        if (m_grid)
          m_input.setFocus(m_grid->focusArea());
      }
      syncViewSelector();
      m_surface.requestLayout();
    }

    void PickerWindow::toggleNewFolderBar(std::optional<bool> show) {
      if (!m_newFolderBar)
        return;
      const bool open = show.value_or(!m_newFolderBar->visible());
      showNode(*m_newFolderBar, open);
      if (m_newFolderButton)
        m_newFolderButton->setSelected(open);
      if (open && m_newFolder) {
        m_input.setFocus(m_newFolder->inputArea());
      } else {
        if (m_newFolder)
          m_newFolder->setValue({});
        if (m_grid)
          m_input.setFocus(m_grid->focusArea());
      }
      m_surface.requestLayout();
    }

    void PickerWindow::togglePreview() {
      m_preferences.preview = !m_preferences.preview;
      if (m_previewButton)
        m_previewButton->setSelected(m_preferences.preview);
      m_surface.requestLayout();
    }

    void PickerWindow::syncViewSelector() {
      constexpr std::array modes{BrowseViewMode::Grid, BrowseViewMode::List, BrowseViewMode::Column};
      for (std::size_t i = 0; i < modes.size(); ++i) {
        if (auto* button = m_viewButtons[i]) {
          button->setEnabled(modes[i] != BrowseViewMode::Column || !m_tab.session.search().active());
          button->setSelected(m_listHeader.mode() == modes[i]);
        }
      }
      if (m_headerDivider)
        showNode(*m_headerDivider, m_listHeader.mode() == BrowseViewMode::List);
    }

    void PickerWindow::frame(bool layout) {
      if (!m_surface.width() || !m_surface.height() || m_closed)
        return;
      if (std::exchange(m_fallbackHome, false))
        navigate(fs::path(g_get_home_dir()), false);
      m_env.render.makeCurrent(m_surface.renderTarget());
      auto& renderer = m_surface.renderTarget().renderer();
      m_renderer = &renderer;
      UiPhaseScope phase(UiPhase::Layout);
      static_cast<void>(m_env.thumbnails.uploadPending(renderer.textureManager()));
      m_dropdown.setParent(m_surface.xdgSurface(), surface(), m_env.wayland.outputForSurface(surface()));
      if (m_placesDirty)
        updatePlaces();
      if (m_crumbsDirty)
        updateCrumbs();
      if (layout || m_preferences.preview) {
        const auto width = static_cast<float>(m_surface.width());
        const auto height = static_cast<float>(m_surface.height());
        const bool showPreview = m_preferences.preview && width >= 760.F;
        if (m_previewDivider)
          showNode(*m_previewDivider, showPreview);
        showNode(*m_previewNode, showPreview);
        if (showPreview) {
          const float previewWidth = std::clamp(width * 0.25F, 210.F, 280.F);
          m_previewNode->setMinWidth(previewWidth);
          m_previewNode->setMaxWidth(previewWidth);
        }
        const float previewSpace = showPreview ? m_previewNode->minWidth() + 6.F : 0.F;
        m_columns->synchronize(
            renderer, m_tab, std::max(1.F, width - kSidebarWidth - previewSpace - 30.F), std::max(1.F, height - 210.F)
        );
        m_root->setSize(width, height);
        m_root->layout(renderer);
        layoutWindowDragAreas(renderer, m_root->width(), m_root->height());
        m_listHeader.applyPendingFit(renderer);
        if (m_listHeader.applyColumnWidths())
          m_root->layout(renderer);
        m_listHeader.arrangeAfterWidthChange(renderer);
        m_listHeader.positionColumnMarkers();
        m_listHeader.layoutVisibleMarkers(renderer);
        if (showPreview) {
          const auto* file = previewEntry();
          const int pixels = std::clamp(
              static_cast<int>(
                  std::ceil(std::max(m_previewNode->width(), m_previewNode->height()) * renderer.renderScale() / 64.0F)
              ) * 64,
              128, 2048
          );
          m_preview.select(
              file, file ? file->absPath.string() : std::string{}, false, PreviewMode::Full,
              m_env.settings.thumbnailPolicy(), pixels, m_env.settings.displayFormat()
          );
          m_preview.render(renderer, *m_previewNode);
        }
      }
    }

    const FileEntry* PickerWindow::previewEntry() const {
      const auto& entries = m_tab.session.entries();
      if (!m_tab.selectedPath())
        return nullptr;
      const auto item = std::ranges::find(entries, *m_tab.selectedPath(), &FileEntry::absPath);
      return item != entries.end() && filterEntry(*item) ? &*item : nullptr;
    }

    void PickerWindow::openQuickLook() {
      const auto* file = previewEntry();
      if (!file || m_previewDialog.isOpen())
        return;
      m_addressBarMenu.close();
      const auto layout = [this](Renderer& renderer) {
        const auto* selected = previewEntry();
        m_quickLook.select(
            selected, selected ? selected->absPath.string() : std::string{}, false, PreviewMode::Full,
            m_env.settings.thumbnailPolicy(), 1024, m_env.settings.displayFormat()
        );
        static_cast<void>(m_env.thumbnails.uploadPending(renderer.textureManager()));
        if (selected)
          m_previewDialog.setTitle(sanitizeFilenameForDisplay(selected->name));
        m_quickLook.render(renderer, *m_quickLookContent);
      };
      m_previewDialog.showDialog(
          sanitizeFilenameForDisplay(file->name), "", {{"Close", 0}}, {}, &m_surface,
          ModalDialogHost::CustomContent{
              .buildFields =
                  [this](Flex& root, float) {
                    auto content = m_quickLook.build();
                    content->setFlexGrow(1.F);
                    m_quickLookContent = static_cast<Flex*>(root.addChild(std::move(content)));
                  },
              .onPrepareLayout = layout,
              .onKeyEvent =
                  [this](const KeyboardEvent& event) {
                    if (event.modifiers || !event.pressed)
                      return false;
                    if (KeySymbol::isSpace(event.sym)) {
                      if (!event.repeat)
                        m_previewDialog.closeDialog(0);
                      return true;
                    }
                    const bool previous = KeySymbol::isUp(event.sym) || KeySymbol::isLeft(event.sym);
                    if (!previous && !KeySymbol::isDown(event.sym) && !KeySymbol::isRight(event.sym))
                      return false;
                    if (!m_visible.empty()) {
                      const auto index = static_cast<std::ptrdiff_t>(m_grid->selectedIndex().value_or(0));
                      const auto last = static_cast<std::ptrdiff_t>(m_visible.size() - 1);
                      m_grid->setSelectedIndex(
                          static_cast<std::size_t>(std::clamp(index + (previous ? -1 : 1), 0L, last)), true
                      );
                      m_previewDialog.requestLayout();
                    }
                    return true;
                  },
              .onDismiss =
                  [this] {
                    m_quickLook.detach();
                    m_quickLookContent = nullptr;
                  },
              .fillContent = true,
              .usePreferredInitialHeight = true,
              .headerCloseButton = true,
              .rememberSize = false,
              .preferredWidth = 700,
              .preferredHeight = 530,
              .minWidth = 360,
              .minHeight = 280,
          }
      );
    }

    void PickerWindow::navigate(const fs::path& path, bool history) {
      if (!path.is_absolute() && !(isOpen() && isRecentTabPath(path))) {
        showError("Enter an absolute folder path.");
        return;
      }
      m_addressBarMenu.close();
      m_confirm.reset();
      m_tab.clearSelection();
      m_grid->setSelectedIndex(std::nullopt, false);
      m_lastClickPath.reset();
      m_tab.session.closeSearch();
      if (m_searchBar && m_searchBar->visible()) {
        showNode(*m_searchBar, false);
        if (m_searchButton)
          m_searchButton->setSelected(false);
      }
      if (m_search && !m_search->value().empty())
        m_search->setValue({});
      if (isRecentTabPath(path))
        m_tab.session.navigate("recent:/", history);
      else
        m_tab.session.navigate(path, history);
      m_crumbsDirty = true;
      updatePlacesSelection();
      updateNavigationControls();
      syncViewSelector();
      refreshEntries();
    }

    void PickerWindow::revisit(bool forward) {
      auto& from = forward ? m_tab.session.forwardHistory() : m_tab.session.backHistory();
      auto& to = forward ? m_tab.session.backHistory() : m_tab.session.forwardHistory();
      if (from.empty())
        return;
      const auto path = from.back().path;
      from.pop_back();
      to.emplace_back(m_tab.session.path());
      navigate(path, false);
    }

    void PickerWindow::search(const std::string& query) {
      m_tab.clearSelection();
      m_confirm.reset();
      if (query.empty()) {
        m_tab.session.closeSearch();
      } else {
        SearchOptions options;
        options.showHidden = m_tab.viewState.showHidden;
        m_tab.session.configureSearchScope({.scope = SearchScope::Folder}, {}, {}, options);
        m_tab.session.openSearch();
        m_tab.session.setSearchQuery(query);
      }
      syncViewSelector();
      refreshEntries();
    }

    void PickerWindow::setView(BrowseViewMode mode) {
      m_listHeader.setViewMode(mode);
      syncViewSelector();
    }

    void PickerWindow::applyViewScale() {
      if (!m_grid)
        return;
      const auto metrics = view_zoom::metrics(m_listHeader.viewScale());
      m_grid->setAdapter(nullptr);
      m_grid->setColumns(gridMode() ? 0U : 1U);
      m_grid->setMinCellWidth(metrics.gridCellWidth);
      m_grid->setSquareCells(false);
      m_grid->setCellHeight(gridMode() ? metrics.gridCellHeight : metrics.listRowHeight);
      m_grid->setRowGap(Style::spaceXs);
      m_grid->setColumnGap(Style::spaceXs);
      m_grid->setAdapter(this);
      m_listHeader.updateColumnHeaders();
      syncViewSelector();
      refreshEntries();
    }

    void PickerWindow::setFilter(std::size_t index) {
      m_activeFilter = index;
      m_columns->refreshFilter();
      m_tab.clearSelection();
      m_lastClickPath.reset();
      m_confirm.reset();
      if (m_name) {
        auto name = applyChooserFilterExtension(m_nativeName.value_or(m_name->value()), m_filters[index], m_filters);
        m_name->setValue(sanitizeFilenameForDisplay(name));
        m_nativeName = std::move(name);
      }
      refreshEntries();
      selectionChanged();
    }

    void PickerWindow::setShowAllFiles(bool show) {
      if (m_showAllFiles == show)
        return;
      m_showAllFiles = show;
      m_columns->refreshFilter();
      m_tab.clearSelection();
      m_lastClickPath.reset();
      m_confirm.reset();
      refreshEntries();
      selectionChanged();
    }

    std::unique_ptr<Node> PickerWindow::createTile() {
      auto node = makeFileViewItem(gridMode(), m_listHeader.viewScale(), &m_env.thumbnails);
      if (!gridMode())
        static_cast<FileEntryRow&>(*node).setDisplayFormat(m_env.settings.displayFormat());
      return node;
    }

    void PickerWindow::bindTile(Node& tile, std::size_t index, bool selected, bool hovered) {
      const auto& item = entry(index);
      if (gridMode()) {
        static_cast<FileEntryTile&>(tile).bind(
            *m_renderer, item, index, tile.width(), tile.height(), selected, hovered, false
        );
      } else {
        auto& row = static_cast<FileEntryRow&>(tile);
        if (m_listHeader.columnMode()) {
          configureFolderColumnRow(row, tile.width());
          row.bind(*m_renderer, item, index, tile.width(), selected, hovered, false);
          return;
        }
        const auto displayFormat = m_env.settings.displayFormat();
        row.setDisplayFormat(displayFormat);
        row.setColumns(
            fileRowCells(m_tab.session, item, m_listHeader.visibleColumns(), m_listHeader.listColumns(), displayFormat)
        );
        row.setColumnSidePadding(m_listHeader.sidePadding());
        const auto folderItems =
            m_env.settings.showFolderItemCount() ? m_tab.session.folderItemCount(item) : std::nullopt;
        row.bind(*m_renderer, item, index, tile.width(), selected, hovered, false, folderItems);
        row.setColumnViewport(
            *m_renderer, std::max(tile.width(), m_listHeader.contentWidth()), m_listHeader.scrollOffset()
        );
      }
    }

    void PickerWindow::select(std::optional<std::size_t> index) {
      if (!index || *index >= m_visible.size())
        return;
      const auto path = entry(*index).absPath;
      if (multiple() && (m_modifiers & KeyMod::Shift) && m_tab.selectionAnchor()) {
        bool inRange = false;
        bool finished = false;
        std::unordered_set<std::string> paths;
        for (const auto offset : m_visible) {
          const auto& item = m_tab.session.entries()[offset];
          const bool endpoint = item.absPath == path || item.absPath == *m_tab.selectionAnchor();
          if (!finished && (endpoint || inRange))
            paths.insert(item.absPath.string());
          if (endpoint) {
            finished = inRange || path == *m_tab.selectionAnchor();
            inRange = !inRange;
          }
        }
        if (finished)
          m_tab.setSelection(std::move(paths), path, m_tab.selectionAnchor());
        else
          m_tab.selectSingle(path);
      } else if (multiple() && (m_modifiers & KeyMod::Ctrl))
        m_tab.toggleSelection(path);
      else
        m_tab.selectSingle(path);
      if (m_name && !entry(*index).isDir) {
        m_name->setValue(sanitizeFilenameForDisplay(entry(*index).name));
        m_nativeName = entry(*index).name;
      }
      selectionChanged();
    }

    void PickerWindow::selectionChanged() {
      m_confirm.reset();
      showError({});
      m_grid->notifyDataChanged();
      m_surface.requestLayout();
    }

    void PickerWindow::onActivate(std::size_t index) {
      if (!m_pointerSelection || index >= m_visible.size())
        return;
      const auto path = entry(index).absPath;
      select(index);
      if (m_lastClickPath == path && m_clickTime - m_lastClickTime < 450U && !m_modifiers) {
        activate(index);
        m_lastClickPath.reset();
      } else {
        m_lastClickPath = path;
        m_lastClickTime = m_clickTime;
      }
    }

    void PickerWindow::activate(std::size_t index) {
      if (index >= m_visible.size())
        return;
      const auto item = entry(index);
      if (item.isDir)
        navigate(item.absPath);
      else
        accept();
    }

    std::vector<fs::path> PickerWindow::selected() const {
      std::vector<fs::path> paths;
      for (const auto index : m_visible) {
        const auto& item = m_tab.session.entries()[index];
        if (m_tab.isPathSelected(item.absPath.string()))
          paths.push_back(item.absPath);
      }
      return paths;
    }

    fs::path PickerWindow::destination() const {
      const auto paths = selected();
      if ((!isOpen() || folderOnly()) && m_tab.viewState.columnMode && paths.size() == 1) {
        const auto item = std::ranges::find(m_tab.session.entries(), paths.front(), &FileEntry::absPath);
        if (item != m_tab.session.entries().end() && item->isDir)
          return item->absPath;
      }
      return m_tab.session.path();
    }

    void PickerWindow::accept() {
      if (m_busy || m_closed || m_tab.session.loading())
        return;
      auto paths = selected();
      auto directory = destination();
      const bool opening = isOpen();
      const bool folders = folderOnly();
      auto names = m_request.files;
      if (m_name) {
        auto name = m_nativeName.value_or(m_name->value());
        if (!m_filters.empty())
          name = completeChooserSaveName(name, m_filters[m_activeFilter]);
        names = {std::move(name)};
      }
      struct Job {
        PickerWindow* window;
        std::weak_ptr<int> alive;
        Environment* environment;
        fs::path directory;
        std::vector<fs::path> paths;
        std::vector<std::string> names;
        bool opening, folders, multiple;
        std::uint64_t navigation;
        std::size_t filter;
        std::string field;
        SaveTargets result;
        std::string error;
      };
      auto* work = new Job{
          this,
          m_alive,
          &m_env,
          std::move(directory),
          std::move(paths),
          std::move(names),
          opening,
          folders,
          multiple(),
          m_tab.session.navigationGeneration(),
          m_activeFilter,
          m_name ? m_name->value() : std::string{},
          {},
          {}
      };
      ++m_env.workers;
      m_busy = true;
      m_accept->setEnabled(false);
      auto* task = g_task_new(
          nullptr, nullptr,
          [](GObject*, GAsyncResult* result, gpointer) {
            const auto& job = *static_cast<Job*>(g_task_get_task_data(G_TASK(result)));
            --job.environment->workers;
            if (job.alive.expired())
              return;
            auto& window = *job.window;
            window.m_busy = false;
            window.m_accept->setEnabled(true);
            if (window.m_closed
                || window.m_tab.session.navigationGeneration() != job.navigation
                || window.selected() != job.paths
                || window.destination() != job.directory
                || window.m_activeFilter != job.filter
                || (window.m_name && window.m_name->value() != job.field))
              return;
            if (!job.error.empty()) {
              window.m_confirm.reset();
              window.showError(job.error);
            } else if (!job.result.existing.empty() && window.m_confirm != job.result) {
              window.m_confirm = job.result;
              window.showError(
                  std::format(
                      "Replace {} existing {}?", job.result.existing.size(),
                      job.result.existing.size() == 1 ? "file" : "files"
                  )
              );
            } else {
              window.finish(job.result.paths, job.directory);
            }
          },
          nullptr
      );
      g_task_set_task_data(task, work, [](gpointer data) { delete static_cast<Job*>(data); });
      g_task_run_in_thread(task, [](GTask* workerTask, gpointer, gpointer data, GCancellable*) {
        auto& job = *static_cast<Job*>(data);
        try {
          if (job.opening)
            job.result.paths = prepareOpen(job.directory, job.paths, job.folders, job.multiple);
          else
            job.result = prepareSave(job.directory, job.names);
        } catch (const std::exception& error) {
          job.error = error.what();
        }
        g_task_return_boolean(workerTask, true);
      });
      g_object_unref(task);
    }

    void PickerWindow::finish(std::vector<fs::path> paths, const fs::path& directory) {
      FileChooserResult result;
      for (const auto& path : paths)
        result.uris.push_back(fileUri(path));
      if (isOpen())
        result.writable = true;
      if (!m_filters.empty())
        result.currentFilter = m_request.filters[m_activeFilter];
      result.choices = m_choices;
      if (directory.is_absolute())
        static_cast<void>(m_env.state.saveLastPickerFolder(directory));
      if (m_env.settings.recentActivityEnabled() && isOpen()) {
        m_env.recent.update([&](RecentActivityStore& store) {
          for (const auto& path : paths) {
            if (!g_utf8_validate(path.c_str(), -1, nullptr))
              continue;
            if (folderOnly())
              store.recordDirectoryVisit(path);
            else
              store.recordFileOpen(path);
          }
          return true;
        });
      }
      m_call->complete(result);
      m_closed = true;
    }

    void PickerWindow::showError(const std::string& message) {
      if (m_status) {
        m_status->setText(sanitizeFilenameForDisplay(message));
        m_accept->setText(m_confirm ? "Replace" : m_acceptLabel);
        m_surface.requestLayout();
      }
    }

    void PickerWindow::createFolder(const std::string& name) {
      if (!validBasename(name) || !m_tab.session.path().is_absolute()) {
        showError("Enter a valid folder name in a local folder.");
        return;
      }
      const auto path = m_tab.session.path() / name;
      g_autoptr(GFile) file = g_file_new_for_path(path.c_str());
      struct Context {
        PickerWindow* self;
        std::weak_ptr<int> alive;
        Environment* environment;
        fs::path folder;
      };
      ++m_env.workers;
      m_newFolder->setEnabled(false);
      g_file_make_directory_async(
          file, G_PRIORITY_DEFAULT, nullptr,
          [](GObject* source, GAsyncResult* result, gpointer data) {
            const std::unique_ptr<Context> context(static_cast<Context*>(data));
            --context->environment->workers;
            g_autoptr(GError) error = nullptr;
            const bool created = g_file_make_directory_finish(G_FILE(source), result, &error);
            if (context->alive.expired() || context->self->m_closed)
              return;
            auto& window = *context->self;
            window.m_newFolder->setEnabled(true);
            if (!created) {
              window.showError(error->message);
              return;
            }
            window.toggleNewFolderBar(false);
            if (window.m_tab.session.path() == context->folder.parent_path())
              window.navigate(context->folder);
          },
          new Context{this, m_alive, &m_env, path}
      );
    }

    bool PickerWindow::pointer(const PointerEvent& event) {
      if (m_closed)
        return false;
      if (m_previewDialog.ownsSurface(event.surface)) {
        m_previewDialog.handlePointer(event);
        return true;
      }
      if (m_addressBarPopup.isOpen() && (m_addressBarPopup.ownsSurface(event.surface) || event.surface == surface())) {
        if (m_addressBarPopup.onPointerEvent(event))
          return true;
        if (event.type == PointerEvent::Type::Button && event.pressed) {
          m_addressBarMenu.close();
          return true;
        }
      }
      if (m_dropdown.isSelectDropdownOpen()
          && (event.surface == m_dropdown.wlSurface() || event.surface == surface())
          && m_dropdown.onPointerEvent(event))
        return true;
      if (event.surface != surface())
        return false;
      m_pointerSerial = event.serial;
      const auto x = static_cast<float>(event.sx);
      const auto y = static_cast<float>(event.sy);
      if (m_listHeader.handlePointer(event, x, y)) {
        redraw();
        return true;
      }
      switch (event.type) {
      case PointerEvent::Type::Enter:
        m_input.pointerEnter(x, y, event.serial);
        break;
      case PointerEvent::Type::Leave:
        m_input.pointerLeave();
        break;
      case PointerEvent::Type::Motion:
        m_input.pointerMotion(x, y, event.serial);
        break;
      case PointerEvent::Type::Button:
        m_clickTime = event.time;
        m_modifiers = m_env.wayland.keyboardModifiers();
        m_pointerSelection = event.pressed;
        m_input.pointerButton(x, y, event.button, event.pressed, event.serial, event.time, false);
        m_pointerSelection = false;
        break;
      case PointerEvent::Type::Axis:
        m_input.pointerAxis(
            x, y, event.axis, event.axisSource, event.axisValue, event.axisDiscrete, event.axisValue120,
            event.axisLines, event.axisGestureSerial
        );
        break;
      }
      redraw();
      return true;
    }

    void PickerWindow::keyboard(const KeyboardEvent& event) {
      if (m_closed)
        return;
      if (m_previewDialog.ownsSurface(m_env.wayland.lastKeyboardSurface())) {
        m_previewDialog.handleKeyboard(event);
        return;
      }
      if (m_addressBarPopup.isOpen()) {
        m_addressBarPopup.onKeyboardEvent(event);
        return;
      }
      if (m_dropdown.isSelectDropdownOpen()) {
        m_dropdown.onKeyboardEvent(event);
        return;
      }
      if (event.pressed && !event.preedit) {
        m_modifiers = event.modifiers;
        if (event.modifiers == KeyMod::Ctrl && (event.sym == XKB_KEY_f || event.sym == XKB_KEY_F)) {
          toggleSearchBar(true);
          return;
        }
        if (event.modifiers == KeyMod::Ctrl && (event.sym == XKB_KEY_l || event.sym == XKB_KEY_L)) {
          setLocationEditMode(true);
          return;
        }
        if (event.modifiers == KeyMod::Ctrl && (event.sym == XKB_KEY_h || event.sym == XKB_KEY_H)) {
          m_tab.viewState.showHidden = !m_tab.viewState.showHidden;
          m_tab.applyBrowsingViewOptions();
          refreshEntries();
          return;
        }
        if (event.modifiers == (KeyMod::Ctrl | KeyMod::Shift) && (event.sym == XKB_KEY_n || event.sym == XKB_KEY_N)) {
          toggleNewFolderBar(true);
          return;
        }
        if (KeySymbol::isEscape(event.sym)) {
          if (m_confirm) {
            m_confirm.reset();
            showError({});
          } else if (m_editingLocation && m_env.settings.addressBarMode() != AddressBarMode::FullPath) {
            setLocationEditMode(false);
          } else if (m_searchBar && m_searchBar->visible()) {
            toggleSearchBar(false);
          } else if (m_newFolderBar && m_newFolderBar->visible()) {
            toggleNewFolderBar(false);
          } else {
            stop();
          }
          return;
        }
        if (m_input.focusedArea() == m_grid->focusArea()
            && !event.modifiers
            && KeySymbol::isSpace(event.sym)
            && !event.repeat
            && previewEntry()) {
          openQuickLook();
          return;
        }
        if (m_input.focusedArea() == m_grid->focusArea()) {
          const auto old = m_grid->selectedIndex();
          const auto index = static_cast<std::ptrdiff_t>(old.value_or(0));
          const auto stride = static_cast<std::ptrdiff_t>(std::max<std::size_t>(1, m_grid->layoutColumnCount()));
          if (multiple() && event.modifiers == KeyMod::Ctrl && (event.sym == XKB_KEY_a || event.sym == XKB_KEY_A)) {
            std::unordered_set<std::string> paths;
            for (const auto offset : m_visible) {
              const auto& item = m_tab.session.entries()[offset];
              if (folderOnly() == item.isDir)
                paths.insert(item.absPath.string());
            }
            const auto focus = m_tab.selectedPath();
            m_tab.setSelection(std::move(paths), focus, focus);
            selectionChanged();
            return;
          }
          if (KeySymbol::isEnter(event.sym)) {
            if (old)
              activate(*old);
            else
              accept();
            return;
          }
          const auto delta = KeySymbol::isDown(event.sym) ? stride
              : KeySymbol::isUp(event.sym)                ? -stride
              : KeySymbol::isRight(event.sym)             ? 1
              : KeySymbol::isLeft(event.sym)              ? -1
                                                          : 0;
          if (delta && !m_visible.empty()) {
            m_grid->setSelectedIndex(
                static_cast<std::size_t>(std::clamp(
                    old ? index + delta : 0, std::ptrdiff_t{0}, static_cast<std::ptrdiff_t>(m_visible.size() - 1)
                )),
                true
            );
            return;
          }
        }
      }
      m_input.keyEvent(event.sym, event.utf32, event.modifiers, event.pressed, event.preedit);
      redraw();
    }
  } // namespace

  int runService() {
    std::setlocale(LC_ALL, "");
    std::setlocale(LC_NUMERIC, "C");
    i18n::Service::instance().init();
    Style::setRtl(i18n::Service::instance().rtl());
    Environment env;
    Input::setReadlineShortcutsEnabled(env.settings.readlineShortcuts());
    const auto validate = [](std::uint32_t sym, std::uint32_t mods) { return !mods && KeySymbol::isEnter(sym); };
    Input::setValidateKeyMatcher(validate);
    KeybindMatcher::setMatcher(KeybindAction::Validate, validate);
    KeybindMatcher::setMatcher(KeybindAction::TabNext, [](std::uint32_t sym, std::uint32_t mods) {
      return !mods && sym == XKB_KEY_Tab;
    });
    KeybindMatcher::setMatcher(KeybindAction::TabPrevious, [](std::uint32_t sym, std::uint32_t mods) {
      return (sym == XKB_KEY_ISO_Left_Tab && (!mods || mods == KeyMod::Shift))
          || (sym == XKB_KEY_Tab && mods == KeyMod::Shift);
    });
    std::vector<std::unique_ptr<PickerWindow>> windows;
    Timer idle;
    bool idleExpired = false;
    FileChooserService service([&](FileChooserRequest request, std::shared_ptr<FileChooserCall> call) {
      idle.stop();
      idleExpired = false;
      windows.push_back(std::make_unique<PickerWindow>(env, std::move(request), std::move(call)));
    });
    env.places.setChangedCallback([&] {
      for (auto& window : windows)
        window->refreshPlaces();
    });
    env.settings.setReloadCallback([&](const auto&) {
      for (auto& window : windows)
        window->reloadAddressBarSettings();
    });
    auto thumbnailUpdates = env.thumbnails.subscribePendingUpload([&] {
      for (auto& window : windows)
        window->redraw();
    });
    env.wayland.setPointerEventCallback([&](const PointerEvent& event) {
      if (event.type == PointerEvent::Type::Button && event.pressed) {
        for (auto& window : windows)
          window->newInput(event.serial);
      }
      for (auto& window : windows) {
        if (window->pointer(event))
          break;
      }
    });
    env.wayland.setKeyboardEventCallback([&](const KeyboardEvent& event) {
      if (event.pressed && !event.repeat) {
        for (auto& window : windows)
          window->newInput(env.wayland.lastInputSerial());
      }
      for (auto& window : windows) {
        if (window->ownsKeyboard(env.wayland.lastKeyboardSurface())) {
          window->keyboard(event);
          break;
        }
      }
    });
    GioPollSource gio;
    ConfigPollSource config(env.config);
    FileWatchPollSource fileWatch(env.watcher);
    TimerPollSource timers;
    KeyRepeatPollSource repeat(env.wayland);
    bool quitting = false;
    MainLoop loop(
        env.wayland,
        [&] {
          return std::vector<PollSource*>{&gio, &config, &env.settings, &fileWatch, &timers, &repeat, &env.thumbnails};
        },
        [&] {
          std::erase_if(windows, [](const auto& window) { return window->closed(); });
          if (quitting)
            return env.workers == 0;
          if (service.awaitingRequest() || !windows.empty() || env.workers != 0)
            return false;
          // The frontend can queue a new request directly after closing the last
          // one, while its proxy still addresses the current D-Bus owner.
          if (!idleExpired && !idle.active())
            idle.start(std::chrono::seconds(1), [&] { idleExpired = true; });
          return idleExpired;
        },
        [&] {
          env.wayland.setPointerEventCallback({});
          env.wayland.setKeyboardEventCallback({});
          env.places.setChangedCallback({});
          env.settings.setReloadCallback({});
          windows.clear();
        },
        [&] {
          quitting = true;
          for (auto& window : windows)
            window->stop();
        }
    );
    loop.run();
    return 0;
  }
} // namespace filemanager::picker

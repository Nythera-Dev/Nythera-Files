#include "ui/window/detached_window_host.h"
#include "filemanager/settings/settings_window.h"

#include "core/ui_phase.h"
#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/config/inherited_preferences.h"
#include "filemanager/settings/settings_async.h"
#include "filemanager/ui/standard_toggle.h"
#include "filemanager/window/window_move_area.h"
#include "render/core/renderer.h"
#include "render/render_context.h"
#include "render/scene/input_area.h"
#include "ui/builders.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/glyph.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/roving_list_nav.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/separator.h"
#include "ui/palette.h"
#include "ui/scroll_into_view.h"
#include "ui/settings_layout.h"
#include "ui/style.h"
#include "ui/tooltip/tooltip_manager.h"
#include "ui/typography.h"
#include "wayland/wayland_connection.h"
#include "xdg-shell-client-protocol.h"

#include <algorithm>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <utility>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace filemanager {

  namespace {
    constexpr float kResizeEdgeThickness = 6.0F;
    constexpr float kCornerResizeSize = 12.0F;

    constexpr std::array<std::pair<std::uint32_t, wp_cursor_shape_device_v1_shape>, 8> kResizeEdges{
        {
            {XDG_TOPLEVEL_RESIZE_EDGE_TOP, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_N_RESIZE},
            {XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_S_RESIZE},
            {XDG_TOPLEVEL_RESIZE_EDGE_LEFT, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_W_RESIZE},
            {XDG_TOPLEVEL_RESIZE_EDGE_RIGHT, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_E_RESIZE},
            {XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NW_RESIZE},
            {XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NE_RESIZE},
            {XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SW_RESIZE},
            {XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SE_RESIZE},
        }
    };
  } // namespace

  SettingsWindow::SettingsWindow(
      WaylandConnection& wayland,
      RenderContext& renderContext,
      InheritedPreferences& inheritedPreferences,
      FileManagerSettings& settings,
      FilesRuntimeState& runtimeState,
      Callbacks callbacks,
      std::optional<FolderViewTarget> folder
  )
      : m_wayland(wayland),
        m_renderContext(renderContext),
        m_inheritedPreferences(inheritedPreferences),
        m_settings(settings),
        m_runtimeState(runtimeState),
        m_callbacks(std::move(callbacks)),
        m_folder(std::move(folder)) {
    if (m_folder) {
      m_selectedCategory = SettingsCategory::FilesAndFolders;
      m_preferredWidth = 660;
    }
    m_nav.setActiveCategoryAndSection(std::string(categoryDescriptor(m_selectedCategory).id));
  }

  SettingsWindow::~SettingsWindow() {
    *m_alive = false;
    close();
  }

  wl_surface* SettingsWindow::wlSurface() const noexcept {
    return m_surface ? m_surface->wlSurface() : nullptr;
  }

  bool SettingsWindow::ownsSurface(wl_surface* surface) const noexcept {
    if (surface == nullptr)
      return false;
    if (surface == wlSurface() || (m_folderWindow && m_folderWindow->ownsSurface(surface)))
      return true;
    return m_dropdown && m_dropdown->isSelectDropdownOpen() && m_dropdown->wlSurface() == surface;
  }

  bool SettingsWindow::open(ToplevelSurface* parent) {
    if (m_surface) {
      m_wayland.activateSurface(m_surface->wlSurface());
      return true;
    }
    if (!m_folder) {
      if (const auto saved = m_runtimeState.loadSettingsWindowSize()) {
        m_preferredWidth = saved->first;
        m_preferredHeight = saved->second;
      }
      m_modifiedOnly = false;
      m_searchQuery.clear();
      m_searchIndexDirty = true;
      m_shortcutEditor = {};
      const auto collapsed = m_runtimeState.loadCollapsedSettingsSections();
      m_disclosure.loadCollapsedKeys(
          std::unordered_set<std::string>(collapsed.begin(), collapsed.end())
      );
      if (m_selectedCategory == SettingsCategory::Integrations)
        refreshDependencies();
    }
    m_expandedColumnCategories.clear();
    m_expandedSearchColumnCategories.clear();
    m_confirmingPageReset = false;
    m_confirmingGlobalReset = false;
    m_contentDirty = true;

    auto host = std::make_unique<ui::DetachedWindowHost>(m_wayland, m_renderContext, m_animations);
    host->setHazeProfile("");
    auto* detached = host.get();
    m_surface = std::move(host);
    m_surface->setPrepareFrameCallback([this](bool update, bool layout) {
      prepareFrame(update, layout);
    });
    m_surface->setClosedCallback([this] { deferClose(); });

    ToplevelSurfaceConfig config{
        .width = m_preferredWidth,
        .height = m_preferredHeight,
        .minWidth = 640,
        .minHeight = 420,
        .title = m_folder ? "Configure View — " + m_folder->name : "Settings — Nythera Files",
        .appId = "dev.nythera.FileManager",
    };
    if (!detached->open(parent, config, 1280, 800)) {
      m_surface.reset();
      return false;
    }
    m_wayland.stopKeyRepeat();
    m_dropdown = std::make_unique<SelectDropdownPopup>(m_wayland, m_renderContext);
    m_dropdown->setShadowConfig(m_inheritedPreferences.shadowConfig());
    m_dropdown->setParent(
        m_surface->xdgSurface(), m_surface->wlSurface(),
        m_wayland.outputForSurface(m_surface->wlSurface())
    );
    m_input.setTextInputContext(m_surface->wlSurface(), m_wayland.textInputService());
    m_input.setCursorShapeCallback([this](std::uint32_t serial, std::uint32_t shape) {
      m_wayland.setCursorShape(serial, static_cast<wp_cursor_shape_device_v1_shape>(shape));
    });
    m_input.setHoverChangeCallback([this](InputArea*, InputArea* next) {
      if (m_surface) {
        TooltipManager::instance().onHoverChange(
            next,
            m_surface->xdgSurface(),
            m_wayland.outputForSurface(m_surface->wlSurface())
        );
      }
    });
    m_input.setFocusChangeCallback([](InputArea*, InputArea* next) {
      if (next != nullptr) {
        if (auto* scroll = findEnclosingScrollView(next))
          scrollNodeIntoScrollView(*scroll, nullptr, *next, Style::spaceSm);
      }
    });
    m_surface->requestLayout();
    return true;
  }

  SettingsWindow& SettingsWindow::folderViewWindow(FolderViewTarget folder) {
    if (!m_folderWindow || m_folderWindow->m_folder != folder) {
      m_folderWindow = std::make_unique<SettingsWindow>(
          m_wayland,
          m_renderContext,
          m_inheritedPreferences,
          m_settings,
          m_runtimeState,
          m_callbacks,
          std::move(folder)
      );
    }
    if (!m_folderWindow->isOpen())
      m_folderWindow->m_modifiedOnly = m_modifiedOnly;
    return *m_folderWindow;
  }

  void SettingsWindow::openFolderView(FolderViewTarget folder) {
    if (m_surface && !folderViewWindow(std::move(folder)).open(m_surface.get()))
      showStatus("Could not open Configure View", true);
  }

  void SettingsWindow::deferClose() {
    struct CloseRequest {
      SettingsWindow* self;
      std::weak_ptr<bool> alive;
    };
    g_idle_add(
        [](gpointer data) -> gboolean {
          std::unique_ptr<CloseRequest> request(static_cast<CloseRequest*>(data));
          const auto locked = request->alive.lock();
          if (locked && *locked)
            request->self->close();
          return G_SOURCE_REMOVE;
        },
        new CloseRequest{this, m_alive}
    );
  }

  void SettingsWindow::close() {
    ++m_openGeneration;
    m_folderWindow.reset();
    m_cacheMessages = {};
    m_pendingCacheRequests = 0;
    m_dependencyStatus.reset();
    m_dependencyRefreshPending = false;
    m_scrollToDependencies = false;
    m_optionalDependenciesSection = nullptr;
    if (!m_folder && m_surface && m_surface->width() >= 640 && m_surface->height() >= 420)
      (void)m_runtimeState.saveSettingsWindowSize(m_surface->width(), m_surface->height());
    if (m_dropdown)
      m_dropdown->closeSelectDropdown();
    m_dropdown.reset();
    m_input.setTextInputContext(nullptr, nullptr);
    m_input.pointerLeave();
    m_input.setSceneRoot(nullptr);
    m_frame.detach();
    m_sidebar = nullptr;
    m_sidebarNav = nullptr;
    m_contentScroll = nullptr;
    m_moveHandle = nullptr;
    m_headerRow = nullptr;
    m_modifiedFilter = nullptr;
    m_statusBanner = nullptr;
    m_sectionHeaders.clear();
    m_collapsibleCards.clear();
    m_scrollTargets.clear();
    m_resizeEdges.fill(nullptr);
    m_root.reset();
    if (m_surface) {
      m_surface->setSceneRoot(nullptr);
      m_surface.reset();
    }
  }

  void SettingsWindow::requestRebuild() {
    m_contentDirty = true;
    if (m_surface)
      m_surface->requestLayout();
  }

  void SettingsWindow::selectCategory(SettingsCategory category) {
    const bool clearingSearch = !m_searchQuery.empty();
    if (m_selectedCategory == category && !clearingSearch)
      return;
    m_searchQuery.clear();
    m_shortcutEditor.pending.reset();
    m_selectedCategory = category;
    m_nav.setActiveCategoryAndSection(std::string(categoryDescriptor(category).id));
    if (category != SettingsCategory::Integrations)
      m_scrollToDependencies = false;
    else if (m_surface && !m_dependencyStatus)
      refreshDependencies();
    m_contentScrollState.offset = 0.0F;
    m_confirmingPageReset = false;
    requestRebuild();
  }

  void SettingsWindow::updateTheme() {
    if (m_folderWindow)
      m_folderWindow->updateTheme();
    if (!m_surface)
      return;
    if (m_dropdown)
      m_dropdown->setShadowConfig(m_inheritedPreferences.shadowConfig());
    requestRebuild();
  }

  void SettingsWindow::onPreferencesReloaded() {
    if (m_folderWindow)
      m_folderWindow->onPreferencesReloaded();
    if (m_suppressExternalReload)
      return;
    m_shortcutEditor.pending.reset();
    m_confirmingPageReset = false;
    m_confirmingGlobalReset = false;
    m_searchIndexDirty = true;
    requestRebuild();
  }

  bool SettingsWindow::mutatePreferences(const std::function<bool(FileManagerSettings&)>& fn) {
    const auto previous = m_settings.preferences();
    m_suppressExternalReload = true;
    const bool ok = fn(m_settings);
    m_suppressExternalReload = false;
    if (ok) {
      m_searchIndexDirty = true;
      if (m_statusIsError)
        dismissStatus();
      if (m_callbacks.onPreferencesChanged && m_settings.preferences() != previous)
        m_callbacks.onPreferencesChanged(previous);
      requestRebuild();
      return true;
    }
    const auto message = m_settings.lastSaveError().empty()
        ? std::string("Could not save preference change")
        : m_settings.lastSaveError();
    showStatus(message, true);
    requestRebuild();
    return false;
  }

  bool
  SettingsWindow::mutateSearchPreferences(const std::function<bool(FileManagerSettings&)>& fn) {
    const auto previous = m_settings.searchSettings();
    m_suppressExternalReload = true;
    const bool ok = fn(m_settings);
    m_suppressExternalReload = false;
    if (ok) {
      m_searchIndexDirty = true;
      if (m_statusIsError)
        dismissStatus();
      if (m_callbacks.onSearchSettingsChanged && m_settings.searchSettings() != previous)
        m_callbacks.onSearchSettingsChanged(previous);
      requestRebuild();
      return true;
    }
    const auto message = m_settings.lastSaveError().empty()
        ? std::string("Could not save search preference")
        : m_settings.lastSaveError();
    showStatus(message, true);
    requestRebuild();
    return false;
  }

  bool SettingsWindow::currentPageHasOverrides() const {
    if (m_folder)
      return m_settings.hasPreferenceKey({"files", "folder_views", m_folder->id});
    const auto keys = categoryResettableKeys(m_selectedCategory);
    return std::ranges::any_of(keys, [this](const auto& path) {
      return m_settings.hasPreferenceKey(path);
    });
  }

  bool SettingsWindow::anySettingsHasOverrides() const {
    const auto keys = allResettablePreferenceKeys();
    return std::ranges::any_of(keys, [this](const auto& path) {
      return m_settings.hasPreferenceKey(path);
    });
  }

  void SettingsWindow::resetCurrentPage() {
    if (!m_confirmingPageReset) {
      m_confirmingPageReset = true;
      requestRebuild();
      return;
    }
    m_confirmingPageReset = false;
    if (m_folder) {
      if (mutatePreferences([this](FileManagerSettings& settings) {
            return settings.resetFolderView(m_folder->id);
          }))
        showStatus("Reset folder view", false);
      return;
    }
    const auto keys = categoryResettableKeys(m_selectedCategory);
    if (mutatePreferences([&keys](FileManagerSettings& settings) {
          return settings.resetKeys(keys);
        })) {
      showStatus(
          std::string("Reset ")
              + std::string(categoryDescriptor(m_selectedCategory).label)
              + " to defaults",
          false
      );
    }
  }

  void SettingsWindow::resetAllPreferences() {
    if (!m_confirmingGlobalReset) {
      m_confirmingGlobalReset = true;
      requestRebuild();
      return;
    }
    m_confirmingGlobalReset = false;
    const auto keys = allResettablePreferenceKeys();
    if (mutatePreferences([&keys](FileManagerSettings& settings) {
          return settings.resetKeys(keys);
        })) {
      showStatus("Reset all settings to defaults", false);
    }
  }

  void SettingsWindow::showStatus(std::string message, bool isError) {
    m_statusMessage = std::move(message);
    m_statusIsError = isError;
    m_frame.setStatusMessage(m_statusMessage, m_statusIsError);
    if (m_surface)
      m_surface->requestLayout();
  }

  void SettingsWindow::dismissStatus() {
    m_statusMessage.clear();
    m_statusIsError = false;
    m_frame.clearStatusMessage();
    if (m_surface)
      m_surface->requestLayout();
  }

  void SettingsWindow::persistCollapsedSections() {
    const auto& keys = m_disclosure.collapsedKeys();
    (void)m_runtimeState.saveCollapsedSettingsSections(
        std::vector<std::string>(keys.begin(), keys.end())
    );
  }

  void SettingsWindow::showOptionalDependencies() {
    m_modifiedOnly = false;
    m_scrollToDependencies = true;
    if (!m_disclosure.isExpanded("integrations", "Optional Dependencies")) {
      m_disclosure.setExpanded("integrations", "Optional Dependencies", true);
      persistCollapsedSections();
    }
    selectCategory(SettingsCategory::Integrations);
    if (!m_dependencyStatus)
      refreshDependencies();
    requestRebuild();
  }

  void SettingsWindow::toggleSection(std::string sectionKey) {
    (void)m_disclosure.toggle("", sectionKey);
    persistCollapsedSections();
    requestRebuild();
  }

  void SettingsWindow::refreshDependencies() {
    if (m_dependencyRefreshPending)
      return;
    m_dependencyRefreshPending = true;
    runSettingsWork(
        findOptionalDependencies,
        [this, alive = std::weak_ptr<bool>(m_alive), generation = m_openGeneration](auto status) {
          const auto life = alive.lock();
          if (!life || !*life || generation != m_openGeneration)
            return;
          m_dependencyStatus = std::move(status);
          m_dependencyRefreshPending = false;
          if (m_callbacks.onDependenciesRefreshed)
            m_callbacks.onDependenciesRefreshed(*m_dependencyStatus);
          requestRebuild();
        }
    );
    requestRebuild();
  }

  void SettingsWindow::manageCaches(std::optional<FilesCache> cache, bool clear) {
    if (!m_callbacks.onManageCache || m_pendingCacheRequests)
      return;
    const auto first = cache ? static_cast<std::size_t>(*cache) : 0;
    const auto end = cache ? first + 1 : m_cacheMessages.size();
    m_pendingCacheRequests = end - first;
    for (auto i = first; i < end; ++i) {
      m_cacheMessages[i] = clear ? "Clearing…" : "Checking usage…";
      m_callbacks.onManageCache(
          static_cast<FilesCache>(i),
          clear,
          [this, alive = std::weak_ptr<bool>(m_alive), generation = m_openGeneration, i](
              std::string message
          ) {
            const auto life = alive.lock();
            if (!life || !*life || generation != m_openGeneration)
              return;
            m_cacheMessages[i] = std::move(message);
            --m_pendingCacheRequests;
            requestRebuild();
          }
      );
    }
    requestRebuild();
  }

  SettingsPageContext SettingsWindow::makePageContext() {
    const auto saveFromDialog = [this, alive = std::weak_ptr<bool>(m_alive)](const auto& fn) {
      const auto life = alive.lock();
      return life && *life && mutatePreferences(fn);
    };
    return {
        .settings = m_settings,
        .scale = 1.0F,
        .modifiedOnly = m_modifiedOnly,
        .mutate = [this](
                      const std::function<bool(FileManagerSettings&)>& fn
                  ) { return mutatePreferences(fn); },
        .mutateSearch = [this](
                            const std::function<bool(FileManagerSettings&)>& fn
                        ) { return mutateSearchPreferences(fn); },
        .manageCustomSearches = m_callbacks.onManageCustomSearches,
        .editCustomSearch = m_callbacks.onEditCustomSearch,
        .manageCaches = [this](auto cache, bool clear) { manageCaches(cache, clear); },
        .cacheMessages = &m_cacheMessages,
        .cacheBusy = m_pendingCacheRequests != 0,
        .dependencyStatus = m_dependencyStatus ? &*m_dependencyStatus : nullptr,
        .dependencyRefreshPending = m_dependencyRefreshPending,
        .refreshDependencies = [this] { refreshDependencies(); },
        .optionalDependenciesSection = &m_optionalDependenciesSection,
        .chooseFile =
            [this](FileDialogOptions options, auto callback) {
              const std::weak_ptr<bool> alive = m_alive;
              if (!FileDialog::open(
                      std::move(options),
                      [this, alive, callback = std::move(callback)](auto result) {
                        const auto life = alive.lock();
                        if (life && *life && isOpen() && result)
                          callback(*result);
                      }
                  ))
                showStatus("Could not open the file picker", true);
            },
        .exportTheme = m_callbacks.onExportTheme,
        .pickColor =
            [this](std::string title, Color initial, std::function<void(Color)> apply) {
              if (!m_callbacks.onPickColor)
                return;
              const std::weak_ptr<bool> alive = m_alive;
              m_callbacks.onPickColor(
                  std::move(title),
                  initial,
                  [this, alive, apply = std::move(apply)](Color color) {
                    const auto life = alive.lock();
                    if (life && *life && isOpen())
                      apply(color);
                  }
              );
            },
        .clearRecentHistory = m_callbacks.onClearRecentHistory,
        .clearSearchHistory = m_callbacks.onClearSearchHistory,
        .showStatus = [this](std::string msg, bool err) { showStatus(std::move(msg), err); },
        .configureFolderView =
            [this](FolderViewTarget folder) { openFolderView(std::move(folder)); },
        .editCustomTool =
            [this, saveFromDialog](external_tools::Tool tool) {
              if (m_callbacks.editCustomTool)
                m_callbacks.editCustomTool(surface(), tool, saveFromDialog);
            },
        .manageAssociations =
            [this, saveFromDialog] {
              if (m_callbacks.manageAssociations)
                m_callbacks.manageAssociations(surface(), saveFromDialog);
            },
        .editCustomAction =
            [this, saveFromDialog](auto id) {
              if (m_callbacks.editCustomAction)
                m_callbacks.editCustomAction(surface(), std::move(id), saveFromDialog);
            },
        .removeCustomAction =
            [this, saveFromDialog](auto id) {
              if (m_callbacks.removeCustomAction)
                m_callbacks.removeCustomAction(surface(), std::move(id), saveFromDialog);
            },
        .editContextMenu =
            [this, saveFromDialog](context_menus::Menu menu) {
              if (m_callbacks.editContextMenu)
                m_callbacks.editContextMenu(surface(), menu, saveFromDialog);
            },
        .statePath = m_runtimeState.statePath(),
        .openDirectory = m_callbacks.openDirectory,
        .openTemplatesDirectory =
            [this] {
              if (m_callbacks.openTemplatesDirectory) {
                auto error = m_callbacks.openTemplatesDirectory();
                if (!error.empty())
                  showStatus(std::move(error), true);
              }
            },
    };
  }

  void SettingsWindow::addResizeEdges(Flex& root) {
    for (std::size_t i = 0; i < kResizeEdges.size(); ++i) {
      const auto [edge, cursor] = kResizeEdges[i];
      auto area = std::make_unique<InputArea>();
      area->setParticipatesInLayout(false);
      area->setAcceptedButtons(InputArea::buttonMask(BTN_LEFT));
      area->setCursorShape(cursor);
      area->setPropagateEvents(false);
      area->setOnPress([this, edge](const InputArea::PointerData& data) {
        if (data.pressed
            && data.serial
            && m_surface
            && m_surface->xdgToplevel()
            && m_wayland.seat()) {
          m_input.cancelPointerCapture();
          xdg_toplevel_resize(m_surface->xdgToplevel(), m_wayland.seat(), data.serial, edge);
        }
      });
      m_resizeEdges[i] = static_cast<InputArea*>(root.addChild(std::move(area)));
    }
  }

  void SettingsWindow::layoutResizeEdges(float width, float height) {
    const float e = kResizeEdgeThickness;
    const float c = kCornerResizeSize;
    const std::array<LayoutRect, 8> rects{{
        {c, 0.0F, std::max(0.0F, width - 2.0F * c), e},
        {c, std::max(0.0F, height - e), std::max(0.0F, width - 2.0F * c), e},
        {0.0F, c, e, std::max(0.0F, height - 2.0F * c)},
        {std::max(0.0F, width - e), c, e, std::max(0.0F, height - 2.0F * c)},
        {0.0F, 0.0F, c, c},
        {std::max(0.0F, width - c), 0.0F, c, c},
        {0.0F, std::max(0.0F, height - c), c, c},
        {std::max(0.0F, width - c), std::max(0.0F, height - c), c, c},
    }};
    for (std::size_t i = 0; i < m_resizeEdges.size(); ++i) {
      if (m_resizeEdges[i] != nullptr) {
        m_resizeEdges[i]->setPosition(rects[i].x, rects[i].y);
        m_resizeEdges[i]->setSize(rects[i].width, rects[i].height);
      }
    }
  }

  void SettingsWindow::buildSceneForTesting(
      Renderer& renderer,
      std::uint32_t width,
      std::uint32_t height
  ) {
    buildScene(renderer, width, height);
  }

  void SettingsWindow::buildCategoryPage(
      SettingsCategory category,
      Flex& parent,
      const SettingsPageContext& ctx
  ) {
    switch (category) {
    case SettingsCategory::General:
      buildGeneralSettingsPage(parent, ctx);
      break;
    case SettingsCategory::Appearance:
      buildAppearanceSettingsPage(parent, ctx);
      break;
    case SettingsCategory::Navigation:
      buildNavigationSettingsPage(parent, ctx);
      break;
    case SettingsCategory::FilesAndFolders:
      buildFilesFoldersSettingsPage(parent, ctx);
      break;
    case SettingsCategory::FilePicker:
      buildFilePickerSettingsPage(parent, ctx);
      break;
    case SettingsCategory::Search:
      buildSearchSettingsPage(parent, ctx);
      break;
    case SettingsCategory::Integrations:
      buildIntegrationsSettingsPage(parent, ctx);
      break;
    case SettingsCategory::Customisation:
      buildCustomisationSettingsPage(parent, ctx);
      break;
    case SettingsCategory::Shortcuts:
      buildShortcutsSettingsPage(parent, ctx);
      break;
    case SettingsCategory::Advanced:
      buildAdvancedSettingsPage(parent, ctx);
      break;
    case SettingsCategory::MaintenanceAndDiagnostics:
      buildMaintenanceSettingsPage(parent, ctx);
      break;
    }
  }

  void SettingsWindow::onSearchQueryChanged(std::string_view query) {
    m_searchQuery = std::string(query);
    m_confirmingPageReset = false;
    m_contentScrollState.offset = 0.0F;
    requestRebuild();
  }

  void SettingsWindow::rebuildSearchIndexIfNeeded() {
    if (!m_searchIndexDirty)
      return;
    Flex dummyRoot;
    ShortcutEditorState dummyShortcutEditor;
    std::set<std::string_view> dummyColumnCategories;
    std::string activeGroupId;
    std::string activeGroupLabel;
    std::vector<ui::SettingsSearchEntry> entries;

    auto ctx = makePageContext();
    ctx.modifiedOnly = false;
    ctx.shortcutEditor = &dummyShortcutEditor;
    ctx.expandedColumnCategories = &dummyColumnCategories;
    ctx.disclosure = &m_disclosure;
    ctx.activeGroupId = &activeGroupId;
    ctx.activeGroupLabel = &activeGroupLabel;
    ctx.searchEntries = &entries;

    for (const auto& descriptor : kSettingsCategories) {
      activeGroupId.clear();
      activeGroupLabel.clear();
      ctx.categoryId = descriptor.id;
      ctx.categoryLabel = descriptor.label;
      buildCategoryPage(descriptor.category, dummyRoot, ctx);
      while (!dummyRoot.children().empty())
        (void)dummyRoot.removeChild(dummyRoot.children().back().get());
    }

    m_searchIndex.setEntries(std::move(entries));
    m_searchIndexDirty = false;
  }

  void SettingsWindow::navigateToSearchResult(const ui::SettingsSearchEntry& entry) {
    const auto categoryIt = std::ranges::find_if(kSettingsCategories, [&](const auto& desc) {
      return desc.id == entry.categoryId;
    });
    if (categoryIt == kSettingsCategories.end())
      return;

    const bool wasExpanded =
        entry.groupId.empty() || m_disclosure.isExpanded(entry.categoryId, entry.groupId);
    m_nav.navigateTo(
        {
            .categoryId = entry.categoryId,
            .sectionId = entry.sectionId,
            .groupId = entry.groupId,
            .settingKey = entry.settingKey,
            .requiresAdvanced = entry.advanced,
        },
        &m_disclosure
    );
    if (!wasExpanded)
      persistCollapsedSections();

    m_selectedCategory = categoryIt->category;
    m_searchQuery.clear();
    m_confirmingPageReset = false;
    m_contentScrollState.offset = 0.0F;
    if (m_selectedCategory != SettingsCategory::Integrations)
      m_scrollToDependencies = false;
    else if (m_surface && !m_dependencyStatus)
      refreshDependencies();
    requestRebuild();
  }

  void SettingsWindow::buildSearchResults(Flex& parent, float scale) {
    rebuildSearchIndexIfNeeded();
    const auto results = m_searchIndex.search(
        m_searchQuery,
        {.showAdvanced = true, .modifiedOnly = m_modifiedOnly, .maxResults = 50}
    );
    if (results.empty()) {
      m_frame.setEmptyState(
          "No matching settings",
          m_modifiedOnly ? "No modified settings match \"" + m_searchQuery + "\"."
                         : "No settings match \"" + m_searchQuery + "\"."
      );
      m_frame.showEmptyState(true);
      return;
    }

    struct CategoryGroup {
      const SettingsCategoryDescriptor* descriptor = nullptr;
      std::vector<const ui::SettingsSearchEntry*> entries;
    };
    std::vector<CategoryGroup> groups;
    for (const auto& result : results) {
      if (result.entry == nullptr)
        continue;
      const auto descIt = std::ranges::find_if(kSettingsCategories, [&](const auto& desc) {
        return desc.id == result.entry->categoryId;
      });
      if (descIt == kSettingsCategories.end())
        continue;
      auto groupIt = std::ranges::find_if(groups, [&](const CategoryGroup& g) {
        return g.descriptor == &(*descIt);
      });
      if (groupIt == groups.end()) {
        groups.push_back({.descriptor = &(*descIt), .entries = {result.entry}});
      } else {
        groupIt->entries.push_back(result.entry);
      }
    }

    for (const auto& group : groups) {
      Flex* body = nullptr;
      parent.addChild(
          ui::column(
              {.align = FlexAlign::Stretch,
               .gap = Style::spaceSm * scale,
               .configure = [scale](Flex& card) { card.setCardStyle(scale, 0.4F); }},
              ui::row(
                  {.align = FlexAlign::Center, .gap = Style::spaceSm * scale},
                  ui::glyph({
                      .glyph = std::string(group.descriptor->glyph),
                      .glyphSize = Style::fontSizeTitle * scale,
                      .color = colorSpecFromRole(ColorRole::Primary),
                  }),
                  ui::label({
                      .text = std::string(group.descriptor->label),
                      .fontSize = typographyStyle(TypographyRole::SectionHeading, scale).fontSize,
                      .fontWeight =
                          typographyStyle(TypographyRole::SectionHeading, scale).fontWeight,
                      .color = colorSpecFromRole(ColorRole::Primary),
                  })
              ),
              ui::column({.out = &body, .align = FlexAlign::Stretch, .gap = Style::spaceXs * scale})
          )
      );

      for (const auto* entry : group.entries) {
        const std::string label =
            entry->groupLabel.empty() || entry->groupLabel == entry->title
            ? entry->title
            : (entry->groupLabel + " — " + entry->title);
        auto rowCol = ui::column({.align = FlexAlign::Stretch, .gap = 2.0F * scale});
        rowCol->addChild(
            ui::button({
                .text = label,
                .glyph = "arrow-up-right",
                .fontSize = Style::fontSizeBody * scale,
                .glyphSize = Style::fontSizeBody * scale,
                .controlHeight = Style::controlHeightSm * scale,
                .contentAlign = ButtonContentAlign::Start,
                .variant = ButtonVariant::Embedded,
                .paddingV = Style::spaceXs * scale,
                .paddingH = Style::spaceSm * scale,
                .radius = Style::scaledRadiusSm(scale),
                .onClick = [this, target = *entry] { navigateToSearchResult(target); },
                .configure =
                    [key = "search-result:" + entry->settingKey](Button& button) {
                      if (button.inputArea() != nullptr)
                        button.inputArea()->setTabFocusKey(key);
                    },
            })
        );
        if (!entry->subtitle.empty()) {
          rowCol->addChild(
              ui::label({
                  .text = entry->subtitle,
                  .fontSize = Style::fontSizeCaption * scale,
                  .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
                  .maxLines = 0,
              })
          );
        }
        body->addChild(std::move(rowCol));
      }
    }
  }

  void SettingsWindow::buildScene(Renderer& renderer, std::uint32_t width, std::uint32_t height) {
    const auto w = static_cast<float>(width);
    const auto h = static_cast<float>(height);
    constexpr float scale = 1.0F;

    if (m_dropdown)
      m_dropdown->closeSelectDropdown();
    auto focus = m_input.captureTabFocus();
    m_input.setSceneRoot(nullptr);
    m_frame.detach();
    m_sidebar = nullptr;
    m_sidebarNav = nullptr;
    m_contentScroll = nullptr;
    m_moveHandle = nullptr;
    m_headerRow = nullptr;
    m_modifiedFilter = nullptr;
    m_statusBanner = nullptr;
    m_sectionHeaders.clear();
    m_collapsibleCards.clear();
    m_scrollTargets.clear();
    m_resizeEdges.fill(nullptr);

    const auto& currentDesc = categoryDescriptor(m_selectedCategory);
    const bool searchActive = !m_folder && !m_searchQuery.empty();
    const std::string headerTitle = m_folder
        ? std::string("Configure View")
        : (searchActive ? std::string("Search Results") : std::string(currentDesc.label));
    const std::string headerGlyph = m_folder
        ? std::string("folder")
        : (searchActive ? std::string("search") : std::string(currentDesc.glyph));

    auto root = m_frame.build({
        .scale = scale,
        .sidebarWidth = m_sidebarWidth,
        .showSidebar = !m_folder,
        .sidebarTitle = "Settings",
        .showSearch = !m_folder,
        .searchPlaceholder = "Search settings...",
        .searchQuery = m_searchQuery,
        .headerTitle = headerTitle,
        .headerGlyph = headerGlyph,
        .showCloseButton = true,
        .sidebarScrollState = &m_sidebarScrollState,
        .contentScrollState = &m_contentScrollState,
        .onSearchChanged = [this](std::string_view query) { onSearchQueryChanged(query); },
        .onClose = [this] { deferClose(); },
        .onSidebarWidthChanged = [this](float width) { m_sidebarWidth = width; },
        .onSidebarWidthCommitted = [this](float width) { m_sidebarWidth = width; },
        .onSetCursorShape =
            [this](std::uint32_t shape) {
              if (m_pointerSerial != 0U)
                m_wayland.setCursorShape(m_pointerSerial, shape);
            },
        .onCancelPointerCapture = [this] { m_input.cancelPointerCapture(); },
        .onPointerLeave = [this] { m_input.pointerLeave(); },
        .onRequestLayout =
            [this] {
              if (m_surface)
                m_surface->requestLayout();
            },
        .onRequestRedraw =
            [this] {
              if (m_surface)
                m_surface->requestRedraw();
            },
    });
    root->setSize(w, h);
    if (m_dropdown)
      root->setPopupContext(m_dropdown.get());

    const auto mode = m_settings.transparencyMode();
    const float bgOpacity = detachedPanelBackgroundOpacityForTransparencyMode(mode);
    root->setFill(colorSpecFromRole(ColorRole::Surface, bgOpacity));
    root->setBorder(colorSpecFromRole(ColorRole::OutlineVariant), Style::borderWidth);
    root->setRadius(Style::scaledRadiusMd(scale));

    if (!m_folder) {
      if (auto* sidebar = m_frame.sidebar()) {
        sidebar->setFill(
            colorSpecFromRole(
                ColorRole::SurfaceContainerLow,
                panelCardOpacityForTransparencyMode(mode, bgOpacity)
            )
        );
        sidebar->setFillHeight(true);
      }

      std::vector<ui::SettingsSidebarItem> sidebarItems;
      sidebarItems.reserve(kSettingsCategories.size());
      for (const auto& descriptor : kSettingsCategories) {
        sidebarItems.push_back({
            .id = std::string(descriptor.id),
            .label = std::string(descriptor.label),
            .glyph = std::string(descriptor.glyph),
            .selected = !searchActive && descriptor.category == m_selectedCategory,
            .onSelect =
                [this, category = descriptor.category] {
                  selectCategory(category);
                },
        });
      }
      m_frame.setSidebarItems(sidebarItems);

      if (auto* footer = m_frame.sidebarFooter()) {
        footer->setVisible(true);
        footer->setParticipatesInLayout(true);
        footer->addChild(std::make_unique<Separator>());
        const bool hasAnyOverrides = anySettingsHasOverrides();
        footer->addChild(
            ui::button({
                .text = m_confirmingGlobalReset ? "Confirm Reset All" : "Reset All Settings",
                .glyph = "refresh",
                .fontSize = Style::fontSizeCaption * scale,
                .glyphSize = Style::fontSizeCaption * scale,
                .enabled = hasAnyOverrides,
                .variant =
                    m_confirmingGlobalReset ? ButtonVariant::Destructive : ButtonVariant::Embedded,
                .minHeight = Style::controlHeightSm * scale,
                .paddingV = Style::spaceXs * scale,
                .paddingH = Style::spaceSm * scale,
                .radius = Style::scaledRadiusSm(scale),
                .onClick = [this] { resetAllPreferences(); },
            })
        );
      }
    }

    if (auto* headerActions = m_frame.headerActions()) {
      auto modifiedFilter = makeStandardToggle({
          .checked = m_modifiedOnly,
          .size = StandardToggleSize::Compact,
          .label = "Modified",
          .onChange =
              [this](bool checked) {
                m_modifiedOnly = checked;
                m_confirmingPageReset = false;
                m_confirmingGlobalReset = false;
                m_contentScrollState.offset = 0.0F;
                requestRebuild();
              },
          .tabFocusKey = "preferences:modified-only",
          .tooltip = "Show modified settings only.",
      });
      m_modifiedFilter = modifiedFilter.get();
      headerActions->addChild(std::move(modifiedFilter));
      if (!searchActive && currentPageHasOverrides()) {
        headerActions->addChild(
            ui::button({
                .text = m_folder
                    ? (m_confirmingPageReset ? "Confirm Reset Folder" : "Reset Folder View")
                    : (m_confirmingPageReset ? "Confirm Reset Page" : "Reset Page"),
                .fontSize = Style::fontSizeCaption * scale,
                .variant =
                    m_confirmingPageReset ? ButtonVariant::Destructive : ButtonVariant::Embedded,
                .minHeight = Style::controlHeightSm * scale,
                .paddingV = Style::spaceXs * scale,
                .paddingH = Style::spaceSm * scale,
                .radius = Style::scaledRadiusMd(scale),
                .onClick = [this] { resetCurrentPage(); },
            })
        );
      }
    }

    if (auto* headerRow = m_frame.headerRow()) {
      m_moveHandle = static_cast<InputArea*>(
          headerRow->insertChildAt(0, makeWindowMoveArea(m_input, m_surface, m_wayland))
      );
    }

    if (!m_statusMessage.empty())
      m_frame.setStatusMessage(m_statusMessage, m_statusIsError);

    m_sidebar = m_frame.sidebar();
    m_sidebarNav = m_frame.sidebarNav();
    m_headerRow = m_frame.headerRow();
    m_statusBanner = m_frame.statusBanner();
    m_contentScroll = m_frame.contentScroll();

    auto* pageBody = m_frame.contentBody();
    std::vector<std::pair<Flex*, Flex*>> cards;
    m_optionalDependenciesSection = nullptr;

    if (m_folder) {
      pageBody->addChild(
          ui::column(
              {.align = FlexAlign::Stretch, .gap = Style::spaceXs * scale},
              ui::label(
                  {.text = m_folder->name,
                   .fontSize = typographyStyle(TypographyRole::SectionHeading, scale).fontSize,
                   .fontWeight = typographyStyle(TypographyRole::SectionHeading, scale).fontWeight}
              ),
              ui::label({
                  .text = m_folder->path.empty()
                      ? "No XDG folder configured."
                      : sanitizeFilenameForDisplay(m_folder->path.native()),
                  .fontSize = Style::fontSizeCaption * scale,
                  .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
                  .maxLines = 0,
              })
          )
      );
      auto ctx = makePageContext();
      ctx.cards = &cards;
      ctx.collapsibleCards = &m_collapsibleCards;
      ctx.scrollTargets = &m_scrollTargets;
      ctx.expandedColumnCategories = &m_expandedColumnCategories;
      ctx.categoryId = currentDesc.id;
      ctx.categoryLabel = currentDesc.label;
      ctx.disclosure = &m_disclosure;
      ctx.toggleSection = [this](std::string key) { toggleSection(std::move(key)); };
      ctx.sectionHeaders = &m_sectionHeaders;
      ctx.rebuild = [this] { requestRebuild(); };
      buildFolderViewEditor(*pageBody, ctx, *m_folder);
    } else if (searchActive) {
      buildSearchResults(*pageBody, scale);
    } else {
      std::string activeGroupId;
      std::string activeGroupLabel;
      auto ctx = makePageContext();
      ctx.cards = &cards;
      ctx.collapsibleCards = &m_collapsibleCards;
      ctx.scrollTargets = &m_scrollTargets;
      ctx.shortcutEditor = &m_shortcutEditor;
      ctx.expandedColumnCategories = m_selectedCategory == SettingsCategory::Search
          ? &m_expandedSearchColumnCategories
          : &m_expandedColumnCategories;
      ctx.categoryId = currentDesc.id;
      ctx.categoryLabel = currentDesc.label;
      ctx.disclosure = &m_disclosure;
      ctx.activeGroupId = &activeGroupId;
      ctx.activeGroupLabel = &activeGroupLabel;
      ctx.toggleSection = [this](std::string key) { toggleSection(std::move(key)); };
      ctx.sectionHeaders = &m_sectionHeaders;
      ctx.rebuild = [this] { requestRebuild(); };
      buildCategoryPage(m_selectedCategory, *pageBody, ctx);
    }

    if (!searchActive && m_modifiedOnly) {
      for (const auto& [card, body] : cards) {
        if (card == nullptr || body == nullptr || !body->children().empty())
          continue;
        const auto removedCard = pageBody->removeChild(card);
        if (!removedCard)
          continue;

        // Keep the detached subtree alive while unregistering its headers.
        std::erase_if(m_sectionHeaders, [card](const auto& section) {
          for (const Node* node = section.first; node != nullptr; node = node->parent()) {
            if (node == card)
              return true;
          }
          return false;
        });
        std::erase_if(m_collapsibleCards, [card](const auto& c) { return c.card == card; });
      }
    }
    if (!searchActive && m_modifiedOnly && pageBody->children().empty()) {
      m_frame.setEmptyState(
          "No settings modified",
          "No settings have been modified in this category."
      );
      m_frame.showEmptyState(true);
    }

    addResizeEdges(*root);

    layoutScene(*root, renderer, w, h);
    m_root = std::move(root);
    m_input.setSceneRoot(m_root.get());
    m_input.restoreTabFocus(std::move(focus));
    if (m_surface)
      m_surface->setSceneRoot(m_root.get());
    m_contentDirty = false;
  }

  void SettingsWindow::layoutScene(Flex& root, Renderer& renderer, float width, float height) {
    root.arrange(renderer, {0.0F, 0.0F, width, height});
    if (!m_nav.pendingScrollTargetKey().empty() || !m_nav.pendingScrollGroupId().empty()) {
      Node* target = nullptr;
      if (const auto it = m_scrollTargets.find(m_nav.pendingScrollTargetKey());
          it != m_scrollTargets.end()) {
        target = it->second;
      } else if (const auto groupIt = m_scrollTargets.find(m_nav.pendingScrollGroupId());
                 groupIt != m_scrollTargets.end()) {
        target = groupIt->second;
      }
      if (target != nullptr)
        m_frame.scrollToTarget(target, Style::spaceMd);
      m_nav.clearPendingScrollTarget();
    }
    if (m_scrollToDependencies && m_optionalDependenciesSection) {
      m_scrollToDependencies = false;
      m_frame.scrollToTarget(m_optionalDependenciesSection, 0.0F);
    }
    if (m_moveHandle && m_headerRow) {
      m_moveHandle->setPosition(0.0F, 0.0F);
      m_moveHandle->setSize(m_headerRow->width(), m_headerRow->height());
    }
    for (const auto& card : m_collapsibleCards)
      card.syncHeaderHitArea();
    for (const auto& [header, hit] : m_sectionHeaders) {
      if (header != nullptr && hit != nullptr) {
        hit->setPosition(0.0F, 0.0F);
        hit->setSize(header->width(), header->height());
      }
    }
    layoutResizeEdges(width, height);
  }

  void SettingsWindow::updateScene(Renderer& renderer, std::uint32_t width, std::uint32_t height) {
    UiPhaseScope layoutPhase(UiPhase::Layout);
    // The dispatcher must keep the same input areas across frames during a press.
    if (m_contentDirty || !m_root)
      buildScene(renderer, width, height);
    else
      layoutScene(*m_root, renderer, static_cast<float>(width), static_cast<float>(height));
  }

  void SettingsWindow::prepareFrame(bool update, bool layout) {
    if (!m_surface || m_surface->width() == 0 || m_surface->height() == 0)
      return;
    m_renderContext.makeCurrent(m_surface->renderTarget());
    auto& renderer = m_surface->renderTarget().renderer();
    if (layout || update || m_contentDirty)
      updateScene(renderer, m_surface->width(), m_surface->height());
  }

  bool SettingsWindow::handlePointer(const PointerEvent& event) {
    if (m_folderWindow && m_folderWindow->ownsSurface(event.surface))
      return m_folderWindow->handlePointer(event);
    if (m_dropdown && m_dropdown->onPointerEvent(event))
      return true;
    if (!m_surface || event.surface != m_surface->wlSurface())
      return false;
    const auto x = static_cast<float>(event.sx);
    const auto y = static_cast<float>(event.sy);
    if (event.serial != 0U)
      m_pointerSerial = event.serial;
    if (!m_folder && m_frame.handlePointer(event, x, y)) {
      m_surface->requestUpdate();
      return true;
    }
    if (event.type == PointerEvent::Type::Enter || event.type == PointerEvent::Type::Motion)
      TooltipManager::instance().setPointerPosition(x, y);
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
      m_input.pointerButton(x, y, event.button, event.pressed, event.serial, event.time, false);
      break;
    case PointerEvent::Type::Axis:
      m_input.pointerAxis(
          x,
          y,
          event.axis,
          event.axisSource,
          event.axisValue,
          event.axisDiscrete,
          event.axisValue120,
          event.axisLines,
          event.axisGestureSerial
      );
      break;
    }
    m_surface->requestUpdate();
    return true;
  }

  void SettingsWindow::handleKeyboard(const KeyboardEvent& event) {
    if (m_folderWindow && m_folderWindow->ownsSurface(m_wayland.lastKeyboardSurface())) {
      m_folderWindow->handleKeyboard(event);
      return;
    }
    if (m_dropdown && m_dropdown->isSelectDropdownOpen()) {
      m_dropdown->onKeyboardEvent(event);
      return;
    }
    if (auto* area = m_input.focusedArea(); area && area->capturesAllKeys()) {
      if (!event.repeat)
        area->dispatchKey(event.sym, event.utf32, event.modifiers, event.pressed, event.preedit);
      if (m_surface)
        m_surface->requestUpdate();
      return;
    }
    if (event.pressed
        && !event.repeat
        && event.sym == XKB_KEY_Escape
        && (event.modifiers & (KeyMod::Ctrl | KeyMod::Shift | KeyMod::Alt | KeyMod::Super)) == 0U) {
      if (m_shortcutEditor.pending) {
        m_shortcutEditor.pending.reset();
        requestRebuild();
        return;
      }
      if (m_confirmingPageReset || m_confirmingGlobalReset) {
        m_confirmingPageReset = false;
        m_confirmingGlobalReset = false;
        requestRebuild();
        return;
      }
      if (!m_searchQuery.empty()) {
        m_searchQuery.clear();
        m_contentScrollState.offset = 0.0F;
        requestRebuild();
        return;
      }
      deferClose();
      return;
    }
    m_input.keyEvent(
        event.sym,
        event.utf32,
        event.modifiers,
        event.pressed,
        event.preedit,
        event.repeat
    );
    if (m_surface)
      m_surface->requestUpdate();
  }

} // namespace filemanager

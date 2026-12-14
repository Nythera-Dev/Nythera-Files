#include "filemanager/window/main_window_controller.h"

#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/interaction/file_interaction.h"
#include "filemanager/menus/file_menu_controller.h"
#include "filemanager/menus/menu_ids.h"
#include "filemanager/navigation/navigation_controller.h"
#include "filemanager/places/places_sidebar.h"
#include "filemanager/search/search_bar_controller.h"
#include "filemanager/views/view_preferences_controller.h"
#include "filemanager/window/files_window_chrome.h"
#include "filemanager/window/window_move_area.h"
#include "filemanager/workspace/browser_tab.h"
#include "filemanager/workspace/tab_presentation.h"
#include "render/scene/input_area.h"
#include "render/scene/input_dispatcher.h"
#include "ui/controls/action_reveal.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/glyph.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <stdexcept>

namespace filemanager {
  namespace {
    using filemanager::chrome::kResizeDividerHoverOpacity;
    constexpr float kToolbarHeight = filemanager::chrome::kToolbarHeight;
    constexpr float kToolbarGlyphSize = Style::fontSizeBody * 1.25F;
    constexpr float kFileToolbarButtonSize = 24.0F;
    // Grid, List and Column sizes matched against the visible Column glyph.
    constexpr std::array kFileViewGlyphSizes{19.5F, 21.0F, kToolbarGlyphSize};
    std::unique_ptr<Button>
    makeToolbarButton(std::string_view text, std::function<void()> action, Button** out = nullptr) {
      auto button = filemanager::chrome::makeGhostToolbarButton(text, std::move(action), out);
      button->useForegroundHover();
      return button;
    }

    std::unique_ptr<Button>
    makeNavigationGlyphButton(std::string_view glyph, std::function<void()> action, Button** out) {
      auto button = makeToolbarButton("", std::move(action), out);
      button->setGlyph(glyph);
      button->setGlyphSize(kToolbarGlyphSize);
      button->glyph()->setHitTestVisible(false);
      return button;
    }

    bool isNodeDescendantOf(const Node* node, const Node* ancestor) noexcept {
      if (ancestor == nullptr) {
        return false;
      }
      for (const Node* current = node; current != nullptr; current = current->parent()) {
        if (current == ancestor) {
          return true;
        }
      }
      return false;
    }

    constexpr float kSidebarDividerWidth = filemanager::chrome::kSidebarDividerWidth;
    constexpr float kSidebarMinWidth = 150.0F;
    constexpr float kSidebarMaxWidth = 360.0F;
  } // namespace

  bool MainWindowController::sidebarFocused() const {
    return isNodeDescendantOf(m_dispatcher.focusedArea(), m_sidebar);
  }

  std::optional<MainWindowController::HistoryButton>
  MainWindowController::historyButtonAt(float x, float y) const {
    for (Button* button : {m_backButton, m_forwardButton}) {
      if (!button)
        continue;
      float bx = 0, by = 0;
      Node::absolutePosition(button, bx, by);
      if (!pointerOutsideRect(x, y, bx, by, button->width(), button->height()))
        return button == m_forwardButton ? HistoryButton::Forward : HistoryButton::Back;
    }
    return std::nullopt;
  }

  std::unique_ptr<Flex> MainWindowController::buildToolbar(
      NavigationController& nav,
      ViewPreferencesController& views,
      FileMenuController& menus,
      SearchBarController& search,
      bool split,
      std::function<void()> toggleSearch
  ) {
    constexpr float locationGap = Style::spaceSm;
    auto navigation = std::make_unique<Flex>();
    navigation->setAlign(FlexAlign::Center);
    navigation->setGap(locationGap);
    auto navigationButtons = std::make_unique<Flex>();
    navigationButtons->setAlign(FlexAlign::Center);
    navigationButtons->setGap(12.0F);
    navigationButtons->addChild(
        makeNavigationGlyphButton("arrow-left", [&nav] { nav.navigateBack(); }, &m_backButton)
    );
    navigationButtons->addChild(makeNavigationGlyphButton(
        "arrow-right",
        [&nav] { nav.navigateForward(); },
        &m_forwardButton
    ));
    navigationButtons->addChild(
        makeNavigationGlyphButton("arrow-up", [&nav] { nav.navigateUp(); }, &m_upButton)
    );
    navigation->addChild(std::move(navigationButtons));

    navigation->addChild(nav.buildAddressBar());
    auto refreshButton = makeToolbarButton(
        "↻",
        [&menus] { menus.activateEntry({.id = filemanager::menu_id::kRefresh}); },
        &m_refreshButton
    );
    filemanager::chrome::sizeSquareToolbarButton(*refreshButton, kFileToolbarButtonSize);
    // Refresh uses a text symbol. Give it the full label width to avoid ellipsising it.
    refreshButton->setPadding(0.0F);
    refreshButton->label()->setFontSize(21.0F);
    refreshButton->label()->setBaselineMode(LabelBaselineMode::InkCentered);
    navigation->addChild(std::move(refreshButton));

    constexpr float fileControlGap = 2.0F;
    constexpr float dividerInset = Style::spaceSm - fileControlGap;
    auto fileControls = std::make_unique<Flex>();
    fileControls->setAlign(FlexAlign::Center);
    fileControls->setGap(fileControlGap);
    // The reveal has no preceding gap, so the first divider supplies all of its leading clearance.
    const auto addDivider = [&](float leadingInset) {
      auto dividerContainer = std::make_unique<Flex>();
      dividerContainer->setAlign(FlexAlign::Center);
      dividerContainer->setPadding(0.0F, dividerInset, 0.0F, leadingInset);
      dividerContainer->setHitTestVisible(false);
      dividerContainer->addChild(
          filemanager::makeColumnMarker(colorSpecFromRole(ColorRole::OutlineVariant))
      );
      fileControls->addChild(std::move(dividerContainer));
    };
    addDivider(Style::spaceSm);
    auto viewSelector = filemanager::chrome::buildSegmentedViewSelector(
        m_viewButtons,
        [&views](filemanager::BrowseViewMode mode) { views.setViewMode(mode); },
        {.glyphSizes = kFileViewGlyphSizes,
         .buttonSize = kFileToolbarButtonSize,
         .listGlyph = "list",
         .listFirst = true,
         .showTrailingDivider = false}
    );
    viewSelector->setGap(fileControlGap);
    viewSelector->setPadding(0.0F);
    fileControls->addChild(std::move(viewSelector));
    addDivider(dividerInset);
    Button* searchBtn = nullptr;
    auto searchButton = makeToolbarButton("", std::move(toggleSearch), &searchBtn);
    searchButton->setSelectedForeground(filemanager::kFilledPrimarySelectionText);
    searchButton->setGlyph("search");
    searchButton->setGlyphSize(kToolbarGlyphSize);
    filemanager::chrome::sizeSquareToolbarButton(*searchButton, kFileToolbarButtonSize);
    searchButton->setTooltip("Search (Ctrl+F)");
    search.setSearchButton(searchBtn);
    fileControls->addChild(std::move(searchButton));
    auto splitButton = makeToolbarButton(
        "",
        [this, &menus] {
          if (m_splitButton == nullptr)
            return;
          float sx = 0.0F;
          float sy = 0.0F;
          Node::absolutePosition(m_splitButton, sx, sy);
          menus.openColumnHeaderMenu(
              menus.splitViewMenuEntries(),
              sx,
              sy + m_splitButton->height() + 4.0F,
              false
          );
        },
        &m_splitButton
    );
    splitButton->setGlyph("layout-columns");
    splitButton->setGlyphSize(19.5F);
    filemanager::chrome::sizeSquareToolbarButton(*splitButton, kFileToolbarButtonSize);
    splitButton->setTooltip("Split View");
    splitButton->setSelectedForeground(filemanager::kFilledPrimarySelectionText);
    splitButton->setSelected(split);
    fileControls->addChild(std::move(splitButton));
    auto fileControlsReveal = std::make_unique<ActionReveal>(
        std::move(fileControls),
        !m_callbacks.activeTab().session.browsingNetwork()
    );
    m_fileControlsReveal = fileControlsReveal.get();
    navigation->setChildGapExcluded(navigation->addChild(std::move(fileControlsReveal)), true);
    return navigation;
  }

  void MainWindowController::syncToolbar(bool canGoUp, bool split) {
    const auto& session = m_callbacks.activeTab().session;
    if (m_fileControlsReveal != nullptr) {
      const bool showFileControls = !session.browsingNetwork();
      m_fileControlsReveal->setRevealed(showFileControls);
      if (!showFileControls
          && isNodeDescendantOf(m_dispatcher.focusedArea(), m_fileControlsReveal)) {
        m_dispatcher.setFocus(m_refreshButton->inputArea());
      }
    }
    if (m_backButton != nullptr)
      m_backButton->setEnabled(!session.backHistory().empty());
    if (m_forwardButton != nullptr)
      m_forwardButton->setEnabled(!session.forwardHistory().empty());
    if (m_upButton != nullptr)
      m_upButton->setEnabled(canGoUp);
    if (m_splitButton != nullptr)
      m_splitButton->setSelected(split);
  }

  void MainWindowController::sizeNavigationButtons(Renderer& renderer) {
    // Keep the navigation buttons as wide as their original text-based controls.
    constexpr float padding = filemanager::chrome::kToolbarButtonPadding;
    for (const auto& [button, symbol] :
         {std::pair{m_backButton, "‹"},
          std::pair{m_forwardButton, "›"},
          std::pair{m_upButton, "↑"}}) {
      const float width =
          std::ceil(renderer.measureText(symbol, Style::fontSizeBody).width) + 2.0F * padding;
      button->setSize(width, kToolbarHeight);
    }
  }

  void MainWindowController::centerRefreshLabel(Renderer& renderer) {
    // The text advance can be asymmetric around the Refresh symbol's ink.
    auto& refreshLabel = *m_refreshButton->label();
    const auto ink =
        renderer.measureText(refreshLabel.text(), refreshLabel.fontSize(), refreshLabel.font());
    const float inkCenter =
        refreshLabel.x() + refreshLabel.textOriginX() + (ink.inkLeft + ink.inkRight) * 0.5F;
    refreshLabel.setTranslate(m_refreshButton->width() * 0.5F - inkCenter, 0.0F);
  }

  void MainWindowController::initialize(
      std::function<bool()> closeRequest,
      std::function<void()> closed,
      std::function<void(bool, bool)> prepareFrame
  ) {
    m_surface = std::make_unique<ToplevelSurface>(m_wayland);
    m_surface->setRenderContext(&m_renderContext);
    m_surface->setAnimationManager(&m_menuAnimations);
    m_surface->setCloseRequestCallback(std::move(closeRequest));
    m_surface->setHazeProfile("files-main");
    m_surface->setClosedCallback(std::move(closed));
    m_surface->setConfigureCallback([this](std::uint32_t, std::uint32_t) {
      m_surface->requestLayout();
    });
    m_surface->setPrepareFrameCallback(std::move(prepareFrame));
    m_windowTitle = filemanager::windowTitleForPath(
        m_callbacks.activeTab().session.path(),
        g_get_home_dir(),
        m_callbacks.activeTab().hasActiveAdminSession()
    );
    const auto geometry =
        (m_settings.rememberWindowGeometry() ? m_runtimeState.loadMainWindowGeometry()
                                             : std::nullopt)
            .value_or(filemanager::WindowGeometryState{});
    m_desktopDecorationPolicy =
        filemanager::detectDesktopDecorationPolicy(filemanager::currentDesktopEnvironmentInfo());
    const auto initialDecorations = filemanager::resolveWindowDecorations(
        m_settings.windowDecorationsMode(),
        m_desktopDecorationPolicy,
        ToplevelDecorationMode::Unknown
    );
    ToplevelSurfaceConfig config{
        .width = geometry.width,
        .height = geometry.height,
        .minWidth = 560,
        .minHeight = 380,
        .maxWidth = 0,
        .maxHeight = 0,
        .title = m_windowTitle,
        .appId = "dev.nythera.FileManager",
        .maximized = geometry.maximized,
        .enableDecorationNegotiation = true,
        .decorationPreference = initialDecorations.requestedPreference,
    };
    m_surface->setDecorationModeCallback([this](ToplevelDecorationMode) {
      syncWindowDecorations(false);
    });
    wl_output* output = m_wayland.outputs().empty() ? nullptr : m_wayland.outputs().front().output;
    if (!m_surface->initialize(output, config))
      throw std::runtime_error("could not create xdg_toplevel");
  }

  void MainWindowController::detachUi() {
    m_splitButton = m_backButton = m_forwardButton = m_upButton = m_refreshButton = nullptr;
    m_fileControlsReveal = nullptr;
    m_viewButtons.fill(nullptr);
    m_decorationStrip = nullptr;
    m_decorationMoveArea = nullptr;
    m_minimizeButton = nullptr;
    m_maximizeButton = nullptr;
    m_closeButton = nullptr;
    m_appBar = nullptr;
    m_windowMoveArea = nullptr;
    m_windowResizeAreas.fill(nullptr);
    m_appBrandContainer = nullptr;
    m_adminHeaderContainer = nullptr;
    m_adminHeaderSeparator = nullptr;
    m_adminHeaderShield = nullptr;
    m_adminHeaderLabel = nullptr;
    m_adminFinishButton = nullptr;
    m_appBrandNythera = m_appBrandFiles = nullptr;
    m_sidebar = m_sidebarDivider = nullptr;
    cancelSidebarResize();
  }

  void MainWindowController::buildSidebar(Flex& contentRow, PlacesSidebarController& places) {
    auto sidebar = std::make_unique<Flex>();
    filemanager::chrome::styleSidebar(*sidebar);
    m_sidebarWidth =
        m_runtimeState.loadSidebarWidth(m_sidebarWidth, kSidebarMinWidth, kSidebarMaxWidth);
    sidebar->setMinWidth(m_sidebarWidth);
    sidebar->setMaxWidth(m_sidebarWidth);
    auto placesScroll = std::make_unique<ScrollView>();
    placesScroll->setFlexGrow(1.0F);
    placesScroll->setScrollbarVisible(true);
    auto* placesScrollPtr = placesScroll.get();
    auto* placesContent = placesScroll->content();
    placesContent->setAlign(FlexAlign::Stretch);
    sidebar->addChild(std::move(placesScroll));
    places.attachUi(placesScrollPtr, placesContent);
    places.rebuild();
    m_sidebar = static_cast<Flex*>(contentRow.addChild(std::move(sidebar)));

    auto divider = std::make_unique<Flex>();
    divider->setMinWidth(kSidebarDividerWidth);
    divider->setMaxWidth(kSidebarDividerWidth);
    divider->setFill(clearColorSpec());
    divider->setHitTestVisible(true);
    m_sidebarDivider = static_cast<Flex*>(contentRow.addChild(std::move(divider)));
  }

  float MainWindowController::layoutSidebar(PlacesSidebarController& places, bool showSidebar) {
    const float maxSidebar = std::min(
        kSidebarMaxWidth,
        std::max(kSidebarMinWidth, static_cast<float>(m_surface->width()) - 300.0F)
    );
    const float effectiveSidebar = std::clamp(m_sidebarWidth, kSidebarMinWidth, maxSidebar);
    if (m_sidebar) {
      m_sidebar->setMinWidth(effectiveSidebar);
      m_sidebar->setMaxWidth(effectiveSidebar);
    }
    places.updateCapacityBarWidths(effectiveSidebar);
    m_sidebar->setVisible(showSidebar);
    m_sidebar->setParticipatesInLayout(showSidebar);
    m_sidebarDivider->setVisible(showSidebar);
    m_sidebarDivider->setParticipatesInLayout(showSidebar);
    return effectiveSidebar;
  }

  bool MainWindowController::handleSidebarDivider(
      const PointerEvent& event,
      float x,
      float y,
      std::uint32_t pointerSerial,
      PlacesSidebarController& places
  ) {
    if (m_sidebarDivider != nullptr && m_sidebar != nullptr && m_sidebarDivider->visible()) {
      float dividerX = 0, dividerY = 0;
      Node::absolutePosition(m_sidebarDivider, dividerX, dividerY);
      const bool overDivider = x >= dividerX - 2.0F
          && x <= dividerX + m_sidebarDivider->width() + 2.0F
          && y >= dividerY
          && y <= dividerY + m_sidebarDivider->height();
      const bool feedback = overDivider || m_resizingSidebar;
      if (overDivider
          && !m_resizingSidebar
          && (event.type == PointerEvent::Type::Motion
              || event.type == PointerEvent::Type::Enter)) {
        m_dispatcher.pointerLeave();
        m_sidebarDivider->setFill(
            colorSpecFromRole(ColorRole::Primary, kResizeDividerHoverOpacity)
        );
        if (pointerSerial)
          m_wayland.setCursorShape(pointerSerial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE);
        m_surface->requestRedraw();
        return true;
      }
      m_sidebarDivider->setFill(
          feedback ? colorSpecFromRole(
                         ColorRole::Primary,
                         m_resizingSidebar ? 1.0F : kResizeDividerHoverOpacity
                     )
                   : clearColorSpec()
      );
      if (m_resizingSidebar || overDivider) {
        m_sidebarDivider->setFill(colorSpecFromRole(
            ColorRole::Primary,
            m_resizingSidebar ? 1.0F : kResizeDividerHoverOpacity
        ));
        if (pointerSerial)
          m_wayland.setCursorShape(pointerSerial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE);
      }
      if (event.type == PointerEvent::Type::Button
          && event.button == BTN_LEFT
          && event.pressed
          && overDivider) {
        m_dispatcher.cancelPointerCapture();
        m_resizingSidebar = true;
        m_sidebarDragOffset = x;
        m_sidebarDragWidth = m_sidebar->width();
        return true;
      }
      if (m_resizingSidebar && event.type == PointerEvent::Type::Motion) {
        const float maxWidth = std::min(
            kSidebarMaxWidth,
            std::max(kSidebarMinWidth, static_cast<float>(m_surface->width()) - 300)
        );
        // Both coordinates are surface-local logical pixels. Apply one delta from
        // the press, independent of layout origin, render scale and intermediate clamps.
        m_sidebarWidth =
            std::clamp(m_sidebarDragWidth + x - m_sidebarDragOffset, kSidebarMinWidth, maxWidth);
        m_sidebar->setMinWidth(m_sidebarWidth);
        m_sidebar->setMaxWidth(m_sidebarWidth);
        places.updateCapacityBarWidths(m_sidebarWidth);
        m_surface->requestLayout();
        return true;
      }
      if (m_resizingSidebar
          && event.type == PointerEvent::Type::Button
          && event.button == BTN_LEFT
          && !event.pressed) {
        m_resizingSidebar = false;
        (void)m_runtimeState.saveSidebarWidth(m_sidebarWidth);
        m_dispatcher.cancelPointerCapture();
        return true;
      }
    }
    return false;
  }

  void MainWindowController::updateWindowTitle() {
    m_windowTitle = filemanager::windowTitleForPath(
        m_callbacks.activeTab().session.path(),
        g_get_home_dir(),
        m_callbacks.activeTab().hasActiveAdminSession()
    );
    if (m_surface)
      m_surface->setTitle(m_windowTitle);
  }

  std::unique_ptr<Flex> MainWindowController::buildHeaderAppBar() {
    auto appBar = std::make_unique<Flex>();
    m_appBar = appBar.get();
    filemanager::chrome::styleAppBar(*appBar);

    // The controls are added above this area so they keep their own pointer gestures.
    auto moveArea = filemanager::makeWindowMoveArea(m_dispatcher, m_surface, m_wayland);
    m_windowMoveArea = static_cast<InputArea*>(appBar->addChild(std::move(moveArea)));

    auto appName = filemanager::chrome::buildBrandMark(&m_appBrandNythera, &m_appBrandFiles);
    m_appBrandContainer = appName.get();
    appBar->addChild(std::move(appName));

    auto adminHeader = std::make_unique<Flex>();
    m_adminHeaderContainer = adminHeader.get();
    adminHeader->setAlign(FlexAlign::Center);
    adminHeader->setGap(Style::spaceSm);

    auto separator = std::make_unique<Box>();
    m_adminHeaderSeparator = separator.get();
    separator->setFrameSize(1.0F, 18.0F);
    separator->setFill(colorSpecFromRole(filemanager::kAdminWarningColorRole));
    adminHeader->addChild(std::move(separator));

    auto shield = std::make_unique<Glyph>();
    m_adminHeaderShield = shield.get();
    shield->setGlyph("shield");
    shield->setGlyphSize(15.0F);
    shield->setColor(colorSpecFromRole(filemanager::kAdminWarningColorRole));
    adminHeader->addChild(std::move(shield));

    auto adminLabel = std::make_unique<Label>();
    m_adminHeaderLabel = adminLabel.get();
    adminLabel->setText("Administrator Mode");
    adminLabel->setFontSize(Style::fontSizeBody);
    adminLabel->setFontWeight(FontWeight::SemiBold);
    adminLabel->setColor(colorSpecFromRole(filemanager::kAdminWarningColorRole));
    adminLabel->setMaxLines(1);
    adminHeader->addChild(std::move(adminLabel));

    auto finishButton = std::make_unique<Button>();
    m_adminFinishButton = finishButton.get();
    finishButton->setText("Finish");
    finishButton->setVariant(ButtonVariant::Outline);
    finishButton->setControlHeight(24.0F);
    finishButton->setPadding(3.0F, 8.0F);
    finishButton->setRadius(Style::scaledRadiusSm(1.0F));
    finishButton->setFocusHighlightEnabled(false);
    finishButton->setTooltip("Exit Administrator Mode for this tab");
    finishButton->setOnClick([this] { m_callbacks.finishAdministrator(); });
    adminHeader->addChild(std::move(finishButton));

    appBar->addChild(std::move(adminHeader));

    auto appSpacer = std::make_unique<Flex>();
    appSpacer->setFlexGrow(1.0F);
    appSpacer->setHitTestVisible(false);
    appBar->addChild(std::move(appSpacer));
    m_callbacks.attachMenuBar(*appBar, kToolbarHeight);

    updateAdminHeaderUi();
    return appBar;
  }

  void MainWindowController::addWindowResizeAreas(Flex& root) {
    filemanager::chrome::addWindowResizeAreas(
        root,
        m_windowResizeAreas,
        m_dispatcher,
        [this] { return m_surface ? m_surface->xdgToplevel() : nullptr; },
        m_wayland
    );
  }

  std::unique_ptr<Flex> MainWindowController::buildWindowDecorationStrip() {
    auto strip = std::make_unique<Flex>();
    m_decorationStrip = strip.get();
    strip->setAlign(FlexAlign::Center);
    strip->setGap(2.0F);
    strip->setMinHeight(26.0F);
    strip->setPadding(0.0F, 2.0F);

    auto moveArea = filemanager::makeWindowMoveArea(m_dispatcher, m_surface, m_wayland);
    m_decorationMoveArea = static_cast<InputArea*>(strip->addChild(std::move(moveArea)));

    auto spacer = std::make_unique<Flex>();
    spacer->setFlexGrow(1.0F);
    spacer->setHitTestVisible(false);
    strip->addChild(std::move(spacer));

    auto makeWindowControlButton = [](std::string_view glyph,
                                      std::string_view tooltip,
                                      std::function<void()> action,
                                      Button** out) {
      auto button = std::make_unique<Button>();
      button->setGlyph(glyph);
      button->setGlyphSize(14.0F);
      button->setVariant(ButtonVariant::Ghost);
      button->useForegroundHover();
      button->setControlHeight(24.0F);
      button->setMinWidth(24.0F);
      button->setMaxWidth(24.0F);
      button->setPadding(2.0F);
      button->setRadius(Style::scaledRadiusSm(1.0F));
      button->setFocusHighlightEnabled(false);
      button->setTooltip(tooltip);
      button->setOnClick(std::move(action));
      if (out != nullptr)
        *out = button.get();
      return button;
    };

    strip->addChild(makeWindowControlButton(
        "minus",
        "Minimise",
        [this] { minimizeMainWindow(); },
        &m_minimizeButton
    ));
    strip->addChild(makeWindowControlButton(
        "square",
        "Maximise",
        [this] { toggleMaximizeMainWindow(); },
        &m_maximizeButton
    ));
    strip->addChild(makeWindowControlButton(
        "x",
        "Close",
        [this] { closeMainWindowFromDecoration(); },
        &m_closeButton
    ));
    return strip;
  }

  void MainWindowController::syncWindowDecorations(bool sendPreference) {
    const auto negotiatedMode =
        m_surface ? m_surface->decorationMode() : ToplevelDecorationMode::Unknown;
    const auto resolved = filemanager::resolveWindowDecorations(
        m_settings.windowDecorationsMode(),
        m_desktopDecorationPolicy,
        negotiatedMode
    );
    if (sendPreference && m_surface)
      m_surface->setDecorationPreference(resolved.requestedPreference);

    const bool showStrip = resolved.showClientDecorationStrip;
    bool changedLayout = false;
    if (m_decorationStrip != nullptr) {
      changedLayout = m_decorationStrip->visible() != showStrip;
      m_decorationStrip->setVisible(showStrip);
      m_decorationStrip->setParticipatesInLayout(showStrip);
    }
    if (m_maximizeButton != nullptr) {
      const bool maximized = m_surface && m_surface->isMaximized();
      m_maximizeButton->setGlyph(maximized ? "copy" : "square");
      m_maximizeButton->setTooltip(maximized ? "Restore" : "Maximise");
    }
    if (m_surface && (changedLayout || sendPreference))
      m_surface->requestLayout();
  }

  void MainWindowController::minimizeMainWindow() {
    if (m_surface)
      m_surface->setMinimized();
  }

  void MainWindowController::toggleMaximizeMainWindow() {
    if (m_surface)
      m_surface->setMaximized(!m_surface->isMaximized());
  }

  void MainWindowController::closeMainWindowFromDecoration() {
    if (m_surface && m_callbacks.windowOpen())
      ToplevelSurface::handleToplevelClose(m_surface.get(), nullptr);
  }

  void MainWindowController::layoutWindowDragAreas(Renderer& renderer, float width, float height) {
    if (m_decorationMoveArea != nullptr
        && m_decorationStrip != nullptr
        && m_decorationStrip->visible()) {
      m_decorationMoveArea->setSize(m_decorationStrip->width(), m_decorationStrip->height());
      m_decorationMoveArea->layout(renderer);
    }
    m_windowMoveArea->setSize(m_appBar->width(), m_appBar->height());
    m_windowMoveArea->layout(renderer);
    filemanager::chrome::layoutWindowResizeAreas(renderer, m_windowResizeAreas, width, height);
  }

  void MainWindowController::updateAdminHeaderUi(int headerWidth) {
    if (headerWidth > 0)
      m_lastHeaderWidth = headerWidth;
    const bool adminActive = m_callbacks.activeTab().hasActiveAdminSession();
    // At narrow header widths, prioritise the administrator status and Finish control over
    // branding.
    const bool compactNarrowAdmin = adminActive && m_lastHeaderWidth < 760;

    const auto branding = m_settings.brandingMode();
    const bool showBrand = !compactNarrowAdmin && branding != filemanager::BrandingMode::Off;
    const bool showWordmark = showBrand && branding == filemanager::BrandingMode::Full;
    if (m_appBrandContainer) {
      m_appBrandContainer->setVisible(showBrand);
      m_appBrandContainer->setParticipatesInLayout(showBrand);
      m_appBrandNythera->setText(showWordmark ? "NYTHERA" : "N");
      m_appBrandFiles->setVisible(showWordmark);
      m_appBrandFiles->setParticipatesInLayout(showWordmark);
    }
    if (m_adminHeaderContainer != nullptr) {
      m_adminHeaderContainer->setVisible(adminActive);
      m_adminHeaderContainer->setParticipatesInLayout(adminActive);
    }
    if (m_adminHeaderSeparator != nullptr) {
      m_adminHeaderSeparator->setVisible(adminActive && showBrand);
      m_adminHeaderSeparator->setParticipatesInLayout(adminActive && showBrand);
      m_adminHeaderSeparator->setFill(colorSpecFromRole(filemanager::kAdminWarningColorRole));
    }
    if (m_adminHeaderShield != nullptr)
      m_adminHeaderShield->setColor(colorSpecFromRole(filemanager::kAdminWarningColorRole));
    if (m_adminHeaderLabel != nullptr)
      m_adminHeaderLabel->setColor(colorSpecFromRole(filemanager::kAdminWarningColorRole));
    if (m_adminFinishButton != nullptr) {
      auto btnPalette = Button::defaultPalette(ButtonVariant::Outline);
      btnPalette.normal = Button::ButtonStateColors{
          .bg = colorSpecFromRole(ColorRole::ErrorContainer),
          .border = colorSpecFromRole(filemanager::kAdminWarningColorRole),
          .label = colorSpecFromRole(filemanager::kAdminWarningColorRole),
      };
      btnPalette.hover = Button::ButtonStateColors{
          .bg = colorSpecFromRole(filemanager::kAdminWarningColorRole),
          .border = colorSpecFromRole(filemanager::kAdminWarningColorRole),
          .label = colorSpecFromRole(ColorRole::OnError),
      };
      btnPalette.pressed = Button::ButtonStateColors{
          .bg = colorSpecFromRole(filemanager::kAdminWarningColorRole),
          .border = colorSpecFromRole(filemanager::kAdminWarningColorRole),
          .label = colorSpecFromRole(ColorRole::OnError),
      };
      m_adminFinishButton->setCustomPalette(btnPalette);
    }
  }

} // namespace filemanager

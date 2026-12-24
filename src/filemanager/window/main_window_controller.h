#pragma once

#include "filemanager/window/window_decorations.h"
#include "ui/controls/branded_application_bar.h"
#include "ui/views/pane_divider.h"
#include "ui/window/window_decoration_strip.h"
#include "wayland/toplevel_surface.h"

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
class FileManagerTestAccess;
class WaylandConnection;
class RenderContext;
class AnimationManager;
class InputDispatcher;
class Flex;
class Button;
class InputArea;
class ActionReveal;
class Box;
class Glyph;
class Label;
class Renderer;
struct PointerEvent;

namespace filemanager {
  class BrowserTab;
  class NavigationController;
  class ViewPreferencesController;
  class FileMenuController;
  class SearchBarController;
  class FileManagerSettings;
  class FilesRuntimeState;
  class PlacesSidebarController;
  class MainWindowController {
  public:
    struct Callbacks {
      std::function<BrowserTab&()> activeTab;
      std::function<bool()> windowOpen;
      std::function<void()> finishAdministrator;
      std::function<void(Flex&, float)> attachMenuBar;
    };
    MainWindowController(
        WaylandConnection& wayland,
        RenderContext& renderContext,
        AnimationManager& animations,
        InputDispatcher& dispatcher,
        FileManagerSettings& settings,
        FilesRuntimeState& runtimeState,
        Callbacks callbacks
    )
        : m_wayland(wayland),
          m_renderContext(renderContext),
          m_menuAnimations(animations),
          m_dispatcher(dispatcher),
          m_settings(settings),
          m_runtimeState(runtimeState),
          m_callbacks(std::move(callbacks)) {}
    void initialize(
        std::function<bool()> closeRequest,
        std::function<void()> closed,
        std::function<void(bool, bool)> prepareFrame
    );
    [[nodiscard]] ToplevelSurface* surface() const { return m_surface.get(); }
    void destroySurface() { m_surface.reset(); }
    void detachUi();
    int headerWidth() const { return m_lastHeaderWidth; }
    float sidebarWidth() const { return m_sidebarWidth; }
    enum class HistoryButton { Back, Forward };
    [[nodiscard]] std::optional<HistoryButton> historyButtonAt(float x, float y) const;
    [[nodiscard]] bool sidebarFocused() const;
    [[nodiscard]] std::array<Button*, 3>& viewButtons() { return m_viewButtons; }
    void syncToolbar(bool canGoUp, bool split);
    void sizeNavigationButtons(Renderer& renderer);
    void centerRefreshLabel(Renderer& renderer);
    [[nodiscard]] std::unique_ptr<Flex> buildToolbar(
        NavigationController& nav,
        ViewPreferencesController& views,
        FileMenuController& menus,
        SearchBarController& search,
        bool split,
        std::function<void()> toggleSearch
    );
    void buildSidebar(Flex& contentRow, PlacesSidebarController& places);
    float layoutSidebar(PlacesSidebarController& places, bool showSidebar);
    bool handleSidebarDivider(
        const PointerEvent& event,
        float x,
        float y,
        std::uint32_t pointerSerial,
        PlacesSidebarController& places
    );
    [[nodiscard]] Flex* sidebar() const { return m_sidebar; }
    [[nodiscard]] bool resizingSidebar() const {
      return m_sidebarDivider && m_sidebarDivider->resizing();
    }
    void cancelSidebarResize() {
      if (m_sidebarDivider)
        m_sidebarDivider->cancel();
    }
    void updateWindowTitle();
    [[nodiscard]] std::unique_ptr<Flex> buildHeaderAppBar();
    [[nodiscard]] std::unique_ptr<Flex> buildWindowDecorationStrip();
    void syncWindowDecorations(bool sendPreference);
    void addWindowResizeAreas(Flex& root);
    void layoutWindowDragAreas(Renderer& renderer, float width, float height);
    void updateAdminHeaderUi(int headerWidth = 0);

  private:
    friend class ::FileManagerTestAccess;
    void minimizeMainWindow();
    void toggleMaximizeMainWindow();
    void closeMainWindowFromDecoration();

    WaylandConnection& m_wayland;
    RenderContext& m_renderContext;
    AnimationManager& m_menuAnimations;
    InputDispatcher& m_dispatcher;
    FileManagerSettings& m_settings;
    FilesRuntimeState& m_runtimeState;
    Callbacks m_callbacks;
    std::unique_ptr<ToplevelSurface> m_surface;
    filemanager::DesktopDecorationPolicy m_desktopDecorationPolicy =
        filemanager::DesktopDecorationPolicy::Frameless;
    ui::WindowDecorationStrip* m_decorationStrip = nullptr;
    InputArea* m_decorationMoveArea = nullptr;
    Button* m_minimizeButton = nullptr;
    Button* m_maximizeButton = nullptr;
    Button* m_closeButton = nullptr;
    ui::BrandedApplicationBar* m_appBar = nullptr;
    InputArea* m_windowMoveArea = nullptr;
    std::array<InputArea*, 8> m_windowResizeAreas{};
    Flex* m_adminHeaderContainer = nullptr;
    Box* m_adminHeaderSeparator = nullptr;
    Glyph* m_adminHeaderShield = nullptr;
    Label* m_adminHeaderLabel = nullptr;
    Button* m_adminFinishButton = nullptr;
    Button* m_backButton = nullptr;
    Button* m_forwardButton = nullptr;
    Button* m_upButton = nullptr;
    Button* m_refreshButton = nullptr;
    ActionReveal* m_fileControlsReveal = nullptr;
    Button* m_splitButton = nullptr;
    std::array<Button*, 3> m_viewButtons{};
    int m_lastHeaderWidth = 1120;
    Flex* m_sidebar = nullptr;
    std::unique_ptr<ui::PaneDivider> m_sidebarDivider;
    PlacesSidebarController* m_places = nullptr;
    std::uint32_t m_sidebarPointerSerial = 0;
    float m_sidebarWidth = 220.0F;
    std::string m_windowTitle = "Nythera Files";
  };
} // namespace filemanager

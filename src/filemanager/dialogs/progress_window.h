#pragma once

#include "ui/window/detached_window.h"
#include "wayland/wayland_seat.h"

#include <functional>
#include <memory>

class Button;
class FileOperationManager;
class Flex;
class Label;
class Node;
class RenderContext;
class ToplevelSurface;
class WaylandConnection;

namespace filemanager {
  class FileManagerSettings;

  class ProgressWindow {
  public:
    ProgressWindow(
        WaylandConnection& wayland,
        RenderContext& renderContext,
        const FileManagerSettings& settings,
        FileOperationManager& operations,
        std::function<void(ToplevelSurface*)> onRequestQuit
    );
    ~ProgressWindow();

    void sync(ToplevelSurface* parent, bool backgroundConflictPending);
    void close();
    void handlePointer(const PointerEvent& event);
    void handleKeyboard(const KeyboardEvent& event);

    [[nodiscard]] bool isOpen() const noexcept { return m_window.isOpen(); }
    [[nodiscard]] ToplevelSurface* surface() const noexcept { return m_window.surface(); }
    [[nodiscard]] wl_surface* wlSurface() const noexcept {
      return m_window.surface() ? m_window.surface()->wlSurface() : nullptr;
    }
    [[nodiscard]] bool ownsSurface(wl_surface* surface) const noexcept {
      return m_window.ownsSurface(surface);
    }

  private:
    void buildContent();

    WaylandConnection& m_wayland;
    const FileManagerSettings& m_settings;
    FileOperationManager& m_operations;
    std::function<void(ToplevelSurface*)> m_onRequestQuit;
    ui::DetachedWindow m_window;
    std::unique_ptr<Flex> m_root;
    Node* m_heading = nullptr;
    Label* m_label = nullptr;
    Button* m_cancelButton = nullptr;
    bool m_backgroundConflictPending = false;
    ToplevelSurface* m_lastParent = nullptr;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
  };

} // namespace filemanager

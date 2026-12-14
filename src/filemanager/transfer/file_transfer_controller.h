#pragma once

#include "core/timer_manager.h"
#include "filemanager/directory/path_resolution_cache.h"
#include "filemanager/operations/file_operation_manager.h"
#include "filemanager/places/places_sidebar.h"
#include "filemanager/transfer/drag_preview_renderer.h"
#include "filemanager/transfer/file_clipboard_controller.h"
#include "filemanager/workspace/browser_tab.h"
#include "filemanager/workspace/pane_hit.h"
#include "filemanager/workspace/tab_manager.h"
#include "render/render_context.h"
#include "render/scene/input_dispatcher.h"
#include "wayland/native_data_transfer.h"
#include "wayland/toplevel_surface.h"
#include "wayland/wayland_connection.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <gio/gio.h>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

class Button;
class FileManagerTestAccess;
class Flex;
class Renderer;
class VirtualGridView;

namespace filemanager {

  class FileTransferController {
  public:
    using PasteRequest = filemanager::PasteRequest;
    using PasteSelection = filemanager::PasteSelection;

    struct DropValidation {
      std::vector<std::string> sources;
      std::filesystem::path rawDestination;
      std::optional<std::filesystem::path> target;
      bool copyByDefault = true;
    };

    struct Callbacks {
      std::function<ToplevelSurface*()> mainSurface;
      std::function<Flex*()> sceneRoot;
      std::function<VirtualGridView*()> grid;
      std::function<bool()> isWindowOpen;
      std::function<bool()> isQuitting;
      std::function<bool()> isRenaming;
      std::function<std::uint32_t()> keyboardModifiers;
      std::function<std::uint32_t()> pointerSerial;
      std::function<std::vector<std::string>()> selectedPathsOrdered;
      std::function<std::optional<std::filesystem::path>()> selectedPath;
      std::function<void(std::size_t index, std::uint32_t clickTime)> onClickUnmovedDragItem;
      std::function<void()> onCancelPlaceReorder;
      std::function<void()> onClearLastPointerIndex;
      std::function<void(const PointerEvent&)> onSynthesizeMotion;
      std::function<void()> onUpdateNavigationControls;
      std::function<void(std::string)> onStatus;
      std::function<TabId(float, float)> fileDropTabAt;
      std::function<PaneHit(float, float)> paneAt;
      std::function<VirtualGridView*(TabId)> gridForPane;
    };

    FileTransferController(
        WaylandConnection& wayland,
        RenderContext& renderContext,
        InputDispatcher& dispatcher,
        NativeDataTransfer& transfer,
        FileOperationManager& operations,
        TabManager& tabs,
        PlacesSidebarController& places,
        PathResolutionCache& pathCache,
        FileClipboardController& clipboard,
        Callbacks callbacks
    );
    ~FileTransferController();

    void setupDragHandlers();
    void shutdown();
    void detachUi();

    void onOperationFinished(const FileOperationManager::Operation& operation);
    void onBeforePathChange(BrowserTab& tab);

    [[nodiscard]] std::optional<std::filesystem::path>
    dropDestination(float x, float y, bool incoming = false) const;
    [[nodiscard]] bool dragSourcesAreFolders() const;
    void cancelDropValidation();
    void validateDropAsync(
        TabId tabId,
        std::vector<std::string> sources,
        std::filesystem::path destination,
        std::uint64_t navigation,
        std::uint64_t dragSession,
        std::function<void(DropValidation)> onComplete
    );
    void requestHoverDropValidation(
        const std::vector<std::string>& sources,
        const std::filesystem::path& destination
    );

    std::uint32_t updateProtocolDrag(wl_surface* surface, float x, float y, std::uint32_t actions);
    NativeDataTransfer::DropReceiver receiveProtocolDrop(std::uint32_t action);

    void cancelFileGesture();
    void clearNativeDragPreview();
    void scheduleNativeDragPreview();
    void updateDragPreview(Renderer& renderer, bool nativeIcon = false);
    void clearDragFeedback();

    void beginFileDragPress(std::size_t index, float x, float y, std::uint32_t serial);
    bool handleFileDragPointer(const PointerEvent& event, float x, float y);
    void handlePointerLeaveDuringDrag();
    void handleAxisDuringProtocolDrag(const PointerEvent& event);
    void cancelLocalDragState();
    bool applyDragScroll();
    bool refreshDropTargetAfterScroll();
    void stopDragScroll();

    [[nodiscard]] bool switchingDragTab() const noexcept { return m_switchingDragTab; }
    [[nodiscard]] bool isDraggingFiles() const noexcept { return m_draggingFiles; }
    [[nodiscard]] bool isDragPending() const noexcept { return m_dragPending; }
    [[nodiscard]] bool isProtocolDragInside() const noexcept { return m_protocolDragInside; }
    [[nodiscard]] bool isDragScrollActive() const noexcept { return m_dragScroll.active(); }
    [[nodiscard]] bool hasDragPreview() const noexcept { return m_previewRenderer.hasPreview(); }
    [[nodiscard]] const std::optional<std::size_t>& dropIndex() const noexcept {
      return m_dropIndex;
    }
    [[nodiscard]] TabId dropTargetPaneId() const noexcept { return m_dropTargetPaneId; }
    void clearDropPlace() noexcept { m_dropPlace = nullptr; }

  private:
    friend class ::FileManagerTestAccess;

    [[nodiscard]] bool canDragScroll() const;
    [[nodiscard]] float dragScrollSpeed(bool& inPlaces) const;
    void updateDragScroll();
    void recordDragScrollOffsets();
    void updateLocalDragTarget(float x, float y);
    void updateHoverDropTab();
    void stopHoverDropTab();
    struct ArchiveDragExport;
    NativeDataTransfer::ReadFileUris prepareArchiveDrag(
        archive_backend::Selection selection,
        FileOperationManager::ArchivePassword password
    );
    void cancelArchiveDragPreparation();

    WaylandConnection& m_wayland;
    RenderContext& m_renderContext;
    InputDispatcher& m_dispatcher;
    NativeDataTransfer& m_transfer;
    FileOperationManager& m_operations;
    TabManager& m_tabs;
    PlacesSidebarController& m_places;
    PathResolutionCache& m_pathCache;
    FileClipboardController& m_clipboard;
    Callbacks m_callbacks;

    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
    std::unordered_map<std::uint64_t, NativeDataTransfer::FinishDrop> m_dropFinishes;

    std::optional<std::string> m_pinBefore;
    float m_dragStartX = 0;
    float m_dragStartY = 0;
    bool m_draggingFiles = false;
    bool m_dragPending = false;
    std::uint32_t m_dragPressSerial = 0;
    bool m_protocolDragInside = false;
    std::optional<std::filesystem::path> m_protocolDropDestination;
    std::vector<std::string> m_protocolDropSources;
    std::optional<std::size_t> m_dragIndex;
    std::vector<std::string> m_dragSources;
    TabId m_dragOriginTab = kInvalidTabId;
    archive_backend::Selection m_archiveDrag;
    FileOperationManager::ArchivePassword m_archiveDragPassword;
    std::weak_ptr<ArchiveDragExport> m_archiveDragExport;
    TabId m_hoverDropTab = kInvalidTabId;
    Timer m_hoverDropTabTimer;
    bool m_switchingDragTab = false;
    DragPreviewRenderer m_previewRenderer;
    float m_dragPointerX = 0;
    float m_dragPointerY = 0;
    bool m_dragTargetValid = false;
    Button* m_dropPlace = nullptr;
    std::optional<std::size_t> m_dropIndex;
    TabId m_dropTargetPaneId = kInvalidTabId;

    Timer m_dragScroll;
    float m_dragScrollDelta = 0.0F;
    bool m_dragScrollInPlaces = false;
    bool m_refreshDropAfterLayout = false;
    std::optional<float> m_lastDragGridScrollOffset;
    std::optional<float> m_lastDragPlacesScrollOffset;

    std::optional<DropValidation> m_dropValidation;
    std::optional<std::pair<std::vector<std::string>, std::filesystem::path>>
        m_dropValidationPending;
    GCancellable* m_dropValidationCancellable = nullptr;
    std::uint64_t m_dropValidationGeneration = 0;
    std::uint64_t m_dragSessionGeneration = 0;
    std::function<bool(
        const std::vector<std::string>&,
        const std::filesystem::path&,
        std::function<void(DropValidation)>
    )>
        m_dropValidationHook;
  };

} // namespace filemanager

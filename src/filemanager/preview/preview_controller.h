#pragma once

#include "filemanager/network/network_device_preview.h"
#include "filemanager/preview/file_preview.h"
#include "filemanager/preview/preview_options.h"
#include "filemanager/settings/settings_pages.h"
#include "ui/controls/flex.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "ui/views/pane_divider.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

class Renderer;
class ToplevelSurface;
class RenderContext;
struct PointerEvent;

namespace filemanager {

  class FileManagerSettings;
  class FilesRuntimeState;
  class ModalDialogHost;
  class ProtectedFileManager;
  class TabManager;
  class WorkspaceController;

  class PreviewController {
  public:
    struct Callbacks {
      std::function<ToplevelSurface*()> surface;
      std::function<void()> requestLayout;
      std::function<void()> requestRedraw;
      std::function<void(std::string)> setStatus;
      std::function<bool(std::string_view)> setDependencyHint;
      std::function<void(const std::filesystem::path&)> activatePath;
      std::function<void(const std::filesystem::path&)> openWith;
      std::function<void(const net::discovery::FilesystemDestination&)> openNetworkDestination;
      std::function<void(const net::discovery::DiscoveredDevice&)> browseSmbShares;
      std::function<void()> cancelPointerCapture;
      std::function<void()> pointerLeave;
      std::function<void()> setResizeCursor;
      std::function<void()> clearSearchThumbnails;
      std::function<void(bool clear, std::function<void(std::uintmax_t bytes, bool complete)>)>
          requestMetadataCacheInfo;
    };

    PreviewController(
        FileManagerSettings& settings,
        FilesRuntimeState& runtimeState,
        TabManager& tabs,
        WorkspaceController& workspace,
        ProtectedFileManager& protectedFiles,
        ThumbnailService& thumbnails,
        ModalDialogHost& modalDialog,
        RenderContext& renderContext,
        Callbacks callbacks
    );
    ~PreviewController();

    PreviewController(const PreviewController&) = delete;
    PreviewController& operator=(const PreviewController&) = delete;

    [[nodiscard]] const FileEntry* selectedPreviewEntry() const;
    [[nodiscard]] bool canOpenPreviewed(const FileEntry* entry, bool with) const;
    void openPreviewed(bool with);
    void syncFilePreview(FilePreview& preview, PreviewMode mode, int side);
    void syncSelectionDependencyHint();
    void setPreviewMode(PreviewMode mode);
    void togglePreviewPane();
    [[nodiscard]] bool openQuickLook();
    void attachPreviewPane(Flex& host, float dividerWidth, const ColorSpec& fill);
    void layoutPreviewPane(float available, float dividerSpace);
    void renderPreviewPane(Renderer& renderer);
    [[nodiscard]] bool handlePreviewDivider(const PointerEvent& event, float x, float y);
    void syncPreviewPaneMode();

    [[nodiscard]] bool quickLookOpen() const noexcept { return m_quickLookOpen; }
    [[nodiscard]] bool resizing() const noexcept {
      return m_previewDivider && m_previewDivider->resizing();
    }
    [[nodiscard]] bool paneVisible() const noexcept {
      return m_previewPane && m_previewPane->visible();
    }
    [[nodiscard]] bool dividerVisible() const noexcept {
      return m_previewDivider && m_previewDivider->visible();
    }
    [[nodiscard]] PreviewMode lastVisibleMode() const noexcept { return m_lastVisiblePreviewMode; }
    [[nodiscard]] network::NetworkDevicePreview& networkDevicePreview() noexcept {
      return m_networkDevicePreview;
    }
    void rememberMode(PreviewMode mode) noexcept {
      if (mode != PreviewMode::Hidden)
        m_lastVisiblePreviewMode = mode;
    }
    void cancelResize() noexcept {
      if (m_previewDivider)
        m_previewDivider->cancel();
    }
    void subscribeToThumbnails(std::function<void()> updateProperties);
    void applyThumbnailLimits();
    void setThumbnailPolicy(ThumbnailPolicy policy);
    void inspectThumbnailCache(bool clear);
    void manageCache(FilesCache cache, bool clear, std::function<void(std::string)> onResult);
    void detach();
    void onSurfaceDestroyed();

  private:
    FileManagerSettings& m_settings;
    FilesRuntimeState& m_runtimeState;
    TabManager& m_tabs;
    WorkspaceController& m_workspace;
    ProtectedFileManager& m_protectedFiles;
    ThumbnailService& m_thumbnails;
    ModalDialogHost& m_modalDialog;
    RenderContext& m_renderContext;
    Callbacks m_callbacks;

    FilePreview m_selectionPreview;
    network::NetworkDevicePreview m_networkDevicePreview;
    FilePreview m_quickLook;

    Flex* m_previewPane = nullptr;
    Flex* m_filePreviewRoot = nullptr;
    Flex* m_networkPreviewRoot = nullptr;
    std::unique_ptr<ui::PaneDivider> m_previewDivider;
    Flex* m_quickLookContent = nullptr;
    PreviewMode m_lastVisiblePreviewMode = PreviewMode::Full;
    float m_previewWidth = 320.0F;
    float m_previewWidthLimit = 800.0F;
    bool m_quickLookOpen = false;
    ThumbnailService::Subscription m_thumbnailPendingSub;
  };

} // namespace filemanager

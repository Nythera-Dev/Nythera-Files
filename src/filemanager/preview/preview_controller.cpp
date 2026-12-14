#include "filemanager/preview/preview_controller.h"

#include "core/files/display_text.h"
#include "core/input/key_symbols.h"
#include "filemanager/admin/protected_file_manager.h"
#include "filemanager/archive/file_archive_actions.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/dialogs/modal_dialog_host.h"
#include "filemanager/interaction/file_interaction.h"
#include "filemanager/network/network_discovery_controller.h"
#include "filemanager/preview/thumbnail_provider.h"
#include "filemanager/search/search_content.h"
#include "filemanager/settings/optional_dependencies.h"
#include "filemanager/settings/settings_async.h"
#include "filemanager/window/files_window_chrome.h"
#include "filemanager/workspace/tab_manager.h"
#include "filemanager/workspace/workspace_controller.h"
#include "net/url_open.h"
#include "render/core/renderer.h"
#include "render/render_context.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/style.h"
#include "wayland/toplevel_surface.h"
#include "wayland/wayland_seat.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <linux/input-event-codes.h>

namespace filemanager {

  PreviewController::PreviewController(
      FileManagerSettings& settings,
      FilesRuntimeState& runtimeState,
      TabManager& tabs,
      WorkspaceController& workspace,
      ProtectedFileManager& protectedFiles,
      ThumbnailService& thumbnails,
      ModalDialogHost& modalDialog,
      RenderContext& renderContext,
      Callbacks callbacks
  )
      : m_settings(settings),
        m_runtimeState(runtimeState),
        m_tabs(tabs),
        m_workspace(workspace),
        m_protectedFiles(protectedFiles),
        m_thumbnails(thumbnails),
        m_modalDialog(modalDialog),
        m_renderContext(renderContext),
        m_callbacks(std::move(callbacks)),
        m_selectionPreview(m_thumbnails, m_callbacks.requestLayout),
        m_quickLook(m_thumbnails, [this] { m_modalDialog.requestLayout(); }) {}

  PreviewController::~PreviewController() { detach(); }

  const FileEntry* PreviewController::selectedPreviewEntry() const {
    const auto& tab = m_tabs.activeTab();
    if (!tab.capabilities().canGenerateThumbnails || tab.selectionCount() != 1)
      return nullptr;
    const std::filesystem::path selected(*tab.selectedPaths().begin());
    if (!selected.is_absolute())
      return nullptr;
    const auto& entries = tab.session.entries();
    if (m_workspace.activeGrid()) {
      const auto index = m_workspace.activeGrid()->selectedIndex();
      if (index && *index < entries.size() && entries[*index].absPath == selected)
        return &entries[*index];
    }
    const auto found = std::ranges::find(entries, selected, &FileEntry::absPath);
    return found == entries.end() ? nullptr : &*found;
  }

  bool PreviewController::canOpenPreviewed(const FileEntry* entry, bool with) const {
    return entry && m_tabs.activeTab().capabilities().canLaunchApps && (!with || !entry->isDir);
  }

  void PreviewController::openPreviewed(bool with) {
    const auto* entry = selectedPreviewEntry();
    if (!canOpenPreviewed(entry, with))
      return;
    const auto path = entry->absPath;
    if (with) {
      if (m_callbacks.openWith)
        m_callbacks.openWith(path);
    } else if (m_callbacks.activatePath) {
      m_callbacks.activatePath(path);
    }
  }

  void PreviewController::syncFilePreview(FilePreview& preview, PreviewMode mode, int side) {
    auto& tab = m_tabs.activeTab();
    const auto* entry = selectedPreviewEntry();
    preview.setActionsEnabled(canOpenPreviewed(entry, false), canOpenPreviewed(entry, true));
    std::string source;
    bool protectedCopy = false;
    const auto policy = m_settings.thumbnailPolicy();
    if (entry && mode != PreviewMode::Hidden) {
      if (!tab.hasActiveAdminSession() || filemanager::userCanReadPath(entry->absPath)) {
        source = entry->absPath.string();
      } else if (policy != ThumbnailPolicy::Never) {
        const auto& entries = tab.session.entries();
        const auto index = static_cast<std::size_t>(entry - entries.data());
        if (auto copy = m_protectedFiles.thumbnailPath(tab, *entry, index);
            copy && !copy->empty()) {
          source = std::move(*copy);
          protectedCopy = true;
        }
      }
    }
    preview.select(
        entry,
        std::move(source),
        protectedCopy,
        mode,
        policy,
        side,
        m_settings.displayFormat()
    );
  }

  void PreviewController::syncSelectionDependencyHint() {
    if (!m_callbacks.setDependencyHint)
      return;
    using filemanager::OptionalDependency;
    std::string_view message;
    if (const auto* entry = selectedPreviewEntry(); entry && !entry->isDir) {
#ifdef NYTHERA_FILES_ARCHIVES
      if (filemanager::canRouteArchive(m_tabs.activeTab(), *entry)
          && filemanager::archive_backend::formatFromName(entry->name)
              == filemanager::archive_backend::Format::SevenZip
          && !filemanager::hasOptionalDependency(OptionalDependency::SevenZip))
        message = "Encrypted 7z unavailable —";
#endif
      if (message.empty()
          && m_settings.thumbnailPolicy() != ThumbnailPolicy::Never
          && entry->type.starts_with("video/")
          && !filemanager::hasOptionalDependency(OptionalDependency::VideoFilmstrip))
        message = "Video filmstrips unavailable —";
    }
    if (m_callbacks.setDependencyHint(message)
        && m_callbacks.surface
        && m_callbacks.surface()
        && m_callbacks.requestLayout)
      m_callbacks.requestLayout();
  }

  void PreviewController::setPreviewMode(PreviewMode mode) {
    if (m_tabs.activeTab().session.browsingArchive())
      return;
    if (mode != PreviewMode::Hidden)
      m_lastVisiblePreviewMode = mode;
    if (!m_settings.setPreviewMode(mode) && m_callbacks.setStatus)
      m_callbacks.setStatus("Could not save the preview pane setting");
    if (m_callbacks.surface && m_callbacks.surface() && m_callbacks.requestLayout)
      m_callbacks.requestLayout();
  }

  void PreviewController::togglePreviewPane() {
    if (m_tabs.activeTab().session.browsingArchive())
      return;
    const auto current = m_settings.previewMode();
    if (current == PreviewMode::Hidden) {
      setPreviewMode(m_lastVisiblePreviewMode);
    } else {
      m_lastVisiblePreviewMode = current;
      setPreviewMode(PreviewMode::Hidden);
    }
  }

  void PreviewController::attachPreviewPane(Flex& host, float dividerWidth, const ColorSpec& fill) {
    auto previewDivider = std::make_unique<Flex>();
    previewDivider->setMinWidth(dividerWidth);
    previewDivider->setMaxWidth(dividerWidth);
    m_previewDivider = static_cast<Flex*>(host.addChild(std::move(previewDivider)));
    auto previewPane = std::make_unique<Flex>();
    previewPane->setDirection(FlexDirection::Vertical);
    previewPane->setAlign(FlexAlign::Stretch);

    auto filePreview = m_selectionPreview.build(
        [this] { setPreviewMode(PreviewMode::Hidden); },
        [this] { openPreviewed(false); },
        [this] { openPreviewed(true); },
        filemanager::kFileListHeaderHeight
    );
    const auto* entry = selectedPreviewEntry();
    m_selectionPreview.setActionsEnabled(
        canOpenPreviewed(entry, false),
        canOpenPreviewed(entry, true)
    );
    filePreview->setFlexGrow(1.0F);
    m_filePreviewRoot = static_cast<Flex*>(previewPane->addChild(std::move(filePreview)));

    auto networkPreview = m_networkDevicePreview.build(
        network::NetworkDevicePreview::Callbacks{
            .close = [this] { setPreviewMode(PreviewMode::Hidden); },
            .openDestination =
                [this](const net::discovery::FilesystemDestination& dest) {
                  if (m_callbacks.openNetworkDestination)
                    m_callbacks.openNetworkDestination(dest);
                },
            .openManagementUrl =
                [this](const std::string& url) {
                  if (!net::openInBrowser(url) && m_callbacks.setStatus)
                    m_callbacks.setStatus("Unable to open management URL: " + url);
                },
            .browseSmbShares =
                [this](const net::discovery::DiscoveredDevice& device) {
                  if (m_callbacks.browseSmbShares)
                    m_callbacks.browseSmbShares(device);
                },
        },
        filemanager::kFileListHeaderHeight
    );
    networkPreview->setFlexGrow(1.0F);
    networkPreview->setVisible(false);
    networkPreview->setParticipatesInLayout(false);
    m_networkPreviewRoot = static_cast<Flex*>(previewPane->addChild(std::move(networkPreview)));

    filemanager::chrome::stylePreviewPane(*previewPane);
    previewPane->setFill(fill);
    m_previewPane = static_cast<Flex*>(host.addChild(std::move(previewPane)));
    m_previewWidth = m_runtimeState.loadPreviewWidth();
  }

  void PreviewController::layoutPreviewPane(float available, float dividerSpace) {
    const float previewBudget = std::min(800.0F, available - 440.0F - dividerSpace);
    const bool showPreview = !m_tabs.activeTab().session.browsingArchive()
        && m_settings.previewMode() != PreviewMode::Hidden
        && previewBudget >= 208.0F;
    m_previewDivider->setVisible(showPreview);
    m_previewDivider->setParticipatesInLayout(showPreview);
    m_previewPane->setVisible(showPreview);
    m_previewPane->setParticipatesInLayout(showPreview);
    const float previewSpace = showPreview ? std::min(m_previewWidth, previewBudget) : 0.0F;
    if (showPreview) {
      m_previewWidthLimit = previewBudget;
      m_previewPane->setMinWidth(previewSpace);
      m_previewPane->setMaxWidth(previewSpace);
    } else {
      m_previewResize.reset();
    }
  }

  void PreviewController::renderPreviewPane(Renderer& renderer) {
    syncPreviewPaneMode();
    if (m_previewPane->visible()) {
      if (m_tabs.activeTab().session.browsingNetwork()) {
        syncFilePreview(m_selectionPreview, PreviewMode::Hidden, 0);
        return;
      }
      const auto mode = m_settings.previewMode();
      const float width = std::max(1.0F, m_previewPane->width() - 2.0F * Style::spaceMd);
      const float height = std::max(1.0F, m_previewPane->height() - 2.0F * Style::controlHeightSm);
      const int pixels = mode == PreviewMode::Information
          ? ThumbnailService::kDefaultTargetPx
          : std::clamp(
                static_cast<int>(
                    std::ceil(std::max(width, height) * renderer.renderScale() / 64.0F)
                ) * 64,
                128,
                2048
            );
      syncFilePreview(m_selectionPreview, mode, pixels);
      m_selectionPreview.render(renderer, *m_previewPane);
    } else {
      syncFilePreview(m_selectionPreview, PreviewMode::Hidden, 0);
    }
  }

  bool PreviewController::handlePreviewDivider(const PointerEvent& event, float x, float y) {
    if (!m_previewDivider || !m_previewDivider->visible())
      return false;
    float dividerX = 0;
    float dividerY = 0;
    Node::absolutePosition(m_previewDivider, dividerX, dividerY);
    const bool hovered = x >= dividerX - 2.0F
        && x <= dividerX + m_previewDivider->width() + 2.0F
        && y >= dividerY
        && y <= dividerY + m_previewDivider->height();
    m_previewDivider->setFill(
        hovered || m_previewResize ? colorSpecFromRole(ColorRole::Primary) : clearColorSpec()
    );
    if (event.type == PointerEvent::Type::Button && event.button == BTN_LEFT) {
      if (event.pressed && hovered) {
        if (m_callbacks.cancelPointerCapture)
          m_callbacks.cancelPointerCapture();
        m_previewResize = m_previewPane->width() + x;
        return true;
      }
      if (!event.pressed && m_previewResize) {
        m_previewResize.reset();
        (void)m_runtimeState.savePreviewWidth(m_previewWidth);
        return true;
      }
    }
    if (event.type == PointerEvent::Type::Motion || event.type == PointerEvent::Type::Enter) {
      if (m_previewResize) {
        m_previewWidth = std::clamp(*m_previewResize - x, 208.0F, m_previewWidthLimit);
        if (m_callbacks.requestLayout)
          m_callbacks.requestLayout();
      }
      if (hovered || m_previewResize) {
        if (m_callbacks.pointerLeave)
          m_callbacks.pointerLeave();
        if (m_callbacks.setResizeCursor)
          m_callbacks.setResizeCursor();
        if (m_callbacks.requestRedraw)
          m_callbacks.requestRedraw();
        return true;
      }
    }
    return m_previewResize.has_value();
  }

  void PreviewController::syncPreviewPaneMode() {
    const bool isNetwork = m_tabs.activeTab().session.browsingNetwork();
    if (m_filePreviewRoot != nullptr) {
      m_filePreviewRoot->setVisible(!isNetwork);
      m_filePreviewRoot->setParticipatesInLayout(!isNetwork);
    }
    if (m_networkPreviewRoot != nullptr) {
      m_networkPreviewRoot->setVisible(isNetwork);
      m_networkPreviewRoot->setParticipatesInLayout(isNetwork);
    }
  }

  bool PreviewController::openQuickLook() {
    if (m_tabs.activeTab().session.browsingArchive())
      return false;
    const auto* entry = selectedPreviewEntry();
    auto* surface = m_callbacks.surface ? m_callbacks.surface() : nullptr;
    if (!surface || !m_workspace.activeGrid() || m_modalDialog.isOpen() || !entry)
      return false;
    const auto layoutPreview = [this](Renderer& renderer, float dialogHeight, bool initialLayout) {
      const float width = m_quickLookContent->width();
      const auto height = static_cast<float>(m_modalDialog.normalHeight());
      const int pixels = std::clamp(
          static_cast<int>(std::ceil(std::max(width, height) * renderer.renderScale() / 128.0F))
              * 128,
          256,
          2048
      );
      syncFilePreview(m_quickLook, PreviewMode::Full, pixels);
      (void)m_thumbnails.uploadPending(renderer.textureManager());
      const auto* selected = selectedPreviewEntry();
      m_modalDialog.setTitle(
          selected ? filemanager::sanitizeFilenameForDisplay(selected->name) : "Quick Look"
      );
      auto layout = m_quickLook.render(renderer, *m_quickLookContent, initialLayout);
      if (layout.compactHeight)
        *layout.compactHeight += dialogHeight - m_quickLookContent->height();
      return layout;
    };
    m_quickLookOpen = true;
    m_modalDialog.showDialog(
        filemanager::sanitizeFilenameForDisplay(entry->name),
        "",
        {{"Open With…", 2}, {"Open", 1, filemanager::DialogChoiceStyle::Primary}},
        [this](int result) {
          if (result == 1 || result == 2)
            openPreviewed(result == 2);
        },
        surface,
        ModalDialogHost::CustomContent{
            .buildFields =
                [this](Flex& root, float) {
                  auto content = m_quickLook.build();
                  content->setFlexGrow(1.0F);
                  m_quickLookContent = static_cast<Flex*>(root.addChild(std::move(content)));
                },
            .bindChoiceButton =
                [this](int result, Button* button) {
                  m_quickLook.bindOpenAction(result == 2, button);
                },
            .afterBuild =
                [this] {
                  const auto* selected = selectedPreviewEntry();
                  m_quickLook.setActionsEnabled(
                      canOpenPreviewed(selected, false),
                      canOpenPreviewed(selected, true)
                  );
                },
            .onPrepareLayout =
                [this, layoutPreview](Renderer& renderer) {
                  const auto layout = layoutPreview(
                      renderer,
                      static_cast<float>(m_modalDialog.surface()->height()),
                      false
                  );
                  if (!layout.pending)
                    m_modalDialog.setCompactHeight(layout.compactHeight);
                },
            .onInitialLayout =
                [layoutPreview](
                    Renderer& renderer,
                    float height,
                    std::optional<float>& compactHeight
                ) {
                  const auto layout = layoutPreview(renderer, height, true);
                  compactHeight = layout.compactHeight;
                  return !layout.pending;
                },
            .onKeyEvent =
                [this](const KeyboardEvent& event) {
                  if (event.modifiers != 0)
                    return false;
                  if (KeySymbol::isSpace(event.sym)) {
                    if (!event.repeat)
                      m_modalDialog.closeDialog(0);
                    return true;
                  }
                  const bool vertical = KeySymbol::isUp(event.sym) || KeySymbol::isDown(event.sym);
                  if (!vertical && !KeySymbol::isLeft(event.sym) && !KeySymbol::isRight(event.sym))
                    return false;
                  if (const auto* selected = selectedPreviewEntry()) {
                    const auto& entries = m_tabs.activeTab().session.entries();
                    const auto current = selected - entries.data();
                    const auto stride = vertical
                        ? static_cast<std::ptrdiff_t>(std::max<std::size_t>(
                              1,
                              m_workspace.activeGrid()->layoutColumnCount()
                          ))
                        : 1;
                    const bool previous =
                        KeySymbol::isLeft(event.sym) || KeySymbol::isUp(event.sym);
                    const auto next = std::clamp(
                        current + (previous ? -stride : stride),
                        std::ptrdiff_t{0},
                        static_cast<std::ptrdiff_t>(entries.size() - 1)
                    );
                    m_workspace.activeGrid()->setSelectedIndex(
                        static_cast<std::size_t>(next),
                        true
                    );
                    m_modalDialog.requestLayout();
                  }
                  return true;
                },
            .onDismiss =
                [this] {
                  if (m_callbacks.surface && m_callbacks.surface())
                    m_renderContext.makeCurrent(m_callbacks.surface()->renderTarget());
                  m_quickLook.detach();
                  m_quickLookOpen = false;
                  m_quickLookContent = nullptr;
                },
            .fillContent = true,
            .usePreferredInitialHeight = true,
            .hoverTooltips = true,
            .headerCloseButton = true,
            .compositorBorder = true,
            .compactHeightMode = true,
            .preferredWidth = 780,
            .preferredHeight = 620,
            .minWidth = 360,
            .minHeight = 300,
            .sizeStateKey = "quick_look",
        }
    );
    if (!m_modalDialog.isOpen())
      m_quickLookOpen = false;
    return m_quickLookOpen;
  }

  void PreviewController::subscribeToThumbnails(std::function<void()> updateProperties) {
    m_thumbnailPendingSub =
        m_thumbnails.subscribePendingUpload([this, updateProperties = std::move(updateProperties)] {
          if (auto* surface = m_callbacks.surface())
            surface->requestUpdate();
          if (m_quickLookOpen)
            m_modalDialog.requestLayout();
          updateProperties();
        });
  }
  void PreviewController::detach() {
    m_thumbnailPendingSub.disconnect();
    onSurfaceDestroyed();
  }

  void PreviewController::onSurfaceDestroyed() {
    m_selectionPreview.detach();
    m_networkDevicePreview.detach();
    m_quickLook.detach();
    m_filePreviewRoot = nullptr;
    m_networkPreviewRoot = nullptr;
    m_previewPane = nullptr;
    m_previewDivider = nullptr;
    m_quickLookContent = nullptr;
    m_previewResize.reset();
    m_quickLookOpen = false;
  }

  void PreviewController::applyThumbnailLimits() {
    constexpr std::size_t mib = 1024 * 1024;
    m_thumbnails.setSourceFileLimit(
        static_cast<std::size_t>(m_settings.thumbnailMaxFileMiB()) * mib
    );
    m_thumbnails.setFreedesktopCacheBudget(
        static_cast<std::size_t>(m_settings.thumbnailCacheMiB()) * mib
    );
  }

  void PreviewController::setThumbnailPolicy(ThumbnailPolicy policy) {
    if (!m_settings.setThumbnailPolicy(policy)) {
      if (m_callbacks.setStatus)
        m_callbacks.setStatus("Could not save the thumbnail policy");
      return;
    }
    if (m_callbacks.clearSearchThumbnails)
      m_callbacks.clearSearchThumbnails();
    if (m_callbacks.requestLayout)
      m_callbacks.requestLayout();
    if (auto* grid = m_workspace.activeGrid())
      grid->notifyDataChanged();
  }

  void PreviewController::inspectThumbnailCache(bool clear) {
    const auto run = [this, clear] {
      manageCache(FilesCache::Thumbnails, clear, [this](auto message) {
        if (m_callbacks.setStatus)
          m_callbacks.setStatus(std::move(message));
      });
    };
    if (clear) {
      m_modalDialog.showDialog(
          "Clear Thumbnail Cache",
          "Remove thumbnails saved by Nythera Files from the shared cache?",
          {{"Cancel", 0, DialogChoiceStyle::Cancel}, {"Clear", 1}},
          [run](int response) {
            if (response == 1)
              run();
          },
          m_callbacks.surface ? m_callbacks.surface() : nullptr
      );
    } else {
      run();
    }
  }

  void PreviewController::manageCache(
      FilesCache cache,
      bool clear,
      std::function<void(std::string)> onResult
  ) {
    using enum FilesCache;
    const auto size = [](std::uintmax_t bytes) {
      g_autofree char* text = g_format_size_full(bytes, G_FORMAT_SIZE_IEC_UNITS);
      return std::string(text);
    };
    switch (cache) {
    case Thumbnails:
      m_thumbnails.requestFreedesktopCacheDetails(
          clear,
          [clear, reply = std::move(onResult), size](auto info) {
            const auto result = std::format(
                "{} Files thumbnails · {} owned · {} shared",
                info.owned.thumbnails,
                size(info.owned.bytes),
                size(info.shared.bytes)
            );
            reply(
                (info.failures ? (clear ? "Clear incomplete. " : "Usage incomplete. ")
                     : clear   ? "Cleared. "
                               : "")
                + result
            );
          }
      );
      break;
    case Metadata:
      if (m_callbacks.requestMetadataCacheInfo) {
        m_callbacks.requestMetadataCacheInfo(
            clear,
            [clear,
             reply = std::move(onResult),
             size](std::uintmax_t bytes, bool complete) mutable {
              postSettingsResult([clear, reply = std::move(reply), size, bytes, complete] {
                const auto* const prefix = !complete
                    ? (clear ? "Clear incomplete. " : "Usage incomplete. ")
                    : clear ? "Cleared. "
                            : "";
                reply(prefix + size(bytes) + " on disk");
              });
            }
        );
      }
      break;
    case Extraction:
      runSettingsWork(
          [clear] { return inspectExtractionCache(clear); },
          [clear, reply = std::move(onResult), size](const auto& info) {
            const auto prefix = info.error.empty() ? (clear ? "Cleared. " : "") : info.error + ". ";
            reply(prefix + size(info.bytes) + " on disk");
          }
      );
      break;
    case Count:
      break;
    }
  }

} // namespace filemanager

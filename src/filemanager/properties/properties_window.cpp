#include "filemanager/properties/properties_window.h"

#include "core/ui_phase.h"
#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/places/places_model.h"
#include "filemanager/properties/property_metadata.h"
#include "filemanager/properties/property_scan_presentation.h"
#include "filemanager/workspace/browser_tab.h"
#include "render/scene/input_area.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/checkbox.h"
#include "ui/controls/flex.h"
#include "ui/controls/image.h"
#include "ui/controls/input.h"
#include "ui/controls/joined_action_row.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/select.h"
#include "ui/controls/select_dropdown_popup.h"
#include "ui/controls/separator.h"
#include "ui/controls/spinner.h"
#include "ui/dialogs/file_icon.h"
#include "ui/scroll_into_view.h"
#include "ui/style.h"
#include "ui/tooltip/tooltip_manager.h"
#include "wayland/wayland_connection.h"
#include "xdg-shell-client-protocol.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <linux/input-event-codes.h>
#include <ranges>
#include <xkbcommon/xkbcommon-keysyms.h>

// Properties can defer a compositor close request while confirming staged edits.
// Keep this policy local rather than changing other native window hosts.
class PropertiesSurface final : public ToplevelSurface {
public:
  using ToplevelSurface::ToplevelSurface;
  void keepOpen() { setRunning(true); }
};

namespace {
  struct DeferredWindowCall {
    PropertiesWindow* window;
    std::weak_ptr<bool> alive;
    std::uint64_t generation;
    std::filesystem::path path;
  };
} // namespace

PropertiesWindow::PropertiesWindow(
    WaylandConnection& wayland,
    RenderContext& renderer,
    filemanager::FileManagerSettings& settings,
    filemanager::FilesRuntimeState& runtimeState,
    FileOperationManager& operations,
    ThumbnailService& thumbnails,
    std::function<void(std::string)> copyText
)
    : m_wayland(wayland),
      m_renderer(renderer),
      m_settings(settings),
      m_runtimeState(runtimeState),
      m_copyText(std::move(copyText)),
      m_thumbnails(thumbnails),
      m_propertyThumbnail(thumbnails, [this] { requestThumbnailUpdate(); }),
      m_scanner(
          filemanager::PropertiesFolderScanner::Callbacks{
              .hasAdministratorTab = [this] { return m_session.hasAdministratorTab(); },
              .activeAdministratorTab = [this] { return m_session.activeAdministratorTab(); },
              .currentGeneration = [this] { return m_session.generation(); },
              .currentPath = [this] { return m_model.m_path; },
              .onRowsChanged =
                  [this] {
                    m_model.updateFolderSizeRows(
                        m_scanner.scanning(),
                        m_scanner.complete(),
                        m_scanner.result(),
                        m_settings
                    );
                    m_contentDirty = true;
                    if (m_surface)
                      m_surface->requestLayout();
                  },
              .onSelectionCompleted =
                  [this](const filemanager::FolderSizeResult& result) {
                    if (m_session.hasAdministratorTab()) {
                      m_model.applyAdminSelectionSummary(
                          result,
                          m_session.activeAdministratorTab() != nullptr
                      );
                      if (m_model.m_selectionSameFilesystem
                          && !m_model.m_selectionFilesystemQueryStarted) {
                        m_session.queryFilesystemMetadata();
                        m_model.m_selectionFilesystemQueryStarted = true;
                      }
                    } else {
                      m_model.m_selectionBytes = result.bytes;
                      m_model.m_selectionAllocatedBytes = result.allocatedBytes;
                      m_model.m_selectionAllocatedAvailable = result.allocatedSizeAvailable;
                    }
                    m_contentDirty = true;
                    updatePermissionControls();
                    m_model.updateFolderSizeRows(
                        m_scanner.scanning(),
                        m_scanner.complete(),
                        m_scanner.result(),
                        m_settings
                    );
                    if (m_surface)
                      m_surface->requestLayout();
                  },
          }
      ),
      m_session(
          operations,
          settings,
          m_model,
          m_scanner,
          filemanager::PropertiesSessionController::HostCallbacks{
              .isOpen = [this] { return m_surface != nullptr; },
              .markDirtyAndRequestLayout =
                  [this] {
                    m_contentDirty = true;
                    if (m_surface)
                      m_surface->requestLayout();
                  },
              .requestLayout =
                  [this] {
                    if (m_surface)
                      m_surface->requestLayout();
                  },
              .updatePermissionControls =
                  [this] {
                    m_contentDirty = true;
                    updatePermissionControls();
                  },
              .updateFooter = [this] { updateFooter(); },
              .stopKeyRepeat = [this] { m_wayland.stopKeyRepeat(); },
              .updateTitle =
                  [this](const std::string& title) {
                    if (m_surface)
                      xdg_toplevel_set_title(m_surface->xdgToplevel(), title.c_str());
                  },
              .onRenameCommitted =
                  [this] {
                    if (m_editingName) {
                      m_editingName = false;
                      m_focusNameEditor = false;
                      m_cancelNameOnRelease = false;
                    }
                  },
              .refreshExtendedMetadata = [this] { refreshExtendedMetadata(); },
              .updateMetadataTabButton =
                  [this](bool available) {
                    if (auto* button = m_tabButtons[kMetadataTab]) {
                      button->setEnabled(available);
                      button->setOpacity(available ? 1.0F : 0.5F);
                    }
                  },
              .onMetadataTabFallback =
                  [this](int metadataTab) {
                    if (m_tab == metadataTab) {
                      m_contentDirty = true;
                      requestThumbnailUpdate();
                    }
                  },
          }
      ) {}

PropertiesWindow::~PropertiesWindow() {
  *m_alive = false;
  close();
}

wl_surface* PropertiesWindow::wlSurface() const noexcept {
  return m_surface ? m_surface->wlSurface() : nullptr;
}

bool PropertiesWindow::ownsSurface(wl_surface* surface) const noexcept {
  return surface == wlSurface()
      || (m_dropdown && m_dropdown->isSelectDropdownOpen())
      || (m_copyMenu && m_copyMenu->ownsSurface(surface));
}

bool PropertiesWindow::open(
    const std::filesystem::path& path,
    ToplevelSurface* parent,
    AdministratorTab administratorTab
) {
  m_model.m_selectionPaths.clear();
  return openTarget(path, parent, nullptr, std::move(administratorTab));
}

bool PropertiesWindow::openSelection(
    const std::vector<std::filesystem::path>& paths,
    ToplevelSurface* parent,
    AdministratorTab administratorTab
) {
  if (paths.size() < 2)
    return !paths.empty() && open(paths.front(), parent, std::move(administratorTab));
  m_model.m_selectionPaths = paths;
  return openTarget(paths.front(), parent, nullptr, std::move(administratorTab));
}

bool PropertiesWindow::usesAdministratorTab(const filemanager::BrowserTab& tab) const {
  return m_session.usesAdministratorTab(tab);
}

bool PropertiesWindow::openVolume(const filemanager::Place& place, ToplevelSurface* parent) {
  m_model.m_selectionPaths.clear();
  if (place.mounted)
    return !place.path.empty() && open(place.path, parent);
  return openTarget({}, parent, &place);
}

bool PropertiesWindow::openTarget(
    const std::filesystem::path& path,
    ToplevelSurface* parent,
    const filemanager::Place* volume,
    AdministratorTab administratorTab
) {
  if (m_surface) {
    m_wayland.activateSurface(m_surface->wlSurface());
    return true;
  }
  const auto* tab = administratorTab ? administratorTab() : nullptr;
  m_session.beginTarget(std::move(administratorTab));
  const auto generation = m_session.generation();
  m_model.resetForTarget(path, volume, tab, m_runtimeState.loadPropertiesSize());

  m_editingName = m_focusNameEditor = m_cancelNameOnRelease = false;
  m_tooltipOwned = false;
  m_tab = 0;
  m_renderedTab = -1;
  m_contentDirty = true;
  m_discardRequested = false;

  m_surface = std::make_unique<PropertiesSurface>(m_wayland);
  m_surface->setRenderContext(&m_renderer);
  m_surface->setHazeProfile("");
  m_surface->setAnimationManager(&m_animations);
  m_surface->setConfigureCallback([this](std::uint32_t, std::uint32_t) {
    m_surface->requestLayout();
  });
  m_surface->setPrepareFrameCallback([this](bool update, bool layout) {
    prepareFrame(update, layout);
  });
  m_surface->setClosedCallback([this, generation] {
    // xdg close is a request. Keep the surface drawable for discard confirmation
    // or while the already-authorised asynchronous Apply finishes.
    m_surface->keepOpen();
    auto* pending = new DeferredWindowCall{this, m_alive, generation, {}};
    g_idle_add(
        [](gpointer data) -> gboolean {
          std::unique_ptr<DeferredWindowCall> request(static_cast<DeferredWindowCall*>(data));
          const auto alive = request->alive.lock();
          if (alive
              && *alive
              && request->generation == request->window->m_session.generation()
              && (request->path.empty() || request->path == request->window->m_model.m_path)) {
            // The compositor callback runs inside the surface event handler; defer its destruction.
            request->window->deferClose();
          }
          return G_SOURCE_REMOVE;
        },
        pending
    );
  });
  auto* const parentOutput = parent ? m_wayland.outputForSurface(parent->wlSurface()) : nullptr;
  const auto foundOutput =
      std::ranges::find(m_wayland.outputs(), parentOutput, &WaylandOutput::output);
  const auto* outputInfo = foundOutput != m_wayland.outputs().end() ? &*foundOutput
      : m_wayland.outputs().empty()                                 ? nullptr
                                                                    : &m_wayland.outputs().front();
  wl_output* output = outputInfo ? outputInfo->output : nullptr;
  const auto outputWidth =
      outputInfo && outputInfo->logicalWidth > 0 ? outputInfo->logicalWidth : 500;
  const auto outputHeight =
      outputInfo && outputInfo->logicalHeight > 0 ? outputInfo->logicalHeight : 620;
  const auto minWidth = static_cast<std::uint32_t>(std::min(440, outputWidth));
  const auto minHeight = static_cast<std::uint32_t>(std::min(400, outputHeight));
  ToplevelSurfaceConfig config{
      .width =
          std::clamp(m_model.m_preferredWidth, minWidth, static_cast<std::uint32_t>(outputWidth)),
      .height = std::clamp(
          m_model.m_preferredHeight,
          minHeight,
          static_cast<std::uint32_t>(outputHeight)
      ),
      .minWidth = minWidth,
      .minHeight = minHeight,
      .parent = parent ? parent->xdgToplevel() : nullptr,
      .title = m_model.m_multipleSelection
          ? "Properties — " + std::to_string(m_model.m_selectionPaths.size()) + " items"
          : "Properties — " + (volume ? volume->label : path.filename().string()),
      .appId = "dev.nythera.FileManager.Properties"
  };
  if (!m_surface->initialize(output, config)) {
    m_surface.reset();
    return false;
  }
  m_wayland.stopKeyRepeat();
  if (m_model.m_multipleSelection) {
    m_model.m_folderDetailsExpanded = false;
    m_scanner.ensureSelectionSize(
        m_model.m_path,
        m_model.m_selectionPaths,
        m_model.m_selectionPermissionItems,
        m_model.m_selectionSameFilesystem,
        m_model.m_selectionFilesystemDevice,
        m_session.generation()
    );
    if (m_model.m_selectionSameFilesystem) {
      m_session.queryFilesystemMetadata();
      m_model.m_selectionFilesystemQueryStarted = true;
    }
  } else if (!volume) {
    m_session.refreshMetadata();
  }
  return true;
}

void PropertiesWindow::cancelNameEdit() {
  m_wayland.stopKeyRepeat();
  m_editingName = m_focusNameEditor = m_cancelNameOnRelease = false;
  m_model.m_nameDraft = m_model.m_path.filename().string();
  m_model.m_renameError.clear();
  m_contentDirty = true;
  m_discardRequested = false;
  updateFooter();
  if (m_surface)
    m_surface->requestLayout();
}

void PropertiesWindow::chooseApplication(Button* anchor) {
  if (!m_dropdown || m_session.applying() || m_session.refreshing())
    return;
  const auto choices = m_model.m_applications;
  SelectPopupContext::DropdownRequest request;
  float left, top, right, bottom;
  Node::transformedBounds(anchor, left, top, right, bottom);
  request.anchorX = static_cast<std::int32_t>(left);
  request.anchorY = static_cast<std::int32_t>(top);
  request.anchorWidth = static_cast<std::int32_t>(right - left);
  request.anchorHeight = static_cast<std::int32_t>(bottom - top);
  request.menuWidth = 240;
  request.maxMenuWidth = 360;
  request.fontSize = Style::fontSizeBody;
  for (std::size_t i = 0; i < choices.size(); ++i) {
    request.options.emplace_back(g_app_info_get_display_name(choices[i].get()));
    const auto& selected =
        m_model.m_pendingApplication ? m_model.m_pendingApplication : m_model.m_defaultApplication;
    if (selected && g_app_info_equal(choices[i].get(), selected.get()))
      request.selectedIndex = i;
  }
  m_dropdown->openSelectDropdown(
      request,
      {.onSelect =
           [this, choices](std::size_t index) {
             if (m_session.applying() || index >= choices.size())
               return;
             m_model.m_pendingApplication = m_model.m_defaultApplication
                     && g_app_info_equal(choices[index].get(), m_model.m_defaultApplication.get())
                 ? nullptr
                 : choices[index];
             m_discardRequested = false;
             m_contentDirty = true;
             m_surface->requestLayout();
           },
       .onDismiss = {}}
  );
}

void PropertiesWindow::updateFooter() {
  if (!m_cancelButton || !m_primaryFooterButton)
    return;
  const auto step = filemanager::propertyApplyStep(
      m_model.m_path.filename().string(),
      m_model.m_multipleSelection ? m_model.m_path.filename().string() : m_model.m_nameDraft,
      m_model.permissionsPending()
  );
  const bool dirty = step != filemanager::PropertyApplyStep::None;
  const bool busy = m_session.applying() || m_session.continueAfterRename();
  m_footerApplies = m_editingName || dirty || (m_session.applying() && m_session.refreshing());
  m_cancelButton->setText(m_discardRequested && !busy ? "Discard & Close" : "Cancel");
  if (m_footerStatus)
    m_footerStatus->setText(
        busy                     ? ""
            : m_discardRequested ? "Discard changes?"
            : dirty              ? "Unapplied changes"
                                 : ""
    );
  m_cancelButton->setEnabled(m_footerApplies && !busy);
  JoinedActionRow::setLeadingActionRevealed(*m_cancelButton, m_footerApplies);
  m_primaryFooterButton->setText(m_footerApplies ? "Apply" : "Close");
  m_primaryFooterButton->setTooltip(
      m_model.permissionsPending() && step == filemanager::PropertyApplyStep::Rename
          ? "Apply rename and all other pending changes"
          : ""
  );
  m_primaryFooterButton->setEnabled(
      !busy
      && (!m_footerApplies
          || (dirty
              && !m_session.refreshing()
              && (step == filemanager::PropertyApplyStep::Rename
                      ? m_model.m_itemAvailable
                      : (m_model.m_permissionEditable || m_model.m_pendingApplication != nullptr))))
  );
}

void PropertiesWindow::updatePermissionControls() {
  const bool applying = m_session.applying();
  const bool refreshing = m_session.refreshing();
  const bool choicesLoading = m_session.choicesLoading();
  for (std::size_t i = 0; i < m_tabWidgets.ownershipSelects.size(); ++i)
    if (auto* select = m_tabWidgets.ownershipSelects[i])
      select->setEnabled(
          m_model.m_permissionEditable
          && !applying
          && !refreshing
          && !choicesLoading
          && !(i == 0 ? m_model.m_accounts.users : m_model.m_accounts.groups).empty()
      );
  if (m_tabWidgets.recursiveCheck) {
    m_tabWidgets.recursiveCheck->setChecked(m_model.m_recursive);
    m_tabWidgets.recursiveCheck->setEnabled(
        !applying && !refreshing && m_model.m_pendingOwner.empty() && m_model.m_pendingGroup.empty()
    );
  }
  for (std::size_t row = 0; row < 3; ++row) {
    const auto bits = (m_model.m_editedMode >> ((2 - row) * 3)) & 7U;
    for (std::size_t bit = 0; bit < 3; ++bit)
      if (auto* check = m_tabWidgets.permissionChecks[row][bit]) {
        check->setChecked((bits & (4U >> bit)) != 0);
        check->setEnabled(m_model.m_permissionEditable && !applying && !refreshing);
      }
  }
  updateFooter();
  if (m_surface)
    m_surface->requestLayout();
}

void PropertiesWindow::close(bool finishOperation) {
  m_model.m_metadataEntry.reset();
  refreshExtendedMetadata();
  m_propertyThumbnail.clear();
  if (m_surface && m_root)
    m_renderer.makeCurrent(m_surface->renderTarget());
  m_propertyThumbnail.releaseRetired();
  m_wayland.stopKeyRepeat();
  m_input.setTextInputContext(nullptr, nullptr);
  ++m_copyTargetRevision;
  m_tabWidgets.reset();
  m_scanner.cancel();
  if (m_tooltipOwned)
    TooltipManager::instance().forceDestroy();
  m_tooltipOwned = false;
  m_session.cancelForClose(finishOperation);
  if (m_dropdown)
    m_dropdown->closeSelectDropdown();
  if (m_copyMenu)
    m_copyMenu->close();
  m_copyMenu.reset();
  m_dropdown.reset();
  if (!m_model.m_multipleSelection
      && m_surface
      && m_surface->width() >= 440
      && m_surface->height() >= 400) {
    m_model.m_preferredWidth = m_surface->width();
    m_model.m_preferredHeight = m_surface->height();
    (void)m_runtimeState.savePropertiesSize(m_model.m_preferredWidth, m_model.m_preferredHeight);
  }
  m_input.setSceneRoot(nullptr);
  if (m_surface)
    m_surface->setSceneRoot(nullptr);
  m_animations.cancelAll();
  m_tabAnimation = 0;
  m_tabProgress = 1.0F;
  m_root.reset();
  m_tabViewport = nullptr;
  m_scroll = m_outgoingScroll = nullptr;
  m_tabUnderline = nullptr;
  m_footerSeparator = nullptr;
  m_body = nullptr;
  m_resizeEdges = {};
  m_cancelButton = m_primaryFooterButton = nullptr;
  m_footerStatus = nullptr;
  m_tabButtons.fill(nullptr);
  m_surface.reset();
}

void PropertiesWindow::deferClose(bool discard) {
  if (!m_session.handleDeferClose(discard, m_editingName, m_discardRequested))
    return;
  auto* pending = new DeferredWindowCall{this, m_alive, m_session.generation(), m_model.m_path};
  g_idle_add(
      [](gpointer data) -> gboolean {
        std::unique_ptr<DeferredWindowCall> request(static_cast<DeferredWindowCall*>(data));
        const auto alive = request->alive.lock();
        if (alive
            && *alive
            && request->generation == request->window->m_session.generation()
            && (request->path.empty() || request->path == request->window->m_model.m_path))
          request->window->close();
        return G_SOURCE_REMOVE;
      },
      pending
  );
}

void PropertiesWindow::createTabScroll() {
  auto scroll = std::make_unique<ScrollView>();
  scroll->setFillHeight(true);
  scroll->setFlexGrow(1.0F);
  m_scroll = scroll.get();
  m_body = scroll->content();
  m_body->setDirection(FlexDirection::Vertical);
  m_body->setAlign(FlexAlign::Stretch);
  if (m_tab == 0) {
    // Preserve the top spacing without reserving scrollable space after the final row.
    m_body->setPadding(8.0F + scroll->viewportPaddingV(), 2.0F, 0.0F, 2.0F);
    scroll->setViewportPaddingV(0.0F);
  } else {
    m_body->setPadding(8.0F, 2.0F);
  }
  m_tabViewport->addChild(std::move(scroll));
}

void PropertiesWindow::positionTabTransition() {
  constexpr float slideDistance = 24.0F;
  constexpr float underlineHeight = 2.0F;
  // The input handler can queue another tab before its content is rebuilt.
  const auto* button = m_tabButtons[static_cast<std::size_t>(m_renderedTab)];
  const auto* label = button->label();
  const float targetX = button->x() + label->x();
  m_tabUnderline->setPosition(
      std::lerp(m_underlineStartX, targetX, m_tabProgress),
      button->y() + button->height() - underlineHeight
  );
  m_tabUnderline->setFrameSize(
      std::lerp(m_underlineStartWidth, label->width(), m_tabProgress),
      underlineHeight
  );
  if (m_outgoingScroll) {
    m_outgoingScroll->setPosition(-m_slideDirection * slideDistance * m_tabProgress, 0.0F);
    m_outgoingScroll->setOpacity(1.0F - m_tabProgress);
  }
  m_scroll->setPosition(m_slideDirection * slideDistance * (1.0F - m_tabProgress), 0.0F);
  m_scroll->setOpacity(m_tabProgress);
}

filemanager::PropertiesTabCallbacks PropertiesWindow::tabCallbacks() {
  return filemanager::PropertiesTabCallbacks{
      .copyText = m_copyText,
      .markDirtyAndRequestLayout =
          [this] {
            m_contentDirty = true;
            if (m_surface)
              m_surface->requestLayout();
          },
      .updateFooter = [this] { updateFooter(); },
      .updatePermissionControls = [this] { updatePermissionControls(); },
      .confirmRename = [this] { m_session.confirmRename(); },
      .cancelNameEdit = [this] { cancelNameEdit(); },
      .clearDiscardRequested = [this] { m_discardRequested = false; },
      .onStartRename =
          [this] {
            if (!m_model.m_itemAvailable || m_session.applying() || m_session.refreshing())
              return;
            m_wayland.stopKeyRepeat();
            m_editingName = m_focusNameEditor = true;
            m_contentDirty = true;
            if (m_surface)
              m_surface->requestLayout();
          },
      .onChooseApplication = [this](Button* anchor) { chooseApplication(anchor); },
      .onRefreshSize =
          [this] {
            if (!m_scanner.scanning()) {
              m_model.m_folderDetailsExpanded = false;
              if (m_model.m_multipleSelection) {
                m_scanner.ensureSelectionSize(
                    m_model.m_path,
                    m_model.m_selectionPaths,
                    m_model.m_selectionPermissionItems,
                    m_model.m_selectionSameFilesystem,
                    m_model.m_selectionFilesystemDevice,
                    m_session.generation()
                );
              } else {
                m_scanner.cancel();
                m_scanner.ensureFolderSize(
                    {m_model.m_path, m_model.m_device, m_model.m_inode},
                    m_session.generation()
                );
              }
            }
          },
      .onStopSize = [this] { m_scanner.requestStop(); },
      .onRequestExtendedMetadata = [this] { m_session.requestExtendedMetadata(m_tab); },
  };
}

void PropertiesWindow::requestThumbnailUpdate() {
  if (m_surface)
    m_surface->requestLayout();
}

void PropertiesWindow::updateHeaderThumbnail(Renderer& renderer) {
  if (!m_tabWidgets.headerThumbnail || !m_tabWidgets.icon)
    return;
  std::vector<std::string> paths;
  if (!m_session.hasAdministratorTab()
      && m_model.m_metadataEntry
      && filemanager::SearchThumbnails::eligible(*m_model.m_metadataEntry)) {
    const auto& entry = *m_model.m_metadataEntry;
    const auto limit = static_cast<std::uintmax_t>(m_settings.thumbnailMaxFileMiB()) * 1024 * 1024;
    if (entry.size <= limit || entry.type.starts_with("audio/") || entry.type.starts_with("video/"))
      paths.push_back(entry.absPath.string());
  }
  m_propertyThumbnail
      .updateVisible(paths, ThumbnailService::kDefaultTargetPx, m_settings.thumbnailPolicy());
  const auto handle = paths.empty() ? TextureHandle{} : m_propertyThumbnail.peek(paths.front());
  if (m_tabWidgets.headerThumbnail->textureId() != handle.id)
    m_tabWidgets.headerThumbnail->setExternalTexture(renderer, handle);
  const bool show = handle.valid();
  m_tabWidgets.headerThumbnail->setVisible(show);
  m_tabWidgets.headerThumbnail->setParticipatesInLayout(show);
  m_tabWidgets.icon->setVisible(!show);
  m_tabWidgets.icon->setParticipatesInLayout(!show);
}

void PropertiesWindow::refreshExtendedMetadata() { m_session.refreshExtendedMetadata(m_tab); }

void PropertiesWindow::rebuildTab() {
  if (m_copyMenu)
    m_copyMenu->close();
  ++m_copyTargetRevision;
  m_tabWidgets.reset();
  auto focus = m_input.captureTabFocus();
  m_input.setFocus(nullptr);
  if (m_tooltipOwned)
    TooltipManager::instance().forceDestroy();
  m_tooltipOwned = false;
  if (m_dropdown)
    m_dropdown->closeSelectDropdown();
  if (m_renderedTab >= 0 && m_renderedTab != m_tab) {
    m_input.pointerLeave();
    m_animations.cancel(m_tabAnimation);
    if (m_outgoingScroll)
      m_tabViewport->removeChild(m_outgoingScroll);
    m_outgoingScroll = m_scroll;
    const float scrollOffset = m_scroll->scrollOffset();
    m_outgoingScroll->setScrollOffset(scrollOffset);
    m_outgoingScroll->setParticipatesInLayout(false);
    m_outgoingScroll->setHitTestVisible(false);
    m_outgoingScroll->setExcludeSubtreeFromTabOrder(true);
    m_slideDirection = m_tab > m_renderedTab ? 1.0F : -1.0F;
    m_underlineStartX = m_tabUnderline->x();
    m_underlineStartWidth = m_tabUnderline->width();

    createTabScroll();
    m_scroll->requestScrollToOffset(scrollOffset);
    m_tabProgress = 0.0F;
    m_tabAnimation = m_animations.animate(
        0.0F,
        1.0F,
        200.0F,
        Easing::EaseOutCubic,
        [this](float progress) {
          m_tabProgress = progress;
          positionTabTransition();
        },
        [this] {
          m_tabAnimation = 0;
          // Destroy the old view during prepareFrame with this surface's renderer current.
          m_surface->requestLayout();
        },
        this
    );
  }
  while (!m_body->children().empty())
    m_body->removeChild(m_body->children().back().get());

  m_body->setGap(m_tab == 0 ? 8.0F : 12.0F);
  const filemanager::PropertiesTabState tabState{
      .editingName = m_editingName,
      .applying = m_session.applying(),
      .refreshing = m_session.refreshing(),
      .choicesLoading = m_session.choicesLoading(),
      .folderScanning = m_scanner.scanning(),
      .folderResult = m_scanner.result(),
      .extendedMetadata = m_session.extendedMetadata(),
      .settings = m_settings,
  };
  const auto callbacks = tabCallbacks();
  if (m_model.m_loading) {
    m_body->addChild(
        filemanager::PropertiesTabBuilder::makePropertyLabel("Reading item metadata…", true)
    );
  } else if (m_tab == 0) {
    filemanager::PropertiesTabBuilder::buildGeneralTab(
        *m_body,
        m_model,
        tabState,
        m_tabWidgets,
        callbacks
    );
  } else if (m_tab == 1) {
    filemanager::PropertiesTabBuilder::buildPermissionsTab(
        *m_body,
        m_model,
        tabState,
        m_tabWidgets,
        callbacks
    );
  } else if (m_tab == 2) {
    filemanager::PropertiesTabBuilder::buildDetailsTab(*m_body, m_model, m_tabWidgets, callbacks);
  } else {
    filemanager::PropertiesTabBuilder::buildMetadataTab(
        *m_body,
        m_model,
        tabState,
        m_tabWidgets,
        callbacks
    );
  }
  updatePermissionControls();
  if (m_tabWidgets.sizeSpinner) {
    m_tabWidgets.sizeSpinner->setAnimationManager(&m_animations);
    m_tabWidgets.sizeSpinner->start();
  }
  m_renderedTab = m_tab;
  m_contentDirty = false;
  m_input.restoreTabFocus(std::move(focus));
  if (std::exchange(m_focusNameEditor, false) && m_tabWidgets.nameInput) {
    m_input.setFocus(m_tabWidgets.nameInput->inputArea());
    m_scroll->requestScrollIntoView(m_tabWidgets.nameInput);
  } else if (
      m_input.focusedArea() == nullptr
      && m_tab >= 0
      && m_tab < static_cast<int>(m_tabButtons.size())
      && m_tabButtons[static_cast<std::size_t>(m_tab)]
  ) {
    m_input.setFocus(m_tabButtons[static_cast<std::size_t>(m_tab)]->inputArea());
  }
}

void PropertiesWindow::prepareFrame(bool, bool needsLayout) {
  if (!m_surface || !m_surface->width() || !m_surface->height())
    return;
  m_renderer.makeCurrent(m_surface->renderTarget());
  auto& renderer = m_surface->renderTarget().renderer();
  (void)m_thumbnails.uploadPending(renderer.textureManager());
  if (!m_root) {
    m_dropdown = std::make_unique<SelectDropdownPopup>(m_wayland, m_renderer);
    m_dropdown->setHighlightOnOpen(false);
    m_dropdown->setParent(
        m_surface->xdgSurface(),
        m_surface->wlSurface(),
        m_wayland.outputForSurface(m_surface->wlSurface())
    );
    m_copyMenu = std::make_unique<ContextMenuPopup>(m_wayland, m_renderer);
    m_copyMenu->setHighlightOnOpen(false);
    m_root = std::make_unique<Flex>();
    m_root->setPopupContext(m_dropdown.get());
    m_root->setDirection(FlexDirection::Vertical);
    m_root->setAlign(FlexAlign::Stretch);
    m_root->setGap(10);
    m_root->setPadding(18);
    m_root->setFill(colorSpecFromRole(
        ColorRole::SurfaceContainerLow,
        detachedPanelBackgroundOpacityForTransparencyMode(m_settings.transparencyMode())
    ));
    m_root->setRadius(Style::scaledRadiusMd(1.0F));
    m_root->clearBorder();
    m_root->setClipChildren(true);
    m_cornerArtwork.attach(*m_root);

    auto header = std::make_unique<Flex>();
    header->setDirection(FlexDirection::Vertical);
    header->setAlign(FlexAlign::Stretch);
    header->setGap(4.0F);
    auto tabs = std::make_unique<Flex>();
    tabs->setDirection(FlexDirection::Horizontal);
    tabs->setGap(8);
    const char* names[] = {"General", "Permissions", "Details", "Metadata"};
    for (int i = 0; i < static_cast<int>(m_tabButtons.size()); ++i) {
      auto tab = std::make_unique<Button>();
      tab->setText(names[i]);
      tab->setVisible(true);
      if (i == kMetadataTab && !m_session.metadataTabAvailable()) {
        tab->setEnabled(false);
        tab->setOpacity(0.5F);
      }
      tab->setControlHeight(Style::controlHeightSm);
      tab->setVariant(ButtonVariant::Tab);
      tab->useForegroundHover();
      tab->setFocusHighlightEnabled(false);
      tab->inputArea()->setTabFocusKey("properties-tab-" + std::to_string(i));
      m_tabButtons[static_cast<std::size_t>(i)] = tab.get();
      tab->setOnClick([this, i] {
        if (m_tab == i || (i == kMetadataTab && !m_session.metadataTabAvailable()))
          return;
        m_tab = i;
        m_contentDirty = true;
        m_surface->requestLayout();
      });
      tabs->addChild(std::move(tab));
    }
    auto dragSpace = std::make_unique<Flex>();
    dragSpace->setFlexGrow(1.0F);
    tabs->addChild(std::move(dragSpace));
    auto headerClose = std::make_unique<Button>();
    headerClose->useDialogCloseAction();
    headerClose->setTooltip("Close Properties");
    headerClose->setOnClick([this] { deferClose(); });
    tabs->addChild(std::move(headerClose));
    auto underline = std::make_unique<Box>();
    underline->setFill(colorSpecFromRole(ColorRole::Primary));
    underline->setRadius(1.0F);
    underline->setHitTestVisible(false);
    underline->setParticipatesInLayout(false);
    underline->setZIndex(1);
    m_tabUnderline = underline.get();
    tabs->addChild(std::move(underline));
    header->addChild(std::move(tabs));
    header->addChild(std::make_unique<Separator>());
    m_root->addChild(std::move(header));
    auto tabViewport = std::make_unique<Flex>();
    tabViewport->setDirection(FlexDirection::Vertical);
    tabViewport->setAlign(FlexAlign::Stretch);
    tabViewport->setFlexGrow(1.0F);
    tabViewport->setClipChildren(true);
    m_tabViewport = tabViewport.get();
    createTabScroll();
    m_root->addChild(std::move(tabViewport));
    auto footerSeparator = std::make_unique<Separator>();
    m_footerSeparator = m_root->addChild(std::move(footerSeparator));
    auto footer = std::make_unique<Flex>();
    footer->setDirection(FlexDirection::Horizontal);
    footer->setJustify(FlexJustify::End);
    footer->setAlign(FlexAlign::Center);
    footer->setGap(8.0F);
    auto footerStatus = std::make_unique<Label>();
    footerStatus->setFontSize(Style::fontSizeBody * 0.85F);
    footerStatus->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
    footerStatus->setFlexGrow(1.0F);
    footerStatus->setMaxLines(1);
    footerStatus->setEllipsize(TextEllipsize::End);
    m_footerStatus = footerStatus.get();
    footer->addChild(std::move(footerStatus));
    auto footerActions = std::make_unique<JoinedActionRow>();
    auto cancel = std::make_unique<Button>();
    cancel->setOnClick([this] {
      if (m_editingName
          && m_model.m_nameDraft == m_model.m_path.filename().string()
          && !m_model.permissionsPending())
        cancelNameEdit();
      else
        deferClose(m_discardRequested);
    });
    m_cancelButton = footerActions->addAction(std::move(cancel));
    auto primary = std::make_unique<Button>();
    primary->setOnClick([this] {
      if (m_footerApplies)
        m_session.applyPendingChanges();
      else
        deferClose(m_discardRequested);
    });
    m_primaryFooterButton =
        footerActions->addAction(std::move(primary), JoinedActionRow::Action::Primary);
    footer->addChild(std::move(footerActions));
    updateFooter();
    m_root->addChild(std::move(footer));
    const std::array<std::uint32_t, 8> edges{
        XDG_TOPLEVEL_RESIZE_EDGE_TOP,
        XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM,
        XDG_TOPLEVEL_RESIZE_EDGE_LEFT,
        XDG_TOPLEVEL_RESIZE_EDGE_RIGHT,
        XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT,
        XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT,
        XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT,
        XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT
    };
    const std::array<std::uint32_t, 8> cursors{
        WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE,
        WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE,
        WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE,
        WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE,
        WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE,
        WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE,
        WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE,
        WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE
    };
    for (std::size_t i = 0; i < edges.size(); ++i) {
      auto edge = std::make_unique<InputArea>();
      edge->setParticipatesInLayout(false);
      edge->setAcceptedButtons(InputArea::buttonMask(BTN_LEFT));
      edge->setCursorShape(cursors[i]);
      edge->setOnPress([this, side = edges[i]](const InputArea::PointerData& data) {
        if (data.pressed && m_surface)
          xdg_toplevel_resize(m_surface->xdgToplevel(), m_wayland.seat(), data.serial, side);
      });
      m_resizeEdges[i] = edge.get();
      m_root->addChild(std::move(edge));
    }
    m_input.setTextInputContext(m_surface->wlSurface(), m_wayland.textInputService());
    m_input.setFocusChangeCallback([](InputArea*, InputArea* next) {
      if (next == nullptr)
        return;
      if (auto* scroll = findEnclosingScrollView(next))
        scrollNodeIntoScrollView(*scroll, nullptr, *next, Style::spaceSm);
    });
    m_input.setSceneRoot(m_root.get());
    m_input.setFocus(m_tabButtons[0]->inputArea());
    m_input.setCursorShapeCallback([this](std::uint32_t serial, std::uint32_t shape) {
      m_wayland.setCursorShape(serial, shape);
    });
    m_input.setHoverChangeCallback([this](InputArea*, InputArea* next) {
      if (!m_surface)
        return;
      if (m_tooltipOwned)
        TooltipManager::instance().forceDestroy();
      m_tooltipOwned = next && next->hasTooltip();
      if (m_tooltipOwned)
        TooltipManager::instance().onHoverChange(
            next,
            m_surface->xdgSurface(),
            m_wayland.outputForSurface(m_surface->wlSurface())
        );
    });
    m_root->setAnimationManager(&m_animations);
    m_surface->setSceneRoot(m_root.get());
    needsLayout = true;
  }
  if (m_contentDirty || m_renderedTab != m_tab)
    rebuildTab();
  updateHeaderThumbnail(renderer);
  if (!m_tabWidgets.headerThumbnail)
    m_propertyThumbnail.releaseRetired();
  if (needsLayout || m_root->layoutDirty()) {
    UiPhaseScope phase(UiPhase::Layout);
    if (m_outgoingScroll && m_tabProgress >= 1.0F) {
      m_tabViewport->removeChild(m_outgoingScroll);
      m_outgoingScroll = nullptr;
    }
    const auto w = static_cast<float>(m_surface->width()),
               h = static_cast<float>(m_surface->height());
    if (m_tabWidgets.filenameLabel)
      m_tabWidgets.filenameLabel->setMaxWidth(std::max(1.0F, w - 160.0F));
    m_root->setSize(w, h);
    m_root->layout(renderer);
    positionTabTransition();
    m_cornerArtwork.layout(renderer, *m_root, m_footerSeparator->y());
    const std::array<LayoutRect, 8> bounds{
        {{10, 0, w - 20, 5},
         {10, h - 5, w - 20, 5},
         {0, 10, 5, h - 20},
         {w - 5, 10, 5, h - 20},
         {0, 0, 10, 10},
         {w - 10, 0, 10, 10},
         {0, h - 10, 10, 10},
         {w - 10, h - 10, 10, 10}}
    };
    for (std::size_t i = 0; i < bounds.size(); ++i) {
      m_resizeEdges[i]->setPosition(bounds[i].x, bounds[i].y);
      m_resizeEdges[i]->setSize(bounds[i].width, bounds[i].height);
      m_resizeEdges[i]->layout(renderer);
    }
  }
}

void PropertiesWindow::handleKeyboard(const KeyboardEvent& event) {
  if (m_copyMenu && m_copyMenu->isOpen()) {
    m_copyMenu->onKeyboardEvent(event);
    return;
  }
  if (m_dropdown && m_dropdown->isSelectDropdownOpen()) {
    m_dropdown->onKeyboardEvent(event);
    return;
  }
  if (!m_surface || m_wayland.lastKeyboardSurface() != m_surface->wlSurface())
    return;
  handleKeyForRoot(event);
}

void PropertiesWindow::handleKeyForRoot(const KeyboardEvent& event) {
  if (!event.pressed) {
    m_input.keyEvent(event.sym, event.utf32, event.modifiers, false, event.preedit, false);
    return;
  }
  if (event.preedit) {
    if (!event.repeat)
      m_input.keyEvent(event.sym, event.utf32, event.modifiers, true, true, false);
    return;
  }
  const bool renamingFocused = m_tabWidgets.nameInput != nullptr
      && m_input.focusedArea() == m_tabWidgets.nameInput->inputArea();
  if (renamingFocused) {
    if (!event.repeat
        && event.modifiers == 0U
        && (event.sym == XKB_KEY_Return || event.sym == XKB_KEY_KP_Enter)) {
      m_wayland.stopKeyRepeat();
      m_session.confirmRename();
      return;
    }
    if (!event.repeat
        && event.modifiers == 0U
        && event.sym == XKB_KEY_Escape
        && !m_session.applying()) {
      cancelNameEdit();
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
    return;
  }
  if (!event.repeat && event.modifiers == 0U && event.sym == XKB_KEY_Escape) {
    if (m_discardRequested) {
      m_discardRequested = false;
      updateFooter();
      if (m_surface)
        m_surface->requestLayout();
      return;
    }
    deferClose();
    return;
  }
  if (!event.repeat
      && !m_editingName
      && event.modifiers == KeyMod::Ctrl
      && (event.sym == XKB_KEY_w || event.sym == XKB_KEY_W)) {
    deferClose();
    return;
  }
  if (!event.repeat
      && event.modifiers == 0U
      && event.sym == XKB_KEY_F2
      && m_tab == 0
      && !m_editingName
      && m_model.m_itemAvailable
      && !m_session.applying()
      && !m_session.refreshing()
      && !m_model.m_volumeOnly) {
    const auto identity =
        std::ranges::find(m_model.m_general, PropertySectionId::Identity, &Section::id);
    if (identity != m_model.m_general.end()) {
      const auto name = std::ranges::find(identity->rows, PropertyRowId::Name, &PropertyRow::id);
      if (name != identity->rows.end()
          && filemanager::propertyNamePresentation(
                 m_model.m_path == m_model.m_path.root_path(),
                 name->value
          )
                 .editable) {
        m_wayland.stopKeyRepeat();
        m_editingName = m_focusNameEditor = true;
        m_contentDirty = true;
        if (m_surface)
          m_surface->requestLayout();
        return;
      }
    }
  }
  const auto switchTab = [this](int delta, bool focusButton) {
    const int nextTab = m_session.adjacentTab(m_tab, static_cast<int>(m_tabButtons.size()), delta);
    if (nextTab != m_tab) {
      m_tab = nextTab;
      m_contentDirty = true;
      if (m_surface)
        m_surface->requestLayout();
    }
    if (focusButton && m_tabButtons[static_cast<std::size_t>(nextTab)] != nullptr)
      m_input.setFocus(m_tabButtons[static_cast<std::size_t>(nextTab)]->inputArea());
  };
  if (!event.repeat
      && (event.modifiers == KeyMod::Ctrl
          && (event.sym == XKB_KEY_Tab || event.sym == XKB_KEY_Page_Down))) {
    switchTab(1, false);
    return;
  }
  if (!event.repeat
      && ((event.modifiers == (KeyMod::Ctrl | KeyMod::Shift)
           && (event.sym == XKB_KEY_Tab || event.sym == XKB_KEY_ISO_Left_Tab))
          || (event.modifiers == KeyMod::Ctrl
              && (event.sym == XKB_KEY_ISO_Left_Tab || event.sym == XKB_KEY_Page_Up)))) {
    switchTab(-1, false);
    return;
  }
  if (event.modifiers == 0U && (event.sym == XKB_KEY_Left || event.sym == XKB_KEY_Right)) {
    const auto* focused = m_input.focusedArea();
    for (int i = 0; i < static_cast<int>(m_tabButtons.size()); ++i) {
      if (m_tabButtons[static_cast<std::size_t>(i)] != nullptr
          && focused == m_tabButtons[static_cast<std::size_t>(i)]->inputArea()) {
        if (!event.repeat)
          switchTab(event.sym == XKB_KEY_Right ? 1 : -1, true);
        return;
      }
    }
  }
  m_input.keyEvent(
      event.sym,
      event.utf32,
      event.modifiers,
      event.pressed,
      event.preedit,
      event.repeat
  );
}

void PropertiesWindow::handlePointer(const PointerEvent& event) {
  if (m_copyMenu && m_copyMenu->isOpen()) {
    if (m_copyMenu->ownsSurface(event.surface)) {
      m_copyMenu->onPointerEvent(event);
      return;
    }
    if (event.surface == wlSurface()) {
      m_copyMenu->onPointerEvent(event);
      return;
    }
  }
  if (m_dropdown
      && m_dropdown->isSelectDropdownOpen()
      && event.surface != m_dropdown->wlSurface()
      && event.type == PointerEvent::Type::Button
      && event.pressed) {
    m_dropdown->closeSelectDropdown();
    return;
  }
  if (m_dropdown && m_dropdown->onPointerEvent(event))
    return;
  if (!m_surface || event.surface != m_surface->wlSurface())
    return;
  if (event.type == PointerEvent::Type::Enter || event.type == PointerEvent::Type::Motion)
    TooltipManager::instance().setPointerPosition(
        static_cast<float>(event.sx),
        static_cast<float>(event.sy)
    );
  if ((event.type == PointerEvent::Type::Axis || event.type == PointerEvent::Type::Leave)
      && m_tooltipOwned) {
    TooltipManager::instance().forceDestroy();
    m_tooltipOwned = false;
  }
  switch (event.type) {
  case PointerEvent::Type::Enter:
    m_input.pointerEnter(static_cast<float>(event.sx), static_cast<float>(event.sy), event.serial);
    break;
  case PointerEvent::Type::Leave:
    m_input.pointerLeave();
    break;
  case PointerEvent::Type::Motion:
    m_input.pointerMotion(static_cast<float>(event.sx), static_cast<float>(event.sy), event.serial);
    break;
  case PointerEvent::Type::Button:
    if (event.button == BTN_LEFT) {
      if (event.pressed) {
        auto* area =
            m_input.inputAreaAt(static_cast<float>(event.sx), static_cast<float>(event.sy));
        m_cancelNameOnRelease = m_editingName
            && m_tabWidgets.nameInput
            && !m_session.applying()
            && area != m_tabWidgets.nameInput->inputArea()
            && area != m_primaryFooterButton->inputArea()
            && area != m_cancelButton->inputArea();
      } else if (
          std::exchange(m_cancelNameOnRelease, false) && m_editingName && !m_session.applying()
      ) {
        // Leave the pressed control in place until the dispatcher delivers its release.
        cancelNameEdit();
      }
    }
    if (event.pressed && event.button == BTN_RIGHT) {
      auto* area = m_input.inputAreaAt(static_cast<float>(event.sx), static_cast<float>(event.sy));
      const auto found = m_tabWidgets.readOnlyInputs.find(area);
      if (found != m_tabWidgets.readOnlyInputs.end()) {
        m_input.pointerLeave();
        if (m_tooltipOwned)
          TooltipManager::instance().forceDestroy();
        m_tooltipOwned = false;
        if (m_dropdown && m_dropdown->isSelectDropdownOpen())
          m_dropdown->closeSelectDropdown();
        auto* output = m_wayland.outputForSurface(m_surface->wlSurface());
        const auto revision = ++m_copyTargetRevision;
        const std::weak_ptr<bool> alive = m_alive;
        ContextMenuControlEntry copyEntry{
            .id = 1,
            .label = "Copy",
            .enabled = found->second->hasTextSelection(),
            .shortcut = "Ctrl+C"
        };
        m_copyMenu->setOnActivate(
            [input = found->second, revision, alive, this](const ContextMenuControlEntry& entry) {
              const auto token = alive.lock();
              if (token && *token && revision == m_copyTargetRevision && entry.id == 1)
                (void)input->copySelectedText();
            }
        );
        m_copyMenu->open(
            ContextMenuPopupRequest{
                .entries = {std::move(copyEntry)},
                .anchor =
                    PopupAnchorRect{
                        .x = static_cast<std::int32_t>(event.sx),
                        .y = static_cast<std::int32_t>(event.sy),
                        .width = 1,
                        .height = 1
                    },
                .parent =
                    PopupSurfaceParent{.xdgSurface = m_surface->xdgSurface(), .output = output},
                .pointerParentSurface = m_surface->wlSurface(),
                .inputSerial = event.serial,
            }
        );
        return;
      }
    }
    if (event.pressed
        && event.button == BTN_LEFT
        && event.sy < 52.0
        && m_input.inputAreaAt(static_cast<float>(event.sx), static_cast<float>(event.sy))
            == nullptr) {
      if (m_cancelNameOnRelease)
        cancelNameEdit();
      m_surface->beginMove(event.serial);
      break;
    }
    m_input.pointerButton(
        static_cast<float>(event.sx),
        static_cast<float>(event.sy),
        event.button,
        event.pressed,
        event.serial,
        event.time,
        false
    );
    break;
  case PointerEvent::Type::Axis:
    m_input.pointerAxis(
        static_cast<float>(event.sx),
        static_cast<float>(event.sy),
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
}

void PropertiesWindow::refreshDisplayFormatting() {
  if (!isOpen())
    return;
  if (m_model.refreshDisplayFormatting(m_scanner.complete(), m_scanner.result(), m_settings)) {
    m_contentDirty = true;
    if (m_surface)
      m_surface->requestLayout();
  }
}

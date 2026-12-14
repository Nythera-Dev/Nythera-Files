#include "filemanager/window/status_bar_controller.h"

#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/interaction/pattern_selection_bar.h"
#include "filemanager/network/network_discovery_controller.h"
#include "filemanager/operations/file_operation_manager.h"
#include "filemanager/operations/job_view_reporter.h"
#include "filemanager/search/search_bar_controller.h"
#include "filemanager/ui/byte_size_format.h"
#include "filemanager/window/files_window_chrome.h"
#include "filemanager/workspace/browser_tab.h"
#include "render/scene/node.h"
#include "ui/controls/flex.h"
#include "ui/controls/glyph.h"
#include "ui/controls/label.h"
#include "ui/controls/progress_bar.h"
#include "ui/dialogs/file_artwork.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "wayland/toplevel_surface.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <ranges>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace filemanager {
  namespace {
    constexpr float kStatusMinHeight = 30.0F;
    constexpr float kStatusMaxHeight = 76.0F;

    std::string formatBytes(std::uint64_t bytes, SizeFormat units) {
      const auto size = compactByteSize(bytes, units);
      std::ostringstream out;
      out
          << std::fixed
          << std::setprecision(size.value == std::round(size.value) ? 0 : 1)
          << size.value;
      return out.str() + " " + std::string(size.unit);
    }
  } // namespace

  std::string StatusBarController::formatCount(std::size_t count) {
    static const auto locale = [] {
      try {
        return std::locale("");
      } catch (const std::runtime_error&) {
        return std::locale::classic();
      }
    }();
    return std::format(locale, "{:L}", count);
  }

  StatusBarController::StatusBarController(
      FileManagerSettings& settings,
      FilesRuntimeState& runtimeState,
      FileOperationManager& operations,
      NetworkDiscoveryController& networkDiscovery,
      SearchBarController& searchBar,
      Callbacks callbacks
  )
      : m_settings(settings),
        m_runtimeState(runtimeState),
        m_operations(operations),
        m_networkDiscovery(networkDiscovery),
        m_searchBar(searchBar),
        m_callbacks(std::move(callbacks)),
        m_statusSelectionSize([this] { updateStatusBar(); }) {}

  void StatusBarController::setStatus(std::string text) {
    m_statusMessage = std::move(text);
    m_statusMessageUntil = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    updateStatusBar();
    m_statusMessageTimer.stop();
    if (!m_statusMessage.empty())
      m_statusMessageTimer.start(std::chrono::seconds(5), [this] {
        m_statusMessage.clear();
        updateStatusBar();
        if (auto* surface = m_callbacks.surface())
          surface->requestRedraw();
      });
  }

  void StatusBarController::restoreStatusMessage(std::string text) {
    m_statusMessageTimer.stop();
    m_statusMessage = std::move(text);
    m_statusMessageUntil = m_statusMessage.empty()
        ? std::chrono::steady_clock::time_point{}
        : std::chrono::steady_clock::now() + std::chrono::seconds(5);
  }

  void StatusBarController::updateStatusBar() {
    if (!m_statusLabel || !m_callbacks.activeTab)
      return;
    auto& tab = m_callbacks.activeTab();
    const auto& session = tab.session;
    const bool browsingNetwork = session.browsingNetwork();
    const auto& network = m_networkDiscovery.snapshot();
    if (m_networkCoverageLabel) {
      std::string_view notice;
      if (browsingNetwork && m_networkDiscovery.hasSnapshot()) {
        if (!network.nmapAvailable && !network.avahiAvailable)
          notice = "Reduced scan coverage · Nmap and Avahi missing";
        else if (!network.nmapAvailable)
          notice = "Reduced scan coverage · Nmap missing";
        else if (!network.avahiAvailable)
          notice = "Reduced scan coverage · Avahi missing";
      }
      m_networkCoverageLabel->setText(notice);
      m_networkCoverageLabel->setVisible(!notice.empty());
      m_networkCoverageLabel->setParticipatesInLayout(!notice.empty());
    }
    if (tab.displayedViewState().columnMode) {
      if (auto* surface = m_callbacks.surface())
        surface->requestLayout();
    }
    const bool virtualSelection = session.browsingArchive() || session.browsingTrash();
    if (virtualSelection || !tab.hasSelection())
      m_statusSelectionSize.reset();
    else
      m_statusSelectionSize.update(tab.id, tab.selectedPaths());
    if (m_callbacks.syncSelectionDependencyHint)
      m_callbacks.syncSelectionDependencyHint();

    using Kind = FileOperationManager::Kind;
    std::vector<const FileOperationManager::Operation*> activeTransfers;
    for (const auto& op : m_operations.operations()) {
      if (op.finished)
        continue;
      if (op.kind == Kind::Copy
          || op.kind == Kind::Duplicate
          || op.kind == Kind::Move
          || op.kind == Kind::Compress
          || op.kind == Kind::Extract
          || op.kind == Kind::TrashToHome)
        activeTransfers.push_back(&op);
    }
    const bool showTransfer = !activeTransfers.empty() && m_transferStatusRow != nullptr;
    if (m_statusSummary) {
      m_statusSummary->setVisible(!showTransfer);
      m_statusSummary->setParticipatesInLayout(!showTransfer);
    }
    if (m_transferStatusRow) {
      m_transferStatusRow->setVisible(showTransfer);
      m_transferStatusRow->setParticipatesInLayout(showTransfer);
    }
    if (!showTransfer)
      m_transferStatusThrottle = {};
    if (showTransfer) {
      const bool anyVerifying =
          std::ranges::any_of(activeTransfers, [](const auto* op) { return op->verifying; });
      const Kind firstKind = activeTransfers.front()->kind;
      const bool sameKind = std::ranges::all_of(activeTransfers, [firstKind](const auto* op) {
        return op->kind == firstKind;
      });
      std::string glyph = "copy";
      std::string opLabel = "Transferring";
      if (anyVerifying) {
        glyph = "shield-check";
        opLabel = "Verifying";
      } else if (!sameKind) {
        glyph = "copy";
        opLabel = std::to_string(activeTransfers.size()) + " transfers";
      } else {
        switch (firstKind) {
        case Kind::Copy:
          glyph = "copy";
          opLabel = "Copying";
          break;
        case Kind::Duplicate:
          glyph = "files";
          opLabel = "Duplicating";
          break;
        case Kind::Move:
          glyph = "arrows-move";
          opLabel = "Moving";
          break;
        case Kind::Compress:
        case Kind::Extract:
          glyph = "archive";
          opLabel = firstKind == Kind::Compress ? "Compressing" : "Extracting";
          break;
        case Kind::TrashToHome:
          glyph = "trash";
          opLabel = "Moving to Wastebin";
          break;
        default:
          break;
        }
        if (activeTransfers.size() > 1)
          opLabel += " (" + std::to_string(activeTransfers.size()) + ")";
      }

      std::uint64_t processedBytes = 0;
      std::uint64_t totalBytes = 0;
      std::uint64_t speed = 0;
      double fractionSum = 0.0;
      std::size_t pausedCount = 0;
      std::size_t queuedCount = 0;
      for (const auto* op : activeTransfers) {
        if (op->paused)
          ++pausedCount;
        if (op->status == "Queued")
          ++queuedCount;
        if (op->verifying) {
          processedBytes += op->verificationBytes;
          totalBytes += op->verificationTotal;
          fractionSum += op->verificationTotal > 0
              ? std::clamp(
                    static_cast<double>(op->verificationBytes)
                        / static_cast<double>(op->verificationTotal),
                    0.0,
                    1.0
                )
              : 0.0;
        } else {
          processedBytes += op->processedBytes;
          totalBytes += op->totalBytes;
          speed += op->displaySpeedBytesPerSecond > 0 ? op->displaySpeedBytesPerSecond
                                                      : op->speedBytesPerSecond;
          fractionSum += op->totalBytes > 0
              ? std::clamp(
                    static_cast<double>(op->processedBytes) / static_cast<double>(op->totalBytes),
                    0.0,
                    1.0
                )
              : std::clamp(op->fraction, 0.0, 1.0);
        }
      }
      const auto now = std::chrono::steady_clock::now();
      const bool immediate = !m_transferStatusThrottle.active
          || m_transferStatusThrottle.count != activeTransfers.size()
          || m_transferStatusThrottle.anyVerifying != anyVerifying
          || m_transferStatusThrottle.pausedCount != pausedCount
          || m_transferStatusThrottle.queuedCount != queuedCount
          || m_transferStatusThrottle.opLabel != opLabel
          || now - m_transferStatusThrottle.lastUpdated >= JobViewReporter::kDisplayUpdateInterval;
      if (!immediate)
        return;
      m_transferStatusThrottle = {
          .active = true,
          .count = activeTransfers.size(),
          .anyVerifying = anyVerifying,
          .pausedCount = pausedCount,
          .queuedCount = queuedCount,
          .opLabel = opLabel,
          .lastUpdated = now,
      };
      const bool allPaused = pausedCount == activeTransfers.size();
      const bool allQueued = queuedCount == activeTransfers.size();
      const double fraction = totalBytes > 0
          ? std::clamp(
                static_cast<double>(processedBytes) / static_cast<double>(totalBytes),
                0.0,
                1.0
            )
          : std::clamp(fractionSum / static_cast<double>(activeTransfers.size()), 0.0, 1.0);
      if (m_transferStatusIcon)
        m_transferStatusIcon->setGlyph(glyph);
      if (m_transferStatusOpLabel)
        m_transferStatusOpLabel->setText(opLabel);
      if (m_transferStatusProgress)
        m_transferStatusProgress->setProgress(static_cast<float>(fraction));
      if (m_transferStatusPercentLabel)
        m_transferStatusPercentLabel->setText(
            std::to_string(static_cast<unsigned>(std::lround(fraction * 100.0))) + "%"
        );
      if (m_transferStatusBytesLabel) {
        std::string bytesText;
        if (totalBytes > 0)
          bytesText = formatBytes(processedBytes, m_settings.sizeFormat())
              + " / "
              + formatBytes(totalBytes, m_settings.sizeFormat());
        else if (processedBytes > 0)
          bytesText = formatBytes(processedBytes, m_settings.sizeFormat());
        m_transferStatusBytesLabel->setText(bytesText);
        const bool showBytes = !bytesText.empty();
        m_transferStatusBytesLabel->setVisible(showBytes);
        m_transferStatusBytesLabel->setParticipatesInLayout(showBytes);
      }
      if (m_transferStatusSpeedLabel) {
        std::string speedText;
        if (speed > 0)
          speedText = formatBytes(speed, m_settings.sizeFormat()) + "/s";
        else if (allPaused)
          speedText = "Paused";
        else if (allQueued)
          speedText = "Queued";
        m_transferStatusSpeedLabel->setText(speedText);
        const bool showSpeed = !speedText.empty();
        m_transferStatusSpeedLabel->setVisible(showSpeed);
        m_transferStatusSpeedLabel->setParticipatesInLayout(showSpeed);
      }
      if (m_statusLabel->hasTooltip())
        m_statusLabel->clearTooltip();
      if (auto* surface = m_callbacks.surface())
        surface->requestLayout();
      return;
    }

    std::string primary;
    std::string details;
    std::string freeSpace;
    const bool hasStatusMessage =
        !m_statusMessage.empty() && std::chrono::steady_clock::now() < m_statusMessageUntil;
    if (browsingNetwork) {
      const auto count = network.devices.size();
      primary = formatCount(count) + (count == 1 ? " device" : " devices");
      if (hasStatusMessage)
        details = m_statusMessage;
      else if (m_networkDiscovery.isScanning())
        details = "Scanning local network…";
    } else if (hasStatusMessage) {
      primary = m_statusMessage;
    } else if (session.administratorAccessDenied()) {
      primary = DirectorySession::kAdministratorAccessDeniedMessage;
    } else if (tab.selectionCount() == 1) {
      const std::filesystem::path path(*tab.selectedPaths().begin());
      const auto entry = std::ranges::find(session.entries(), path, &FileEntry::absPath);
      const std::string name =
          entry == session.entries().end() ? path.filename().string() : entry->name;
      primary = sanitizeFilenameForDisplay(name);
      if (const auto& info = tab.selectionInfo(); info && info->path == path) {
        details = info->type;
        if (!info->target.empty())
          details += "  |  Target: " + sanitizeFilenameForDisplay(info->target);
      } else {
        const bool isDir = entry != session.entries().end() && entry->isDir;
        const std::string entryType =
            entry != session.entries().end() ? entry->type : std::string{};
        details = guessFileTypeDescription(path, isDir, entryType);
        if (tab.selectionInfoPendingPath() != path)
          tab.querySelectionInfoAsync(path);
      }
      if (virtualSelection && entry != session.entries().end()) {
        details += "  |  ";
        if (entry->isDir)
          details += "Size unavailable";
        else
          details += formatCompactByteSize(entry->size, m_settings.sizeFormat());
      }
      if (session.search().active())
        details += "  |  " + sanitizeFilenameForDisplay(path.parent_path().string());
    } else if (tab.hasSelection()) {
      tab.cancelSelectionInfoQuery();
      std::size_t folders = 0, files = 0;
      std::uint64_t bytes = 0;
      for (const auto& entry : session.entries()) {
        if (!tab.isPathSelected(entry.absPath.string()))
          continue;
        if (entry.isDir)
          ++folders;
        else {
          ++files;
          bytes += entry.size;
        }
      }
      primary = formatCount(tab.selectionCount()) + " selected";
      details = formatCount(folders) + " folders, " + formatCount(files) + " files";
      if (virtualSelection) {
        details += "  |  ";
        if (files) {
          details += formatCompactByteSize(bytes, m_settings.sizeFormat());
          if (folders)
            details += " (partial)";
        } else {
          details += "Size unavailable";
        }
      }
    } else {
      tab.cancelSelectionInfoQuery();
      std::size_t folders = 0, files = 0;
      std::uint64_t bytes = 0;
      for (const auto& entry : session.entries()) {
        if (entry.isDir)
          ++folders;
        else {
          ++files;
          bytes += entry.size;
        }
      }
      primary = formatCount(folders) + (folders == 1 ? " folder" : " folders");
      details = formatCount(files) + (files == 1 ? " file" : " files");
      if (files)
        details += " · " + formatBytes(bytes, m_settings.sizeFormat());
      if (!session.search().active() && !session.browsingTrash()) {
        if (tab.statusFreeSpacePath() != session.path())
          tab.queryStatusFreeSpaceAsync(session.path());
        if (tab.statusFreeSpacePath() == session.path() && tab.freeSpaceBytes().has_value())
          freeSpace = formatBytes(*tab.freeSpaceBytes(), m_settings.sizeFormat()) + " free";
      }
    }
    if (!browsingNetwork
        && tab.hasSelection()
        && !virtualSelection
        && !session.administratorAccessDenied()) {
      std::string sizeText;
      if (const auto& size = m_statusSelectionSize.result()) {
        if (size->failed
            && size->files == 0
            && size->folders == 0
            && size->links == 0
            && size->other == 0)
          sizeText = "Size unavailable";
        else {
          sizeText = formatCompactByteSize(size->bytes, m_settings.sizeFormat());
          if (size->partial())
            sizeText += " (partial)";
        }
      } else {
        sizeText = "Calculating size…";
      }
      if (!details.empty())
        details += "  |  ";
      details += sizeText;
    }
    m_statusLabel->setText(primary);
    if (m_statusDetailLabel)
      m_statusDetailLabel->setText(details.empty() ? "" : "  |  " + details);
    if (freeSpace.empty()) {
      if (m_statusLabel->hasTooltip())
        m_statusLabel->clearTooltip();
    } else {
      const auto currentTooltip = m_statusLabel->tooltipContent();
      const auto* currentText = std::get_if<std::string>(&currentTooltip);
      if (!currentText || *currentText != freeSpace)
        m_statusLabel->setTooltip(std::move(freeSpace));
    }
  }

  std::unique_ptr<Flex> StatusBarController::buildStatusRow(float fontSize) {
    auto statusRow = std::make_unique<Flex>();
    statusRow->setAlign(FlexAlign::Center);
    statusRow->setMirrorInRtl(false);
    statusRow->setGap(Style::spaceSm);
    statusRow->setFlexGrow(1.0F);

    auto summary = std::make_unique<Flex>();
    summary->setAlign(FlexAlign::Center);
    summary->setMirrorInRtl(false);
    summary->setFlexGrow(1.0F);
    summary->setClipChildren(true);
    auto primary = std::make_unique<Label>();
    primary->setFontSize(fontSize);
    primary->setMaxLines(1);
    primary->setEllipsize(TextEllipsize::Middle);
    primary->setColor(colorSpecFromRole(ColorRole::OnSurface));
    m_statusLabel = static_cast<Label*>(summary->addChild(std::move(primary)));
    auto detail = std::make_unique<Label>();
    detail->setFontSize(fontSize);
    detail->setMaxLines(1);
    detail->setEllipsize(TextEllipsize::Middle);
    detail->setFlexGrow(1.0F);
    detail->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
    m_statusDetailLabel = static_cast<Label*>(summary->addChild(std::move(detail)));
    m_statusSummary = static_cast<Flex*>(statusRow->addChild(std::move(summary)));

    auto transferRow = std::make_unique<Flex>();
    transferRow->setDirection(FlexDirection::Horizontal);
    transferRow->setAlign(FlexAlign::Center);
    transferRow->setMirrorInRtl(false);
    transferRow->setGap(Style::spaceSm);
    transferRow->setFlexGrow(1.0F);
    transferRow->setClipChildren(true);
    transferRow->setVisible(false);
    transferRow->setParticipatesInLayout(false);

    auto opIcon = std::make_unique<Glyph>();
    opIcon->setGlyph("copy");
    opIcon->setGlyphSize(fontSize);
    opIcon->setColor(colorSpecFromRole(ColorRole::Primary));
    m_transferStatusIcon = static_cast<Glyph*>(transferRow->addChild(std::move(opIcon)));

    auto opLabel = std::make_unique<Label>();
    opLabel->setFontSize(fontSize);
    opLabel->setMaxLines(1);
    opLabel->setColor(colorSpecFromRole(ColorRole::OnSurface));
    m_transferStatusOpLabel = static_cast<Label*>(transferRow->addChild(std::move(opLabel)));

    auto progress = std::make_unique<ProgressBar>();
    progress->setSize(108.0F, 5.0F);
    progress->setFillColor(colorSpecFromRole(ColorRole::Primary));
    progress->setTrackColor(colorSpecFromRole(ColorRole::SurfaceContainerHighest));
    m_transferStatusProgress =
        static_cast<ProgressBar*>(transferRow->addChild(std::move(progress)));

    auto percentLabel = std::make_unique<Label>();
    percentLabel->setFontSize(fontSize);
    percentLabel->setMaxLines(1);
    percentLabel->setColor(colorSpecFromRole(ColorRole::OnSurface));
    m_transferStatusPercentLabel =
        static_cast<Label*>(transferRow->addChild(std::move(percentLabel)));

    auto bytesLabel = std::make_unique<Label>();
    bytesLabel->setFontSize(fontSize);
    bytesLabel->setMaxLines(1);
    bytesLabel->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
    m_transferStatusBytesLabel = static_cast<Label*>(transferRow->addChild(std::move(bytesLabel)));

    auto speedLabel = std::make_unique<Label>();
    speedLabel->setFontSize(fontSize);
    speedLabel->setMaxLines(1);
    speedLabel->setEllipsize(TextEllipsize::End);
    speedLabel->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
    m_transferStatusSpeedLabel = static_cast<Label*>(transferRow->addChild(std::move(speedLabel)));

    m_transferStatusRow = static_cast<Flex*>(statusRow->addChild(std::move(transferRow)));
    m_searchBar.attachStatusArea(*statusRow, fontSize);

    auto coverage = std::make_unique<Label>();
    coverage->setFontSize(fontSize);
    coverage->setMaxLines(1);
    coverage->setEllipsize(TextEllipsize::End);
    coverage->setColor(colorSpecFromRole(ColorRole::Error));
    coverage->setTooltip("See Settings → Integrations → Optional Dependencies for details.");
    coverage->setTooltipPlacement(TooltipPlacement::Above);
    coverage->setVisible(false);
    coverage->setParticipatesInLayout(false);
    m_networkCoverageLabel = static_cast<Label*>(statusRow->addChild(std::move(coverage)));
    return statusRow;
  }

  void StatusBarController::attachStatusStrip(Flex& mainPane, PatternSelectionBar& patternBar) {
    m_statusHeight =
        m_runtimeState.loadStatusHeight(m_statusHeight, kStatusMinHeight, kStatusMaxHeight);
    const float fontSize = statusFontSize();
    auto divider = std::make_unique<Flex>();
    divider->setMinHeight(4.0F);
    divider->setMaxHeight(4.0F);
    divider->setHitTestVisible(true);
    divider->setFill(clearColorSpec());
    m_statusDivider = static_cast<Flex*>(mainPane.addChild(std::move(divider)));

    auto statusBar = std::make_unique<Flex>();
    chrome::styleStatusStrip(*statusBar);
    patternBar.attach(*statusBar);
    if (m_callbacks.activeTab)
      patternBar.sync(m_callbacks.activeTab().patternSelection, false);

    auto statusStrip = std::make_unique<Flex>();
    statusStrip->setAlign(FlexAlign::Center);
    statusStrip->setPadding(2.0F, 10.0F);
    statusStrip->setMinHeight(m_statusHeight);
    statusStrip->setMaxHeight(m_statusHeight);
    statusStrip->setHitTestVisible(true);
    m_statusStrip = static_cast<Flex*>(statusBar->addChild(std::move(statusStrip)));
    mainPane.addChild(std::move(statusBar));
    m_statusStrip->addChild(buildStatusRow(fontSize));
    updateStatusBar();
    m_statusStrip->setPadding(std::clamp((m_statusHeight - fontSize) * 0.5F, 2.0F, 7.0F), 10.0F);
  }

  float StatusBarController::availableWidth(float headerWidth) const {
    if (!m_statusStrip)
      return std::max(1.0F, headerWidth);
    return std::max(
        1.0F,
        headerWidth - m_statusStrip->paddingLeft() - m_statusStrip->paddingRight()
    );
  }

  void StatusBarController::updateStatusWidth(float summaryWidth) {
    summaryWidth = std::max(1.0F, summaryWidth);
    if (m_statusLabel)
      m_statusLabel->setMaxWidth(
          std::max(
              1.0F,
              m_statusDetailLabel && m_statusDetailLabel->text().empty() ? summaryWidth
                                                                         : summaryWidth * 0.6F
          )
      );
    if (m_networkCoverageLabel)
      m_networkCoverageLabel->setMaxWidth(std::max(1.0F, summaryWidth * 0.6F));
    if (m_transferStatusProgress)
      m_transferStatusProgress->setSize(std::clamp(summaryWidth * 0.18F, 64.0F, 120.0F), 5.0F);
  }

  float StatusBarController::statusFontSize() const noexcept {
    return 12.0F
        + (m_statusHeight - kStatusMinHeight) * (10.0F / (kStatusMaxHeight - kStatusMinHeight));
  }

  void StatusBarController::applyStatusFontSize(float fontSize) {
    if (m_statusStrip) {
      m_statusStrip->setMinHeight(m_statusHeight);
      m_statusStrip->setMaxHeight(m_statusHeight);
      m_statusStrip->setPadding(std::clamp((m_statusHeight - fontSize) * 0.5F, 2.0F, 7.0F), 10.0F);
    }
    if (m_statusLabel)
      m_statusLabel->setFontSize(fontSize);
    if (m_statusDetailLabel)
      m_statusDetailLabel->setFontSize(fontSize);
    if (m_networkCoverageLabel)
      m_networkCoverageLabel->setFontSize(fontSize);
    if (m_transferStatusIcon)
      m_transferStatusIcon->setGlyphSize(fontSize);
    if (m_transferStatusOpLabel)
      m_transferStatusOpLabel->setFontSize(fontSize);
    if (m_transferStatusPercentLabel)
      m_transferStatusPercentLabel->setFontSize(fontSize);
    if (m_transferStatusBytesLabel)
      m_transferStatusBytesLabel->setFontSize(fontSize);
    if (m_transferStatusSpeedLabel)
      m_transferStatusSpeedLabel->setFontSize(fontSize);
    m_searchBar.setStatusFontSize(fontSize);
  }

  bool StatusBarController::handleDivider(const PointerEvent& event, float x, float y) {
    auto* surface = m_callbacks.surface();
    if (!m_statusDivider || !m_statusStrip || !surface)
      return false;
    float dx = 0.0F, dy = 0.0F;
    Node::absolutePosition(m_statusDivider, dx, dy);
    const bool over = x >= dx
        && x <= dx + m_statusDivider->width()
        && y >= dy - 2.0F
        && y <= dy + m_statusDivider->height() + 2.0F;
    if ((over || m_resizingStatus) && m_callbacks.setResizeCursor)
      m_callbacks.setResizeCursor();
    if (over
        && (event.type == PointerEvent::Type::Motion || event.type == PointerEvent::Type::Enter)) {
      if (m_callbacks.pointerLeave)
        m_callbacks.pointerLeave();
      m_statusDivider->setFill(colorSpecFromRole(
          ColorRole::Primary,
          m_resizingStatus ? 1.0F : chrome::kResizeDividerHoverOpacity
      ));
      surface->requestRedraw();
    } else if (!m_resizingStatus) {
      m_statusDivider->setFill(clearColorSpec());
    }
    if (m_resizingStatus)
      m_statusDivider->setFill(colorSpecFromRole(ColorRole::Primary));
    if (over
        && event.type == PointerEvent::Type::Button
        && event.button == BTN_LEFT
        && event.pressed) {
      if (m_callbacks.cancelPointerCapture)
        m_callbacks.cancelPointerCapture();
      m_resizingStatus = true;
      m_statusDragY = y;
      m_statusDragHeight = m_statusHeight;
      return true;
    }
    if (m_resizingStatus && event.type == PointerEvent::Type::Motion) {
      m_statusHeight =
          std::clamp(m_statusDragHeight + m_statusDragY - y, kStatusMinHeight, kStatusMaxHeight);
      applyStatusFontSize(statusFontSize());
      surface->requestLayout();
      return true;
    }
    if (m_resizingStatus
        && event.type == PointerEvent::Type::Button
        && event.button == BTN_LEFT
        && !event.pressed) {
      m_resizingStatus = false;
      (void)m_runtimeState.saveStatusHeight(m_statusHeight);
      if (m_callbacks.cancelPointerCapture)
        m_callbacks.cancelPointerCapture();
      return true;
    }
    return false;
  }

  void StatusBarController::clearWidgets() noexcept {
    m_statusDivider = nullptr;
    m_statusStrip = nullptr;
    m_statusLabel = nullptr;
    m_statusDetailLabel = nullptr;
    m_networkCoverageLabel = nullptr;
    m_statusSummary = nullptr;
    m_selectionDependencyHint = nullptr;
    m_transferStatusRow = nullptr;
    m_transferStatusIcon = nullptr;
    m_transferStatusOpLabel = nullptr;
    m_transferStatusProgress = nullptr;
    m_transferStatusPercentLabel = nullptr;
    m_transferStatusBytesLabel = nullptr;
    m_transferStatusSpeedLabel = nullptr;
    m_transferStatusThrottle = {};
    cancelResize();
  }

} // namespace filemanager

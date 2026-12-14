#pragma once

#include "core/timer_manager.h"
#include "filemanager/interaction/status_selection_size.h"

#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>

class FileOperationManager;
class FileManagerTestAccess;
class Flex;
class Glyph;
class Label;
class ProgressBar;
class ToplevelSurface;
struct PointerEvent;

namespace filemanager {

  class BrowserTab;
  class FileManagerSettings;
  class FilesRuntimeState;
  class NetworkDiscoveryController;
  class PatternSelectionBar;
  class SearchBarController;
  class InlineSettingsHint;

  class StatusBarController {
  public:
    struct Callbacks {
      std::function<BrowserTab&()> activeTab;
      std::function<ToplevelSurface*()> surface;
      std::function<void()> syncSelectionDependencyHint;
      std::function<void()> setResizeCursor;
      std::function<void()> pointerLeave;
      std::function<void()> cancelPointerCapture;
    };

    StatusBarController(
        FileManagerSettings& settings,
        FilesRuntimeState& runtimeState,
        FileOperationManager& operations,
        NetworkDiscoveryController& networkDiscovery,
        SearchBarController& searchBar,
        Callbacks callbacks
    );

    void setStatus(std::string text);
    void restoreStatusMessage(std::string text);
    void updateStatusBar();
    [[nodiscard]] std::unique_ptr<Flex> buildStatusRow(float fontSize);
    void attachStatusStrip(Flex& mainPane, PatternSelectionBar& patternBar);
    static std::string formatCount(std::size_t count);
    [[nodiscard]] float availableWidth(float headerWidth) const;
    void updateStatusWidth(float summaryWidth);
    [[nodiscard]] bool handleDivider(const PointerEvent& event, float x, float y);
    [[nodiscard]] bool resizing() const noexcept { return m_resizingStatus; }
    void cancelResize() noexcept { m_resizingStatus = false; }
    void resetSelectionSize() { m_statusSelectionSize.reset(); }

    [[nodiscard]] InlineSettingsHint* selectionDependencyHint() const noexcept {
      return m_selectionDependencyHint;
    }
    void setSelectionDependencyHint(InlineSettingsHint* hint) noexcept {
      m_selectionDependencyHint = hint;
    }
    void clearWidgets() noexcept;

  private:
    friend class ::FileManagerTestAccess;
    struct TransferStatusThrottleState {
      bool active = false;
      std::size_t count = 0;
      bool anyVerifying = false;
      std::size_t pausedCount = 0;
      std::size_t queuedCount = 0;
      std::string opLabel;
      std::chrono::steady_clock::time_point lastUpdated;
    };

    [[nodiscard]] float statusFontSize() const noexcept;
    void applyStatusFontSize(float fontSize);

    FileManagerSettings& m_settings;
    FilesRuntimeState& m_runtimeState;
    FileOperationManager& m_operations;
    NetworkDiscoveryController& m_networkDiscovery;
    SearchBarController& m_searchBar;
    Callbacks m_callbacks;
    StatusSelectionSize m_statusSelectionSize;
    Timer m_statusMessageTimer;
    Flex* m_statusDivider = nullptr;
    Flex* m_statusStrip = nullptr;
    bool m_resizingStatus = false;
    float m_statusDragY = 0.0F;
    float m_statusDragHeight = 42.0F;
    float m_statusHeight = 42.0F;
    std::chrono::steady_clock::time_point m_statusMessageUntil;
    std::string m_statusMessage;
    Label* m_statusLabel = nullptr;
    Label* m_statusDetailLabel = nullptr;
    Label* m_networkCoverageLabel = nullptr;
    Flex* m_statusSummary = nullptr;
    InlineSettingsHint* m_selectionDependencyHint = nullptr;
    Flex* m_transferStatusRow = nullptr;
    Glyph* m_transferStatusIcon = nullptr;
    Label* m_transferStatusOpLabel = nullptr;
    ProgressBar* m_transferStatusProgress = nullptr;
    Label* m_transferStatusPercentLabel = nullptr;
    Label* m_transferStatusBytesLabel = nullptr;
    Label* m_transferStatusSpeedLabel = nullptr;
    TransferStatusThrottleState m_transferStatusThrottle;
  };

} // namespace filemanager

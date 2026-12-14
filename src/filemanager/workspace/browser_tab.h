#pragma once

#include "filemanager/admin/admin_session_client.h"
#include "filemanager/directory/directory_session.h"
#include "filemanager/interaction/pattern_selection.h"
#include "filemanager/operations/file_operation_manager.h"
#include "filemanager/workspace/tab_id.h"
#include "filemanager/workspace/tab_presentation.h"
#include "ui/controls/scroll_view.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <gio/gio.h>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

class FileManagerTestAccess;

namespace filemanager {

  struct SelectionInfo {
    std::filesystem::path path;
    std::string type;
    std::string target;
    bool symlink = false;
    bool hasSize = false;
    std::uint64_t size = 0;
  };

  struct PasteRequest {
    TabId tabId = kInvalidTabId;
    std::filesystem::path destination;
    std::uint64_t navigation = 0;
    std::optional<std::uint64_t> dropScrollGeneration;
  };

  struct PasteSelection {
    PasteRequest request;
    std::vector<FileOperationManager::CompletedEntry> entries;
  };

  class BrowserTab {
  public:
    using FreeSpaceQueryHook = std::function<
        bool(const std::filesystem::path&, std::function<void(std::optional<std::uint64_t>)>)>;
    using SelectionInfoQueryHook = std::function<
        bool(const std::filesystem::path&, std::function<void(std::optional<SelectionInfo>)>)>;

    BrowserTab(
        TabId tabId,
        std::filesystem::path initialPath,
        TabViewState initialViewState,
        DirectorySession::Callbacks sessionCallbacks,
        std::function<void(TabId)> onStatusInfoChanged
    );
    ~BrowserTab();

    BrowserTab(const BrowserTab&) = delete;
    BrowserTab& operator=(const BrowserTab&) = delete;
    BrowserTab(BrowserTab&&) = delete;
    BrowserTab& operator=(BrowserTab&&) = delete;

    void shutdown();

    [[nodiscard]] TabCapabilities capabilities() const noexcept;
    [[nodiscard]] const char* mutationUnavailableMessage() const noexcept;
    [[nodiscard]] bool hasActiveAdminSession() const noexcept { return adminSession.isActive(); }
    [[nodiscard]] AdminSessionState adminSessionState() const noexcept {
      return adminSession.state();
    }
    void leaveAdministratorMode(bool modeDisabled = false);
    [[nodiscard]] std::vector<std::string> selectedPathsOrdered() const;
    [[nodiscard]] std::optional<std::pair<std::filesystem::path, bool>> symlinkSelection() const;

    [[nodiscard]] const std::optional<std::filesystem::path>& selectedPath() const noexcept {
      return m_selectedPath;
    }
    [[nodiscard]] const std::unordered_set<std::string>& selectedPaths() const noexcept {
      return m_selectedPaths;
    }
    [[nodiscard]] const std::optional<std::filesystem::path>& selectionAnchor() const noexcept {
      return m_selectionAnchor;
    }
    [[nodiscard]] bool hasSelection() const noexcept { return !m_selectedPaths.empty(); }
    [[nodiscard]] std::size_t selectionCount() const noexcept { return m_selectedPaths.size(); }
    [[nodiscard]] bool isPathSelected(const std::string& path) const {
      return m_selectedPaths.contains(path);
    }

    void clearSelection();
    void resetSelectedPath() { m_selectedPath.reset(); }
    void selectSingle(const std::filesystem::path& path, bool updateAnchor = true);
    void setSelection(
        std::unordered_set<std::string> paths,
        std::optional<std::filesystem::path> primary,
        std::optional<std::filesystem::path> anchor
    );
    void setSelectionWithAnchor(
        std::unordered_set<std::string> paths,
        std::optional<std::filesystem::path> primary
    );
    void applyPatternSelection();
    [[nodiscard]] bool canSelectByPattern() const {
      return !session.browsingArchive()
          && !session.browsingNetwork()
          && !session.browsingSmbServer();
    }
    PatternSelection patternSelection;

    void toggleSelection(const std::filesystem::path& path);
    void selectRange(
        std::size_t targetIndex,
        bool keepExisting,
        const std::optional<std::filesystem::path>& fallbackAnchor = std::nullopt
    );
    void moveSelectionFocus(const std::filesystem::path& path);
    void
    renameSelectedPath(const std::filesystem::path& oldPath, const std::filesystem::path& newPath);
    void eraseSelectedPath(const std::filesystem::path& path);
    void reconcileSelectionWithEntries();
    void saveBrowsingSelection();
    bool restoreBrowsingSelection();
    void clearBrowsingSelection();

    void cancelStatusFreeSpaceQuery();
    void queryStatusFreeSpaceAsync(const std::filesystem::path& path);
    void cancelSelectionInfoQuery();
    void querySelectionInfoAsync(const std::filesystem::path& path);

    [[nodiscard]] const std::filesystem::path& statusFreeSpacePath() const noexcept {
      return m_statusFreeSpacePath;
    }
    [[nodiscard]] const std::optional<std::uint64_t>& freeSpaceBytes() const noexcept {
      return m_statusFreeSpaceBytes;
    }
    [[nodiscard]] const std::optional<SelectionInfo>& selectionInfo() const noexcept {
      return m_selectionInfo;
    }
    [[nodiscard]] const std::filesystem::path& selectionInfoPendingPath() const noexcept {
      return m_selectionInfoPendingPath;
    }

    TabId id = kInvalidTabId;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    DirectorySession session;
    AdminSessionClient adminSession;
    void applyBrowsingViewOptions() {
      session.setShowHidden(viewState.showHidden);
      session.setFoldersFirst(viewState.foldersFirst);
      session.setHiddenLast(viewState.hiddenLast);
    }

    void applySearchViewOptions() {
      session.setFoldersFirst(searchViewState.foldersFirst);
      session.setHiddenLast(searchViewState.hiddenLast);
    }

    [[nodiscard]] std::filesystem::path viewDirectory() const {
      if (session.browsingArchive()
          || session.browsingRecent()
          || session.browsingTrash()
          || session.browsingNetwork()
          || session.browsingSmbServer())
        return {};
      return session.path();
    }

    TabViewState viewState;
    ScrollViewState scrollState;
    TabViewState searchViewState;
    ScrollViewState searchScrollState;

    [[nodiscard]] TabViewState& displayedViewState() noexcept {
      return session.search().active() ? searchViewState : viewState;
    }
    [[nodiscard]] ScrollViewState& displayedScrollState() noexcept {
      return session.search().active() ? searchScrollState : scrollState;
    }
    std::optional<float> pendingScrollOffsetAfterRefresh;

    std::optional<std::filesystem::path> selectionPathToReveal;
    std::vector<std::filesystem::path> itemsToSelectAfterLoad;

    std::optional<PasteSelection> pendingPasteSelection;
    std::unordered_set<std::string> identityCheckedPaths;
    std::optional<std::filesystem::path> pendingPasteRevealPath;
    std::optional<std::uint64_t> pendingDropScrollGeneration;
    bool pendingRevealOnActivate = false;

    std::optional<std::string> operationResultAfterRefresh;
    std::string lastStatusMessage;
    bool needsRefresh = false;
    bool active = false;
    bool administratorBrowsing = false;

  private:
    friend class ::FileManagerTestAccess;

    struct BrowsingSelection {
      std::optional<std::filesystem::path> path;
      std::unordered_set<std::string> paths;
      std::optional<std::filesystem::path> anchor;
    };

    std::optional<std::filesystem::path> m_selectedPath;
    std::unordered_set<std::string> m_selectedPaths;
    std::optional<std::filesystem::path> m_selectionAnchor;
    std::optional<BrowsingSelection> m_browsingSelection;

    std::function<void(TabId)> m_onStatusInfoChanged;

    GCancellable* m_statusFreeSpaceCancellable = nullptr;
    AdminRequestId m_statusFreeSpaceAdminReqId = kInvalidAdminRequestId;
    std::uint64_t m_statusFreeSpaceGeneration = 0;
    std::filesystem::path m_statusFreeSpacePath;
    std::optional<std::uint64_t> m_statusFreeSpaceBytes;

    GCancellable* m_selectionInfoCancellable = nullptr;
    AdminRequestId m_selectionInfoAdminReqId = kInvalidAdminRequestId;
    std::uint64_t m_selectionInfoGeneration = 0;
    std::filesystem::path m_selectionInfoPendingPath;
    std::optional<SelectionInfo> m_selectionInfo;

    FreeSpaceQueryHook m_freeSpaceQueryHook;
    SelectionInfoQueryHook m_selectionInfoQueryHook;
  };

  [[nodiscard]] std::optional<FileOperationManager::AdminOperationContext>
  adminOperationContext(BrowserTab* tab);

} // namespace filemanager

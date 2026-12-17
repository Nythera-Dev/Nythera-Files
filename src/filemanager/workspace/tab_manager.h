#pragma once

#include "filemanager/workspace/browser_tab.h"
#include "filemanager/workspace/split_layout.h"
#include "filemanager/workspace/tab_id.h"
#include "filemanager/workspace/tab_presentation.h"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace filemanager {

  struct ClosedPaneSnapshot {
    BrowserLocation path;
    std::vector<BrowserLocation> backHistory;
    std::vector<BrowserLocation> forwardHistory;
    TabViewState viewState;
    TabId originalPaneId = kInvalidTabId;
  };

  struct ClosedTabSnapshot {
    std::vector<ClosedPaneSnapshot> panes;
    std::unique_ptr<SplitNode> layout;
    TabId activeOriginalPaneId = kInvalidTabId;
    std::size_t index = 0;
  };

  class TabManager {
  public:
    static constexpr std::size_t kMaxClosedTabs = 16;

    struct Callbacks {
      std::function<void(BrowserTab& outgoing, BrowserTab& incoming)> onBeforeTabSwitch;
      std::function<void(BrowserTab& active, const TabViewState& previousViewState)>
          onActiveTabChanged;
      std::function<void()> onTabsChanged;
      std::function<void(TabId tabId)> onTabMetadataChanged;
      std::function<void(TabId tabId)> onSearchActivityChanged;
      std::function<void()> onRequestCloseLastTab;

      std::function<bool(TabId tabId)> isSizeColumnVisible;
      std::function<bool(TabId tabId)> isRenaming;
      std::function<void(TabId tabId)> onDeferRefreshDuringRename;
      std::function<void()> onCancelFileGesture;
      std::function<void()> onReorderSearchResults;

      std::function<
          void(BrowserTab& active, const std::filesystem::path& targetPath, bool pathChanged)>
          onActiveBeforeNavigate;
      std::function<void(BrowserTab& active, const std::filesystem::path& path, bool trash)>
          onActiveAfterNavigatePathSet;
      std::function<void(BrowserTab& tab, const std::filesystem::path& path, bool active)>
          onBeforePathChange;
      std::function<
          void(BrowserTab& tab, const std::filesystem::path& path, bool trash, bool active)>
          onEnumerateStarted;
      std::function<void(BrowserTab& tab, bool chooseFirst, bool active)> onEntriesLoaded;
      std::function<void(const std::filesystem::path&, const std::filesystem::path&)>
          onConfirmedRename;
      std::function<void(BrowserTab& tab, bool active)> onEntriesChanged;
      std::function<void(BrowserTab& tab, std::size_t index, bool active)> onEntryChangedAt;
      std::function<void(BrowserTab& tab, bool active)> onMonitorQueryCompleted;
      std::function<void(BrowserTab& active, std::string status)> onActiveStatus;
      std::function<void(BrowserTab& active)> onActiveStatusInfoChanged;
      std::function<void(BrowserTab& tab)> onApplyPendingPasteSelection;

      std::function<void(BrowserTab& tab)> onAnyViewLocationChanged;
      std::function<void(BrowserTab& tab, const AdminSessionStatus& status)>
          onTabAdminSessionChanged;
      std::function<void(const std::filesystem::path& path)> onInvalidateMountCapacities;
      std::function<void(const std::filesystem::path& path)> onResolvePathAsync;
      std::function<std::optional<std::string>(const std::string&, bool, GCancellable*)>
          archivePassword;
      std::function<std::vector<RecentActivityItem>()> recentItems;
      DirectorySession::SmbBrowse browseSmbServer;
    };

    TabManager(
        const std::filesystem::path& initialPath,
        TabViewState initialViewState,
        Callbacks callbacks
    );
    ~TabManager();

    TabManager(const TabManager&) = delete;
    TabManager& operator=(const TabManager&) = delete;
    TabManager(TabManager&&) = delete;
    TabManager& operator=(TabManager&&) = delete;

    TabId openTab(
        BrowserLocation location,
        const TabViewState& viewState,
        bool activate = true,
        std::optional<std::size_t> insertIndex = std::nullopt,
        bool startNavigation = true,
        std::vector<BrowserLocation> backHistory = {},
        std::vector<BrowserLocation> forwardHistory = {}
    );
    TabId duplicateTab(TabId sourceTabId);
    bool activateTab(TabId tabId);
    bool activateRelative(int delta);
    bool closeTab(TabId tabId);
    bool closeOtherTabs(TabId keepTabId);
    bool closeTabsToRight(TabId pivotTabId);
    TabId reopenClosedTab();
    bool reorderTab(TabId tabId, std::size_t targetIndex);

    TabId splitPane(
        TabId targetPaneId,
        SplitDirection direction,
        std::optional<BrowserLocation> location = std::nullopt,
        std::optional<TabViewState> initialViewState = std::nullopt,
        bool startNavigation = true
    );
    TabId splitPane(TabId targetPaneId, SplitOrientation orientation, bool startNavigation = true);
    [[nodiscard]] bool
    canMoveTabToSplit(TabId sourceTabOrPaneId, TabId targetPaneId) const noexcept;
    bool moveTabToSplit(TabId sourceTabOrPaneId, TabId targetPaneId, SplitDirection direction);
    bool focusPane(TabId paneId);
    bool focusRelativePane(int delta);
    bool closePane(TabId paneId);
    bool resizeSplit(SplitNode* node, float fraction);
    bool resetSplitFraction(SplitNode* node);

    void shutdownAll();
    void setAdminTransportLauncherForTesting(AdminTransportLauncher launcher);
    void handleMountRemoved(
        const std::filesystem::path& mountPath,
        const std::filesystem::path& fallbackPath
    );

    struct TabActions {
      std::optional<std::size_t> index;
      bool canCloseOthers;
      bool canCloseRight;
    };
    [[nodiscard]] TabActions tabActions(TabId id) const {
      const auto index = indexOf(id);
      return {index, index && count() > 1, index && *index + 1 < count()};
    }
    [[nodiscard]] bool canReopenClosedTab() const noexcept { return !m_closedTabs.empty(); }
    [[nodiscard]] const std::vector<ClosedTabSnapshot>& closedTabs() const noexcept {
      return m_closedTabs;
    }

    [[nodiscard]] std::size_t count() const noexcept { return m_logicalTabs.size(); }
    [[nodiscard]] std::size_t totalPaneCount() const noexcept { return m_tabs.size(); }
    [[nodiscard]] TabId activeTabId() const noexcept { return m_activeTabId; }
    [[nodiscard]] TabId activeLogicalTabId() const noexcept;
    [[nodiscard]] BrowserTab& activeTab() noexcept;
    [[nodiscard]] const BrowserTab& activeTab() const noexcept;
    [[nodiscard]] BrowserTab* findTab(TabId tabId) noexcept;
    [[nodiscard]] const BrowserTab* findTab(TabId tabId) const noexcept;
    [[nodiscard]] LogicalTab* findLogicalTab(TabId paneOrTabId) noexcept;
    [[nodiscard]] const LogicalTab* findLogicalTab(TabId paneOrTabId) const noexcept;
    [[nodiscard]] const LogicalTab* activeLogicalTab() const noexcept {
      return findLogicalTab(m_activeTabId);
    }
    [[nodiscard]] std::optional<TabId> logicalTabIdFor(TabId paneOrTabId) const noexcept;
    [[nodiscard]] std::vector<TabId> panesInTab(TabId paneOrTabId) const;
    [[nodiscard]] bool isSplit(TabId paneOrTabId) const noexcept;
    [[nodiscard]] bool canSplit(TabId paneOrTabId) const noexcept;
    [[nodiscard]] std::optional<std::size_t> indexOf(TabId tabId) const noexcept;
    [[nodiscard]] const std::vector<LogicalTab>& logicalTabs() const noexcept {
      return m_logicalTabs;
    }
    [[nodiscard]] const std::vector<std::unique_ptr<BrowserTab>>& tabs() const noexcept {
      return m_tabs;
    }

  private:
    [[nodiscard]] DirectorySession::Callbacks makeSessionCallbacks(TabId tabId);
    [[nodiscard]] std::unique_ptr<BrowserTab> createPane(
        TabId id,
        const std::filesystem::path& path,
        const TabViewState& viewState,
        std::vector<BrowserLocation> backHistory = {},
        std::vector<BrowserLocation> forwardHistory = {}
    );
    void configureTabAdminSession(BrowserTab& tab);
    void recordClosedTabSnapshot(const LogicalTab& logicalTab, std::size_t index);
    void updateVisibleSessionsActiveState();
    void erasePanesForLogicalTab(const LogicalTab& logicalTab);

    Callbacks m_callbacks;
    AdminTransportLauncher m_adminTransportLauncherForTesting;
    std::vector<std::unique_ptr<BrowserTab>> m_tabs;
    std::vector<LogicalTab> m_logicalTabs;
    TabId m_activeTabId = kInvalidTabId;
    TabId m_nextTabId = 1;
    std::vector<ClosedTabSnapshot> m_closedTabs;
  };

} // namespace filemanager

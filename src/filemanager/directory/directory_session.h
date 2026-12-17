#pragma once

#include "core/files/directory_scanner.h"
#include "filemanager/admin/admin_protocol.h"
#include "filemanager/archive/archive_backend.h"
#include "filemanager/config/recent_activity.h"
#include "filemanager/search/file_search_session.h"
#include "filemanager/views/column_metadata.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <gio/gio.h>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

class FileManagerTestAccess;

namespace filemanager {

  [[nodiscard]] bool isRemoteDirectoryPath(const std::filesystem::path& path);

  struct BrowserLocation {
    std::filesystem::path path;
    std::optional<std::string> archiveDirectory;
    BrowserLocation() = default;
    BrowserLocation(std::filesystem::path value, std::optional<std::string> member = {})
        : path(std::move(value)), archiveDirectory(std::move(member)) {}
    bool operator==(const BrowserLocation&) const = default;
  };

  class DirectorySession {
  public:
    using SmbBrowse = std::function<
        void(std::string, GCancellable*, std::function<void(std::vector<FileEntry>, std::string)>)>;
    struct PendingMonitorChange {
      GFileMonitorEvent event;
      std::filesystem::path path;
      std::filesystem::path otherPath;
    };

    struct Callbacks {
      std::function<FileDialogSortField()> sortField;
      std::function<FileDialogSortOrder()> sortOrder;
      std::function<FileDialogSortField()> searchSortField;
      std::function<FileDialogSortOrder()> searchSortOrder;
      std::function<bool()> isSizeColumnVisible;
      std::function<bool()> isRenaming;
      std::function<void()> onDeferRefreshDuringRename;
      std::function<void()> onCancelFileGesture;
      std::function<void()> onReorderSearchResults;
      std::function<void(const std::filesystem::path& targetPath, bool pathChanged)>
          onBeforeNavigate;
      std::function<void(const std::filesystem::path& newPath)> onBeforePathChange;
      std::function<void(const std::filesystem::path& path, bool pathChanged)>
          onAfterNavigatePathSet;
      std::function<void(const std::filesystem::path& path, bool trash)> onEnumerateStarted;
      std::function<void(bool chooseFirst)> onEntriesLoaded;
      std::function<void()> onAfterEntriesLoaded;
      std::function<
          void(const std::filesystem::path& oldPath, const std::filesystem::path& newPath)>
          onEntryMonitoredRenamed;
      std::function<void(const std::filesystem::path&, const std::filesystem::path&)>
          onConfirmedRename;
      std::function<void(const std::filesystem::path& path)> onEntryMonitoredRemoved;
      std::function<void()> onEntriesChanged;
      std::function<void(std::size_t index)> onEntryChangedAt;
      std::function<void()> onMonitorQueryCompleted;
      std::function<void()> onBackgroundMonitorDirty;
      std::function<void(std::string)> onStatus;
      std::function<void(std::string detail)> onEnumerateFailed;
      std::function<void(bool empty)> onEnumerateCompletedStatus;
      std::function<std::optional<std::string>(const std::string&, bool, GCancellable*)>
          archivePassword;
      std::function<std::vector<RecentActivityItem>()> recentItems;
      SmbBrowse browseSmbServer;
      std::function<bool(const std::filesystem::path&)> isRemoteFilesystem;
    };

    struct PrivilegedBackend {
      std::function<bool()> isActive;
      std::function<bool(const std::filesystem::path&)> requiresUserAccess;
      std::function<AdminRequestId(
          const std::filesystem::path& path,
          bool userInitiated,
          std::function<void(const std::vector<AdminDirEntryRecord>&)> onBatch,
          std::function<void(bool ok, bool writable, const std::string& errorDetail)> onComplete
      )>
          enumerateDirectory;
      std::function<AdminRequestId(
          const std::filesystem::path& path,
          std::function<void(bool writable)> onComplete
      )>
          queryWritable;
      std::function<AdminRequestId(
          const std::filesystem::path& path,
          std::function<void(std::optional<std::uint64_t> count)> onComplete
      )>
          countFolderItems;
      std::function<void(AdminRequestId requestId)> cancelRequest;
    };

    DirectorySession(std::filesystem::path initialPath, Callbacks callbacks);
    ~DirectorySession();

    void shutdown();
    void setPrivilegedBackend(PrivilegedBackend backend) {
      m_privilegedBackend = std::move(backend);
    }
    [[nodiscard]] bool isPrivilegedBackendActive() const noexcept {
      return !m_browsingTrash && m_privilegedBackend.isActive && m_privilegedBackend.isActive();
    }
    [[nodiscard]] bool usesUserMount() const noexcept { return m_userMount; }
    void setNextEnumerateUserInitiated(bool userInitiated) noexcept {
      m_nextEnumerateUserInitiated = userInitiated;
    }

    void navigate(
        const std::filesystem::path& requestedPath,
        bool recordHistory = true,
        std::string_view revealName = {}
    );
    void navigateLocation(
        BrowserLocation target,
        bool recordHistory = true,
        std::string_view revealName = {},
        std::function<bool()> onUnsupportedArchive = {},
        std::span<const std::filesystem::path> revealItems = {}
    );
    [[nodiscard]] BrowserLocation location() const { return {m_path, m_archiveDirectory}; }
    [[nodiscard]] bool browsingArchive() const noexcept { return m_archiveDirectory.has_value(); }
    [[nodiscard]] const std::optional<std::string>& archiveDirectory() const noexcept {
      return m_archiveDirectory;
    }
    [[nodiscard]] const auto& archiveCatalogue() const noexcept { return m_archiveCatalogue; }
    [[nodiscard]] std::function<std::optional<std::string>(bool, GCancellable*)>
    archivePassword() const;
    void navigateTrash();
    void navigateRecent();
    void navigateNetwork();
    void enumerate(const std::filesystem::path& path, bool refreshSearch = true);
    void refreshPreservingSelection(bool refreshSearch = true);
    void reloadArchive();
    void cancelEnumeration();
    [[nodiscard]] AdminRequestId privilegedListingId() const noexcept {
      return m_privilegedListingId;
    }
    void discardPrivilegedListing(bool administratorModeDisabled);
    [[nodiscard]] bool administratorAccessDenied() const noexcept {
      return m_administratorAccessDenied;
    }
    static constexpr std::string_view kAdministratorAccessDeniedMessage =
        "This folder requires elevated permissions. Administrator Mode was disabled.";
    void bumpEnumerationGeneration() { ++m_enumerationGeneration; }
    void setActive(bool active);
    [[nodiscard]] bool active() const noexcept { return m_active; }
    void setHistory(std::vector<BrowserLocation> back, std::vector<BrowserLocation> forward);

    void sortEntries(bool includeBrowsing = false);
    void sortMetadata(std::function<bool()> canApply, std::function<void()> applied);
    void cancelMetadataSort();
    [[nodiscard]] const MetadataValues* columnMetadata(const std::filesystem::path& path) const;
    void setColumnMetadata(const std::filesystem::path& path, MetadataValues values);
    void clearColumnMetadata();
    [[nodiscard]] std::uint64_t metadataRevision() const noexcept { return m_metadataRevision; }
    void setSearchQuery(std::string query);
    void configureSearchBackend(std::string executable, SearchMode defaultMode);
    void setSearchMode(SearchMode mode);
    void configureSearchScope(
        SearchSelection selection,
        std::optional<CustomSearch> profile,
        SearchLocations excluded,
        SearchOptions standard = {},
        GlobalSearchPolicy globalPolicy = {}
    );
    [[nodiscard]] SearchOptions searchOptions() const noexcept {
      return m_searchProfile ? m_searchProfile->options : m_standardSearchOptions;
    }
    [[nodiscard]] bool displayedHiddenItems() const noexcept {
      return m_search.active() ? searchOptions().showHidden : m_showHidden;
    }
    [[nodiscard]] const SearchSelection& searchSelection() const noexcept {
      return m_searchSelection;
    }
    [[nodiscard]] SearchMode searchMode() const;
    [[nodiscard]] bool fzfSearchActive() const {
      return !m_fzfExecutable.empty() && !m_search.usingFallback();
    }
    void submitSearch() { m_search.submit(); }
    void stopSearch() { m_search.stop(); }
    void resumeSearchOrdering() { m_search.resumeOrdering(); }
    [[nodiscard]] SearchFilterDraft& searchFilters() { return m_searchFilters; }
    [[nodiscard]] const SearchFilterDraft& searchFilters() const { return m_searchFilters; }
    [[nodiscard]] bool searchFiltersExpanded() const { return m_searchFiltersExpanded; }
    void setSearchFiltersExpanded(bool expanded) { m_searchFiltersExpanded = expanded; }
    void closeSearch();
    [[nodiscard]] bool canSearch() const {
      return !browsingArchive()
          && !m_browsingTrash
          && !m_browsingRecent
          && !m_browsingNetwork
          && !m_browsingSmbServer
          && !isPrivilegedBackendActive();
    }
    [[nodiscard]] bool searchOpen() const noexcept { return m_searchOpen; }
    void openSearch() noexcept { m_searchOpen = true; }
    [[nodiscard]] const FileSearchSession& search() const noexcept { return m_search; }

    [[nodiscard]] std::optional<std::uint64_t> folderItemCount(const FileEntry& entry);
    [[nodiscard]] std::optional<std::uint64_t> cachedFolderItemCount(const FileEntry& entry) const;
    void updateVisibleSearchFolders(std::unordered_map<std::string, std::size_t> visible);
    void clearFolderCounts();

    void monitorDirectory();
    void closeMonitor();
    void applyPendingMonitorChanges();

    void cancelDirectoryWritableQuery();
    void queryDirectoryWritableAsync(const std::filesystem::path& path);
    [[nodiscard]] bool currentDirectoryWritable() const;

    [[nodiscard]] GFile* browsingFile() const;
    struct ChildDirectory {
      std::string label;
      BrowserLocation target;
    };
    using ChildDirectories = std::vector<ChildDirectory>;
    using ChildDirectoryResult = std::function<void(ChildDirectories, bool)>;
    [[nodiscard]] bool canListChildDirectories(const BrowserLocation& parent) const;
    // The returned callback cancels only this listing.
    [[nodiscard]] std::function<void()>
    listChildDirectories(const BrowserLocation& parent, ChildDirectoryResult complete) const;

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return m_path; }
    [[nodiscard]] bool browsingTrash() const noexcept { return m_browsingTrash; }
    [[nodiscard]] bool browsingRecent() const noexcept { return m_browsingRecent; }
    [[nodiscard]] bool browsingNetwork() const noexcept { return m_browsingNetwork; }
    [[nodiscard]] bool browsingSmbServer() const noexcept { return m_browsingSmbServer; }
    [[nodiscard]] const std::vector<FileEntry>& entries() const noexcept {
      return m_search.active() ? m_search.entries() : m_entries;
    }
    [[nodiscard]] std::vector<FileEntry>& entries() noexcept {
      return m_search.active() ? m_search.entries() : m_entries;
    }
    [[nodiscard]] const auto& backHistory() const noexcept { return m_backHistory; }
    [[nodiscard]] auto& backHistory() noexcept { return m_backHistory; }
    [[nodiscard]] const auto& forwardHistory() const noexcept { return m_forwardHistory; }
    [[nodiscard]] auto& forwardHistory() noexcept { return m_forwardHistory; }
    [[nodiscard]] const std::unordered_map<std::string, std::string>& trashUris() const noexcept {
      return m_trashUris;
    }
    [[nodiscard]] const std::unordered_map<std::string, std::string>&
    trashOriginalPaths() const noexcept {
      return m_trashOriginalPaths;
    }

    [[nodiscard]] bool loading() const noexcept { return m_loading; }
    [[nodiscard]] std::uint64_t navigationGeneration() const noexcept {
      return m_navigationGeneration;
    }
    [[nodiscard]] std::uint64_t enumerationGeneration() const noexcept {
      return m_enumerationGeneration;
    }
    [[nodiscard]] GCancellable* ensureEnumerationCancellable() {
      if (m_enumerationCancellable == nullptr)
        m_enumerationCancellable = g_cancellable_new();
      return m_enumerationCancellable;
    }
    void clearChooseFirstAfterLoad() noexcept { m_chooseFirstAfterLoad = false; }
    void clearPendingMonitorChanges() noexcept { m_pendingMonitorChanges.clear(); }
    [[nodiscard]] std::size_t pendingMonitorQueries() const noexcept {
      return m_pendingMonitorQueries;
    }
    [[nodiscard]] bool hasPendingMonitorChanges() const noexcept {
      return !m_pendingMonitorChanges.empty();
    }

    [[nodiscard]] bool showHidden() const noexcept { return m_showHidden; }
    void setShowHidden(bool value) noexcept {
      if (value != m_showHidden)
        m_revealedHiddenNames.clear();
      m_showHidden = value;
    }
    [[nodiscard]] bool foldersFirst() const noexcept { return m_foldersFirst; }
    void setFoldersFirst(bool value) noexcept { m_foldersFirst = value; }
    [[nodiscard]] bool hiddenLast() const noexcept { return m_hiddenLast; }
    void setHiddenLast(bool value) noexcept { m_hiddenLast = value; }

  private:
    friend class ::FileManagerTestAccess;

    struct FolderCount {
      std::uint64_t id;
      std::optional<std::uint64_t> items;
    };

    [[nodiscard]] FileSearchSession::Order fileOrder(bool search = false) const;
    void sortFileEntries(std::vector<FileEntry>& entries);
    std::string unprivilegedEnumerationError(const GError* error);
    void fetchNext(GFileEnumerator* enumerator, std::uint64_t generation, bool useFastContentType);
    void loadSmbWastebin(std::uint64_t generation);
    void finishEnumeration();
    void enqueueFolderCount(const std::string& path);
    void startNextFolderCount();
    void handleMonitorEvent(GFile* file, GFile* otherFile, GFileMonitorEvent event);
    void queryMonitoredFile(
        const std::filesystem::path& path,
        const std::filesystem::path& replacedPath = std::filesystem::path{}
    );
    void removeMonitoredFile(const std::filesystem::path& path);
    void enumerateArchive();
    void showArchiveEntries();

    Callbacks m_callbacks;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);

    std::filesystem::path m_path;
    bool m_browsingTrash = false;
    bool m_browsingRecent = false;
    bool m_browsingNetwork = false;
    bool m_browsingSmbServer = false;
    std::unordered_map<std::string, std::string> m_trashUris;
    std::unordered_map<std::string, std::string> m_trashOriginalPaths;
    struct SmbTrashRoot {
      std::string uri;
      std::string label;
      std::string itemId;
      bool isDirectory = false;
    };
    std::unordered_map<std::string, SmbTrashRoot> m_smbTrashRoots;
    std::vector<BrowserLocation> m_backHistory;
    std::vector<BrowserLocation> m_forwardHistory;
    struct ArchiveFallback {
      BrowserLocation origin;
      std::vector<BrowserLocation> forwardHistory;
      bool recordedHistory = false;
      std::function<bool()> openExternally;
    };
    std::optional<ArchiveFallback> m_archiveFallback;
    struct ArchiveCredentials;
    std::optional<std::string> m_archiveDirectory;
    [[nodiscard]] GFile* wastebinFile(const std::filesystem::path& path) const;
    std::shared_ptr<const archive_backend::Catalogue> m_archiveCatalogue;
    std::shared_ptr<ArchiveCredentials> m_archiveCredentials;
    std::unordered_map<std::filesystem::path, MetadataValues> m_columnMetadata;
    std::uint64_t m_metadataRevision = 0;
    std::uint64_t m_metadataSortSerial = 0;
    std::vector<FileEntry> m_entries;
    std::vector<FileEntry> m_loadingEntries;
    FileSearchSession m_search;
    SearchFilterDraft m_searchFilters;
    bool m_searchFiltersExpanded = false;
    std::string m_fzfExecutable;
    SearchMode m_defaultSearchMode = SearchMode::Contiguous;
    SearchMode m_selectedSearchMode = SearchMode::Contiguous;
    SearchSelection m_searchSelection;
    SearchOptions m_standardSearchOptions;
    GlobalSearchPolicy m_globalSearchPolicy;
    std::optional<CustomSearch> m_searchProfile;
    SearchLocations m_globalSearchExclusions;
    bool m_searchOpen = false;

    std::unordered_map<std::string, FolderCount> m_folderCounts;
    std::vector<std::pair<std::string, std::uint64_t>> m_pendingFolderCounts;
    std::uint64_t m_nextFolderCountId = 0;
    std::unordered_map<std::string, std::size_t> m_visibleSearchFolders;
    std::string m_runningFolderCountPath;
    GCancellable* m_folderCountCancellable = nullptr;
    bool m_folderCountRunning = false;

    std::vector<PendingMonitorChange> m_pendingMonitorChanges;
    std::size_t m_pendingMonitorQueries = 0;
    GFileMonitor* m_monitor = nullptr;

    std::uint64_t m_navigationGeneration = 0;
    GCancellable* m_enumerationCancellable = nullptr;
    std::uint64_t m_enumerationGeneration = 0;
    bool m_userMount = false;
    bool m_listingAfterAdministratorDisabled = false;
    bool m_administratorAccessDenied = false;
    AdminRequestId m_privilegedListingId = kInvalidAdminRequestId;
    AdminRequestId m_activePrivilegedEnumRequestId = kInvalidAdminRequestId;
    AdminRequestId m_activePrivilegedFolderCountRequestId = kInvalidAdminRequestId;
    AdminRequestId m_activePrivilegedWritableRequestId = kInvalidAdminRequestId;
    PrivilegedBackend m_privilegedBackend;
    bool m_nextEnumerateUserInitiated = false;

    bool m_active = true;
    bool m_showHidden = false;
    std::set<std::string, std::less<>> m_revealedHiddenNames;
    [[nodiscard]] bool hideEntry(std::string_view name) const noexcept {
      return !m_showHidden && name.starts_with('.') && !m_revealedHiddenNames.contains(name);
    }
    bool m_foldersFirst = true;
    bool m_hiddenLast = true;
    bool m_loading = false;
    bool m_chooseFirstAfterLoad = true;
    bool m_useFastContentType = false;

    GCancellable* m_directoryWritableCancellable = nullptr;
    std::uint64_t m_directoryWritableGeneration = 0;
    std::filesystem::path m_directoryWritablePath;
    std::optional<bool> m_directoryWritable;
    std::function<bool(const std::filesystem::path&, std::function<void(bool)>)>
        m_directoryWritableQueryHook;
  };

} // namespace filemanager

#pragma once

#include "core/timer_manager.h"
#include "filemanager/views/view_columns.h"
#include "filemanager/workspace/tab_id.h"

#include <functional>
#include <memory>
#include <set>
#include <unordered_map>

class FileManagerTestAccess;
class VirtualGridView;

namespace filemanager {
  class BrowserTab;
  class DirectorySession;
  class FileManagerSettings;

  class ColumnMetadataController {
  public:
    struct Callbacks {
      std::function<BrowserTab&()> activeTab;
      std::function<FileDialogSortField()> sortField;
      std::function<bool()> canReorder;
      std::function<void(bool reordered)> rowsChanged;
    };

    ColumnMetadataController(FileManagerSettings& settings, Callbacks callbacks);
    ~ColumnMetadataController();
    void update(
        VirtualGridView* grid,
        std::span<const ViewColumn> listColumns,
        FileDialogSortOrder direction
    );
    void reset();
    void applyCacheBudget();
    void requestCacheInfo(
        bool clear,
        std::function<void(nythera::metadata::Service::CacheInfo)> callback
    );
    [[nodiscard]] bool needsRefresh(const DirectorySession& session) const;

  private:
    friend class ::FileManagerTestAccess;
    void request();
    void dispatch();

    struct Plan {
      TabId tab;
      std::uint64_t revision;
      nythera::metadata::Scope scope;
      bool persistent;
      bool prefetch;
      bool searching = false;
      bool foldersFirst = true;
      bool hiddenLast = true;
      std::size_t count = 0;
      std::vector<nythera::metadata::Role> roles;
      std::vector<std::pair<std::size_t, std::filesystem::path>> visible;
      FileDialogSortOrder direction = FileDialogSortOrder::Ascending;
      std::optional<nythera::metadata::Role> sort;
      bool operator==(const Plan&) const = default;
      [[nodiscard]] bool sameSort(const Plan& other) const {
        return tab == other.tab
            && revision == other.revision
            && count == other.count
            && sort == other.sort
            && direction == other.direction
            && foldersFirst == other.foldersFirst
            && hiddenLast == other.hiddenLast;
      }
    };

    FileManagerSettings& m_settings;
    Callbacks m_callbacks;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
    std::shared_ptr<nythera::metadata::Service> m_service;
    nythera::metadata::Service::Client m_client = 0;
    std::optional<Plan> m_plan;
    std::optional<Plan> m_sorted;
    std::unordered_map<std::filesystem::path, std::set<nythera::metadata::Role>> m_completed;
    std::unordered_map<std::string, std::filesystem::path> m_pending;
    Timer m_debounce;
    Timer m_dispatch;
    bool m_rowsDirty = false;
    bool m_sortPending = false;
  };
} // namespace filemanager

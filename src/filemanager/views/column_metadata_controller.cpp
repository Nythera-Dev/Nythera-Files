#include "filemanager/views/column_metadata_controller.h"

#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/performance_policy.h"
#include "filemanager/metadata_extractors.h"
#include "filemanager/workspace/browser_tab.h"
#include "ui/controls/virtual_grid_view.h"

#include <algorithm>
#include <chrono>

using namespace std::chrono_literals;
namespace metadata = nythera::metadata;
using filemanager::ColumnMetadataController;

namespace filemanager {
  std::shared_ptr<metadata::Service> applicationMetadata(int budgetMiB) {
    static std::weak_ptr<metadata::Service> existing;
    if (auto service = existing.lock())
      return service;
    auto service = std::make_shared<metadata::Service>(
        std::filesystem::path(g_get_user_cache_dir()) / "nythera-files" / "metadata-v1.sqlite3",
        filemanager::applicationWorkScheduler(),
        filemanager::applicationMetadataExtractors()
    );
    if (budgetMiB != 100)
      service->setCacheBudget(static_cast<std::int64_t>(budgetMiB) * 1024 * 1024);
    existing = service;
    return service;
  }

  bool metadataRoleApplies(const FileEntry& entry, metadata::Role role) {
    using enum metadata::Role;
    if (role == MimeType || role == Path || role == Folder || role == Extension)
      return true;
    if (role == Link)
      return entry.isSymlink;
    if (role >= Deleted)
      return true;
    if (entry.isDir || entry.isSymlink)
      return false;
    const auto& mime = entry.type;
    const bool unknown = mime.empty() || mime == "application/octet-stream";
    if (role >= PhotoDate && role <= Orientation)
      return unknown || mime.starts_with("image/");
    if (role >= Album && role <= Track)
      return unknown || mime.starts_with("audio/");
    if (role >= AspectRatio && role <= VideoCodec)
      return unknown || mime.starts_with("video/") || entry.absPath.extension() == ".y4m";
    return unknown || mime.starts_with("text/") || mime.starts_with("application/");
  }
} // namespace filemanager

ColumnMetadataController::ColumnMetadataController(
    FileManagerSettings& settings,
    Callbacks callbacks
)
    : m_settings(settings), m_callbacks(std::move(callbacks)) {}

ColumnMetadataController::~ColumnMetadataController() {
  *m_alive = false;
  reset();
}

bool ColumnMetadataController::needsRefresh(const DirectorySession& session) const {
  return m_plan && m_plan->revision != session.metadataRevision();
}

void ColumnMetadataController::reset() {
  m_debounce.stop();
  m_dispatch.stop();
  if (m_service && m_client)
    m_service->removeClient(m_client);
  m_client = 0;
  m_plan.reset();
  m_sorted.reset();
  m_completed.clear();
  m_pending.clear();
  m_sortPending = false;
  m_rowsDirty = false;
}

void ColumnMetadataController::applyCacheBudget() {
  if (!m_service)
    m_service = applicationMetadata(m_settings.metadataCacheMiB());
  m_service->setCacheBudget(static_cast<std::int64_t>(m_settings.metadataCacheMiB()) * 1024 * 1024);
}

void ColumnMetadataController::requestCacheInfo(
    bool clear,
    std::function<void(metadata::Service::CacheInfo)> callback
) {
  if (!m_service) {
    m_service = applicationMetadata(m_settings.metadataCacheMiB());
  }
  m_service->requestCacheInfo(clear, std::move(callback));
}

void ColumnMetadataController::update(
    VirtualGridView* grid,
    std::span<const ViewColumn> listColumns,
    FileDialogSortOrder direction
) {
  auto& tab = m_callbacks.activeTab();
  auto& session = tab.session;
  const auto scope = m_settings.metadataScope();
  if (!grid
      || session.browsingArchive()
      || session.loading()
      || m_callbacks.activeTab().hasActiveAdminSession()
      || scope == metadata::Scope::Never) {
    if (m_plan) {
      reset();
      m_callbacks.activeTab().session.clearColumnMetadata();
      m_callbacks.rowsChanged(false);
    }
    return;
  }

  Plan plan{
      .tab = m_callbacks.activeTab().id,
      .revision = session.metadataRevision(),
      .scope = scope,
      .persistent = m_settings.metadataCache(),
      .prefetch = m_settings.metadataPrefetch(),
  };
  for (const auto column : listColumns)
    if (const auto role = filemanager::metadataRole(column);
        role && filemanager::columnNeedsExtraction(*role))
      plan.roles.push_back(*role);
  if (const auto column = filemanager::metadataSortColumn(m_callbacks.sortField())) {
    const auto role = *filemanager::metadataRole(*column);
    if (filemanager::columnNeedsExtraction(role))
      plan.sort = role;
  }
  if (plan.roles.empty() && !plan.sort) {
    if (m_plan)
      reset();
    return;
  }

  // The same visible range also drives Files' thumbnail and folder-count prioritization.
  const auto& entries = session.entries();
  plan.count = entries.size();
  plan.direction = direction;
  plan.foldersFirst = session.foldersFirst();
  plan.hiddenLast = session.hiddenLast();
  plan.searching = session.search().status() == filemanager::FileSearchSession::Status::Searching;
  grid->visitVisibleTiles([&](Node&, std::size_t index) {
    if (index < entries.size())
      plan.visible.emplace_back(index, entries[index].absPath);
  });
  std::ranges::sort(plan.visible);
  if ((plan.visible.empty() && !plan.sort) || m_plan == plan)
    return;

  if (m_plan && (m_plan->tab != plan.tab || m_plan->revision != plan.revision)) {
    reset();
  }
  m_plan = std::move(plan);
  m_debounce.start(150ms, [this] { request(); });
}

void ColumnMetadataController::request() {
  if (!m_plan)
    return;
  const auto plan = *m_plan;
  auto& session = m_callbacks.activeTab().session;
  if (m_callbacks.activeTab().id != plan.tab || session.metadataRevision() != plan.revision)
    return;
  const auto& entries = session.entries();
  std::vector<metadata::Request> requests;
  m_pending.clear();
  auto add = [&](std::size_t index, metadata::Priority priority) {
    auto roles = priority == metadata::Priority::Sort ? std::vector<metadata::Role>{} : plan.roles;
    if (plan.sort && !std::ranges::contains(roles, *plan.sort))
      roles.push_back(*plan.sort);
    const auto& entry = entries[index];
    const auto completed = m_completed.find(entry.absPath);
    std::erase_if(roles, [&](auto role) {
      return !metadataRoleApplies(entry, role)
          || (completed != m_completed.end() && completed->second.contains(role));
    });
    if (roles.empty())
      return;
    const auto trash = session.trashUris().find(entry.absPath.string());
    const auto location =
        trash == session.trashUris().end() ? entry.absPath.string() : trash->second;
    if (!m_pending.try_emplace(location, entry.absPath).second)
      return;
    requests.push_back({
        .location = location,
        .mime = entry.type,
        .roles = std::move(roles),
        .scope = plan.scope,
        .priority = priority,
        .persistent = plan.persistent && !session.browsingTrash(),
        .revision = plan.revision,
    });
  };
  for (const auto& [index, path] : plan.visible)
    if (index < entries.size() && entries[index].absPath == path)
      add(index, metadata::Priority::Visible);
  if (plan.prefetch && !plan.visible.empty()) {
    const auto end = std::min(entries.size(), plan.visible.back().first + 1 + plan.visible.size());
    for (auto index = plan.visible.back().first + 1; index < end; ++index)
      add(index, metadata::Priority::Prefetch);
  }
  const bool needFullSort = plan.sort && (!m_sorted || !plan.sameSort(*m_sorted));
  if (needFullSort)
    for (std::size_t i = 0; i < entries.size(); ++i)
      add(i, metadata::Priority::Sort);

  if (!m_service && requests.empty())
    return;
  if (!m_service) {
    m_service = applicationMetadata(m_settings.metadataCacheMiB());
  }
  if (!m_client)
    m_client = m_service->addClient();
  m_service->submit(
      m_client,
      std::move(requests),
      [this, tab = plan.tab](const metadata::Request& request, metadata::Values values) {
        auto& current = m_callbacks.activeTab().session;
        if (m_callbacks.activeTab().id != tab || current.metadataRevision() != request.revision)
          return;
        const auto found = m_pending.find(request.location);
        if (found == m_pending.end())
          return;
        const auto path = found->second;
        auto& completed = m_completed[path];
        completed.insert(request.roles.begin(), request.roles.end());
        if (!values.empty()) {
          if (const auto* existing = current.columnMetadata(path))
            values.insert(existing->begin(), existing->end());
          current.setColumnMetadata(path, std::move(values));
          m_rowsDirty = true;
        }
        m_pending.erase(found);
      }
  );
  m_sortPending = needFullSort && !plan.searching;
  if (!m_dispatch.active())
    m_dispatch.startRepeating(40ms, [this] { dispatch(); });
}

void ColumnMetadataController::dispatch() {
  m_service->dispatch();
  const bool sameView = m_plan
      && m_callbacks.activeTab().id == m_plan->tab
      && m_callbacks.activeTab().session.metadataRevision() == m_plan->revision;
  if (!sameView) {
    reset();
    return;
  }
  if (m_sortPending
      && m_pending.empty()
      && m_callbacks.activeTab().session.search().settledForMetadataSort()
      && m_callbacks.canReorder()) {
    if (const auto column = filemanager::metadataSortColumn(m_callbacks.sortField());
        column && filemanager::metadataRole(*column) == m_plan->sort) {
      m_sorted = m_plan;
      m_callbacks.activeTab().session.sortMetadata(
          [this, alive = std::weak_ptr<bool>(m_alive), sort = *m_plan] {
            const auto current = alive.lock();
            if (!current
                || !*current
                || !m_plan
                || m_callbacks.activeTab().id != sort.tab
                || !sort.sameSort(*m_plan))
              return false;
            if (!m_callbacks.canReorder()) {
              m_sorted.reset();
              m_sortPending = true;
              if (!m_dispatch.active())
                m_dispatch.startRepeating(40ms, [this] { dispatch(); });
              return false;
            }
            return true;
          },
          [this] { m_callbacks.rowsChanged(true); }
      );
    }
    m_sortPending = false;
  }
  if (m_rowsDirty) {
    m_rowsDirty = false;
    m_callbacks.rowsChanged(false);
  }
  if (m_pending.empty() && !m_sortPending)
    m_dispatch.stop();
}

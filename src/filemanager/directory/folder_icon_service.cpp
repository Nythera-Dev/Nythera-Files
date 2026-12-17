#include "filemanager/directory/folder_icon_service.h"

#include "core/files/work_scheduler.h"
#include "core/log.h"
#include "filemanager/config/performance_policy.h"

#include <algorithm>
#include <utility>

namespace filemanager::folder_icons {
  namespace {
    constexpr std::size_t maxWatchedFolders = 128;
    constexpr Logger log("folder-icons");
    constexpr auto mutationLane = "folder-icon-mutations";

    void post(std::function<void()> callback) {
      g_idle_add_full(
          G_PRIORITY_DEFAULT,
          [](gpointer data) -> gboolean {
            (*static_cast<std::function<void()>*>(data))();
            return G_SOURCE_REMOVE;
          },
          new std::function<void()>(std::move(callback)),
          [](gpointer data) { delete static_cast<std::function<void()>*>(data); }
      );
    }

    void unwatch(GFileMonitor* monitor, gpointer owner) {
      g_signal_handlers_disconnect_by_data(monitor, owner);
      g_file_monitor_cancel(monitor);
      g_object_unref(monitor);
    }

    std::filesystem::path localPath(GFile* file) {
      if (!file)
        return {};
      g_autofree gchar* path = g_file_get_path(file);
      return path ? std::filesystem::path(path) : std::filesystem::path{};
    }
  } // namespace

  FolderIconService::FolderIconService(
      std::filesystem::path database,
      std::function<void()> changed
  )
      : m_store(std::make_shared<FolderIconStore>(database)),
        m_scheduler(applicationWorkScheduler()),
        m_changed(std::move(changed)),
        m_database(std::move(database)) {
    if (m_database.empty())
      return;
    g_autoptr(GFile) parent = g_file_new_for_path(m_database.parent_path().c_str());
    m_databaseMonitor =
        g_file_monitor_directory(parent, G_FILE_MONITOR_WATCH_MOVES, nullptr, nullptr);
    if (m_databaseMonitor) {
      g_signal_connect(
          m_databaseMonitor,
          "changed",
          G_CALLBACK(
              +[](GFileMonitor*, GFile* file, GFile* other, GFileMonitorEvent, gpointer data) {
                auto& self = *static_cast<FolderIconService*>(data);
                if (localPath(file) == self.m_database || localPath(other) == self.m_database)
                  self.scheduleRefresh();
              }
          ),
          this
      );
    }
  }

  FolderIconService::~FolderIconService() {
    if (m_refreshSource)
      g_source_remove(m_refreshSource);
    if (m_databaseMonitor)
      unwatch(m_databaseMonitor, this);
    for (const auto& watch : m_watches)
      unwatch(watch.monitor, this);
  }

  void FolderIconService::resolve(std::filesystem::path path, Read completed) {
    if (!path.is_absolute()) {
      completed({});
      return;
    }
    path = path.lexically_normal();
    auto [it, inserted] = m_pending.try_emplace(path);
    it->second.push_back(std::move(completed));
    if (inserted)
      startLookup(path);
  }

  void FolderIconService::startLookup(const std::filesystem::path& path) {
    const auto generation = m_generation;
    const auto existing = std::ranges::find(m_watches, path, &Watch::directory);
    const bool needsWatch = existing == m_watches.end();
    if (!needsWatch)
      m_watches.splice(m_watches.begin(), m_watches, existing);
    m_scheduler->submit(
        nythera::files::WorkPriority::Normal,
        {},
        [store = m_store, weak = weak_from_this(), path, generation, needsWatch](auto&) {
          auto icons = store->resolve(path);
          std::shared_ptr<GFileMonitor> monitor;
          if (needsWatch) {
            g_autoptr(GFile) folder = g_file_new_for_path(path.c_str());
            if (auto* created =
                    g_file_monitor_directory(folder, G_FILE_MONITOR_WATCH_MOVES, nullptr, nullptr))
              monitor = std::shared_ptr<GFileMonitor>(created, g_object_unref);
          }
          post([weak, path, generation, monitor = std::move(monitor), icons = std::move(icons)] {
            auto service = weak.lock();
            if (!service)
              return;
            if (monitor)
              service->watch(path, monitor.get());
            if (service->m_generation != generation) {
              service->startLookup(path);
              return;
            }
            auto pending = service->m_pending.extract(path);
            for (auto& callback : pending.mapped())
              callback(icons);
          });
        }
    );
  }

  void FolderIconService::apply(
      std::filesystem::path path,
      std::optional<IconAssociation> association,
      StoragePreference preference,
      Written completed
  ) {
    m_scheduler->submit(
        nythera::files::WorkPriority::Interactive,
        {mutationLane},
        [store = m_store,
         weak = weak_from_this(),
         path = std::move(path),
         association = std::move(association),
         preference,
         completed = std::move(completed)](auto&) mutable {
          g_autoptr(GError) error = nullptr;
          const bool ok = association ? store->set(path, *association, preference, &error)
                                      : store->restoreDefault(path, &error);
          post([weak,
                ok,
                message = std::string(error ? error->message : ""),
                completed = std::move(completed)] mutable {
            if (auto service = weak.lock()) {
              // A two-source write can change artwork even when one source failed.
              service->refresh();
              completed(ok, std::move(message));
            }
          });
        }
    );
  }

  void FolderIconService::remap(std::filesystem::path oldPath, std::filesystem::path newPath) {
    if (!oldPath.is_absolute() || !newPath.is_absolute() || oldPath == newPath)
      return;
    m_scheduler->submit(
        nythera::files::WorkPriority::Interactive,
        {mutationLane},
        [store = m_store,
         weak = weak_from_this(),
         oldPath = std::move(oldPath),
         newPath = std::move(newPath)](auto&) {
          g_autoptr(GError) error = nullptr;
          if (!store->remapMovedPath(oldPath, newPath, &error))
            log.warn("Could not move folder icon associations: {}", error ? error->message : "");
          post([weak] {
            if (auto service = weak.lock())
              service->scheduleRefresh();
          });
        }
    );
  }

  void FolderIconService::watch(const std::filesystem::path& directory, GFileMonitor* monitor) {
    const auto current = std::ranges::find(m_watches, directory, &Watch::directory);
    if (current != m_watches.end()) {
      m_watches.splice(m_watches.begin(), m_watches, current);
      return;
    }
    g_signal_connect(
        monitor,
        "changed",
        G_CALLBACK(
            +[](GFileMonitor*, GFile* file, GFile* other, GFileMonitorEvent event, gpointer data) {
              // These are the changes that can alter .directory or KDE's empty-folder test.
              const auto name = localPath(file).filename().native();
              const auto otherName = localPath(other).filename().native();
              const bool structureChanged = event == G_FILE_MONITOR_EVENT_CREATED
                  || event == G_FILE_MONITOR_EVENT_DELETED
                  || event == G_FILE_MONITOR_EVENT_MOVED
                  || event == G_FILE_MONITOR_EVENT_RENAMED
                  || event == G_FILE_MONITOR_EVENT_MOVED_IN
                  || event == G_FILE_MONITOR_EVENT_MOVED_OUT;
              const auto visibleName = [](const auto& leaf) {
                return !leaf.empty() && !leaf.starts_with('.');
              };
              if (name == ".directory"
                  || otherName == ".directory"
                  || (structureChanged && (visibleName(name) || visibleName(otherName))))
                static_cast<FolderIconService*>(data)->scheduleRefresh();
            }
        ),
        this
    );
    m_watches.push_front({directory, G_FILE_MONITOR(g_object_ref(monitor))});
    if (m_watches.size() > maxWatchedFolders) {
      unwatch(m_watches.back().monitor, this);
      m_watches.pop_back();
    }
  }

  void FolderIconService::scheduleRefresh() {
    if (m_refreshSource)
      return;
    m_refreshSource = g_timeout_add(
        120,
        [](gpointer data) -> gboolean {
          auto& service = *static_cast<FolderIconService*>(data);
          service.m_refreshSource = 0;
          service.refresh();
          return G_SOURCE_REMOVE;
        },
        this
    );
  }

  void FolderIconService::refresh() {
    ++m_generation;
    m_store->invalidate();
    m_changed();
  }
} // namespace filemanager::folder_icons

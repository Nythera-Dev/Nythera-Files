#include "filemanager/search/search_history_store.h"

#include "config/atomic_file.h"
#include "core/log.h"
#include "filemanager/config/runtime_file_lock.h"
#include "util/string_utils.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>
#include <sstream>
#include <utility>

namespace filemanager {

  namespace {
    constexpr Logger kLog("search-history");
    constexpr std::size_t kMaxSearchHistoryEntries = 100;
  } // namespace

  SearchHistoryStore::SearchHistoryStore(std::filesystem::path storagePath)
      : m_storagePath(std::move(storagePath)), m_lockPath(m_storagePath) {}

  void SearchHistoryStore::setStoragePath(std::filesystem::path storagePath) {
    m_storagePath = std::move(storagePath);
    m_lockPath = m_storagePath;
  }

  std::int64_t SearchHistoryStore::currentEpochSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch()
    )
        .count();
  }

  std::optional<std::int64_t> SearchHistoryStore::retentionWindowSeconds() const noexcept {
    switch (m_retention) {
    case RecentRetention::Days7:
      return 7LL * 86400LL;
    case RecentRetention::Days30:
      return 30LL * 86400LL;
    case RecentRetention::Days90:
      return 90LL * 86400LL;
    case RecentRetention::Indefinite:
      return std::nullopt;
    }
    return 30LL * 86400LL;
  }

  bool SearchHistoryStore::load() {
    m_entries.clear();
    if (m_storagePath.empty())
      return false;
    std::ifstream in(m_storagePath);
    if (!in)
      return false;
    try {
      std::stringstream buf;
      buf << in.rdbuf();
      const auto root = nlohmann::json::parse(buf.str());
      if (!root.is_object())
        return false;
      if (const auto it = root.find("queries"); it != root.end() && it->is_array()) {
        for (const auto& entry : *it) {
          if (!entry.is_object())
            continue;
          const auto query = StringUtils::trim(entry.value("query", std::string{}));
          const auto ts = entry.value("last_used", std::int64_t{0});
          if (query.empty())
            continue;
          if (auto existing = std::ranges::find(m_entries, query, &SearchHistoryEntry::query);
              existing != m_entries.end()) {
            existing->lastUsedSec = std::max(existing->lastUsedSec, ts);
          } else {
            m_entries.push_back({query, ts});
          }
        }
      }
      prune(currentEpochSeconds());
      return true;
    } catch (const std::exception& e) {
      kLog.warn("failed to parse search history '{}': {}", m_storagePath.string(), e.what());
      return false;
    }
  }

  bool SearchHistoryStore::save() const {
    if (m_storagePath.empty())
      return false;
    try {
      nlohmann::json queriesJson = nlohmann::json::array();
      for (const auto& entry : m_entries) {
        queriesJson.push_back({
            {"query", entry.query},
            {"last_used", entry.lastUsedSec},
        });
      }
      nlohmann::json root = {
          {"version", 1},
          {"queries", std::move(queriesJson)},
      };
      std::error_code ec;
      if (m_storagePath.has_parent_path())
        std::filesystem::create_directories(m_storagePath.parent_path(), ec);
      return writeTextFileAtomic(m_storagePath, root.dump(2) + "\n");
    } catch (const std::exception& e) {
      kLog.warn("failed to save search history '{}': {}", m_storagePath.string(), e.what());
      return false;
    }
  }

  bool SearchHistoryStore::update(const std::function<bool(SearchHistoryStore&)>& mutate) {
    const RuntimeFileLock lock = m_lockPath == m_storagePath
        ? RuntimeFileLock(m_storagePath)
        : RuntimeFileLock::acquireLockFile(m_lockPath);
    if (!lock)
      return false;
    if (!load()) {
      std::error_code error;
      if (std::filesystem::exists(m_storagePath, error) || error)
        return false;
    }
    return mutate(*this) && save();
  }

  void SearchHistoryStore::prune(std::int64_t nowSec) {
    if (const auto window = retentionWindowSeconds()) {
      const std::int64_t cutoff = nowSec - *window;
      std::erase_if(m_entries, [cutoff](const SearchHistoryEntry& entry) {
        return entry.lastUsedSec < cutoff;
      });
    }
    std::ranges::stable_sort(m_entries, [](const auto& a, const auto& b) {
      if (a.lastUsedSec != b.lastUsedSec)
        return a.lastUsedSec > b.lastUsedSec;
      return a.query < b.query;
    });
    if (m_entries.size() > kMaxSearchHistoryEntries)
      m_entries.resize(kMaxSearchHistoryEntries);
  }

  bool SearchHistoryStore::recordQuery(std::string_view query, std::int64_t nowSec) {
    const auto trimmed = StringUtils::trim(query);
    if (trimmed.empty())
      return false;
    if (auto existing = std::ranges::find(m_entries, trimmed, &SearchHistoryEntry::query);
        existing != m_entries.end()) {
      existing->lastUsedSec = std::max(existing->lastUsedSec, nowSec);
    } else {
      m_entries.push_back({trimmed, nowSec});
    }
    prune(nowSec);
    return true;
  }

  std::vector<std::string>
  SearchHistoryStore::recentQueries(std::size_t limit, std::int64_t nowSec) const {
    if (limit == 0)
      return {};
    const auto window = retentionWindowSeconds();
    const std::int64_t cutoff =
        window ? (nowSec - *window) : std::numeric_limits<std::int64_t>::min();
    std::vector<SearchHistoryEntry> filtered;
    filtered.reserve(m_entries.size());
    for (const auto& entry : m_entries) {
      if (entry.lastUsedSec >= cutoff)
        filtered.push_back(entry);
    }
    std::ranges::stable_sort(filtered, [](const auto& a, const auto& b) {
      if (a.lastUsedSec != b.lastUsedSec)
        return a.lastUsedSec > b.lastUsedSec;
      return a.query < b.query;
    });
    std::vector<std::string> queries;
    const std::size_t count = std::min(limit, filtered.size());
    queries.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
      queries.push_back(filtered[i].query);
    return queries;
  }

  bool SearchHistoryStore::clear() {
    m_entries.clear();
    return true;
  }

} // namespace filemanager

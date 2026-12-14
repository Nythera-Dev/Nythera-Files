#pragma once

#include "filemanager/config/file_manager_settings.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace filemanager {

  struct SearchHistoryEntry {
    std::string query;
    std::int64_t lastUsedSec = 0;

    bool operator==(const SearchHistoryEntry&) const = default;
  };

  class SearchHistoryStore {
  public:
    explicit SearchHistoryStore(std::filesystem::path storagePath = {});

    void setStoragePath(std::filesystem::path storagePath);
    void setLockPath(std::filesystem::path lockPath) { m_lockPath = std::move(lockPath); }
    [[nodiscard]] const std::filesystem::path& storagePath() const noexcept {
      return m_storagePath;
    }

    void setRetention(RecentRetention retention) noexcept { m_retention = retention; }
    [[nodiscard]] RecentRetention retention() const noexcept { return m_retention; }

    bool load();
    bool save() const;
    bool update(const std::function<bool(SearchHistoryStore&)>& mutate);
    void prune(std::int64_t nowSec = currentEpochSeconds());

    bool recordQuery(std::string_view query, std::int64_t nowSec = currentEpochSeconds());
    [[nodiscard]] std::vector<std::string>
    recentQueries(std::size_t limit = 20, std::int64_t nowSec = currentEpochSeconds()) const;
    bool clear();

    [[nodiscard]] const std::vector<SearchHistoryEntry>& entries() const noexcept {
      return m_entries;
    }
    [[nodiscard]] static std::int64_t currentEpochSeconds();

  private:
    [[nodiscard]] std::optional<std::int64_t> retentionWindowSeconds() const noexcept;

    std::filesystem::path m_storagePath;
    std::filesystem::path m_lockPath;
    RecentRetention m_retention = RecentRetention::Days30;
    std::vector<SearchHistoryEntry> m_entries;
  };

} // namespace filemanager

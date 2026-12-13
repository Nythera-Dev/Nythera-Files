#pragma once

#include "core/timer_manager.h"
#include "filemanager/directory/folder_size.h"
#include "filemanager/workspace/tab_id.h"

#include <functional>
#include <optional>
#include <string>
#include <unordered_set>

namespace filemanager {

  class StatusSelectionSize {
  public:
    explicit StatusSelectionSize(std::function<void()> changed);
    ~StatusSelectionSize();

    void update(TabId tab, const std::unordered_set<std::string>& paths);
    void reset();
    [[nodiscard]] const std::optional<FolderSizeResult>& result() const { return m_result; }

  private:
    std::function<void()> m_changed;
    Timer m_debounce;
    TabId m_tab = kInvalidTabId;
    std::unordered_set<std::string> m_paths;
    GCancellable* m_cancel = nullptr;
    std::optional<FolderSizeResult> m_result;
  };

} // namespace filemanager

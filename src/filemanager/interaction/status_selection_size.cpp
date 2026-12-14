#include "filemanager/interaction/status_selection_size.h"

#include <chrono>
#include <utility>

namespace filemanager {

  StatusSelectionSize::StatusSelectionSize(std::function<void()> changed)
      : m_changed(std::move(changed)) {}

  StatusSelectionSize::~StatusSelectionSize() { reset(); }

  void StatusSelectionSize::reset() {
    m_debounce.stop();
    if (m_cancel) {
      g_cancellable_cancel(m_cancel);
      g_clear_object(&m_cancel);
    }
    m_tab = kInvalidTabId;
    m_paths.clear();
    m_result.reset();
  }

  void StatusSelectionSize::update(TabId tab, const std::unordered_set<std::string>& paths) {
    if (m_tab == tab && m_paths == paths)
      return;
    reset();
    if (paths.empty())
      return;

    m_tab = tab;
    m_paths = paths;
    // Keyboard movement, rubber banding and edits can replace the selection many times per second.
    m_debounce.start(std::chrono::milliseconds(120), [this] {
      std::vector<std::filesystem::path> selected(m_paths.begin(), m_paths.end());
      m_cancel = g_cancellable_new();
      calculateSelectionSizeAsync(std::move(selected), m_cancel, [this](FolderSizeResult size) {
        // Reset and destruction both cancel the task, including a completion already queued for
        // delivery.
        if (size.cancelled)
          return;
        g_clear_object(&m_cancel);
        m_result = std::move(size);
        m_changed();
      });
    });
  }

} // namespace filemanager

#pragma once

#include "filemanager/integrations/document_templates.h"
#include "filemanager/operations/file_operation_manager.h"
#include "filemanager/workspace/tab_manager.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <unordered_map>
#include <vector>

class FileManagerTestAccess;
class InputArea;
class InputDispatcher;
class ToplevelSurface;
class WaylandConnection;

namespace filemanager {
  class WorkspaceController;

  // Owns the inline rename/create workflow and its asynchronous bookkeeping.
  class InlineEditController {
  public:
    struct Callbacks {
      std::function<ToplevelSurface*()> surface;
      std::function<bool()> currentDirectoryWritable;
      std::function<std::vector<std::string>()> selectedPaths;
      std::function<void(std::string)> status;
      std::function<void()> clearTypeahead;
      std::function<std::optional<document_templates::Entry>(int)> documentTemplate;
      std::function<void(const std::filesystem::path&)> enumerate;
    };

    InlineEditController(
        TabManager& tabs,
        WorkspaceController& workspace,
        FileOperationManager& operations,
        InputDispatcher& dispatcher,
        WaylandConnection& wayland,
        Callbacks callbacks
    );

    InlineEditController(const InlineEditController&) = delete;
    InlineEditController& operator=(const InlineEditController&) = delete;

    [[nodiscard]] bool renaming() const noexcept { return m_renamePath.has_value(); }
    [[nodiscard]] InputArea* editor() const noexcept { return m_inlineEditArea; }
    [[nodiscard]] bool hasPendingRename() const noexcept {
      return m_pendingInlineRenamePath.has_value();
    }
    void beginRename();
    void beginRenamePath(const std::filesystem::path& path);
    void scheduleRename(const std::filesystem::path& path) { m_pendingInlineRenamePath = path; }
    void cancelRename();
    void createNewItem(int id);

    // Called for the matching operation callback. adminContextCurrent is the
    // coordinator's existing session/context check for privileged operations.
    void operationFinished(
        const FileOperationManager::Operation& operation,
        bool adminContextCurrent = false
    );
    void deferRefresh(TabId tabId);
    void beforeTabSwitch(BrowserTab& outgoing);
    void beforeNavigate(bool pathChanged, bool searchOpen);
    void beforeAdministratorModeEnds();
    void retryPendingRename();

    // The caller filters pointer type/button. Returns true if an outside press
    // submitted the current editor.
    bool handleOutsidePress(float x, float y);

  private:
    friend class ::FileManagerTestAccess;

    struct CreateRequest {
      TabId tabId = kInvalidTabId;
      std::uint64_t navigation = 0;
      std::filesystem::path destination;
    };
    struct RenameTarget {
      std::uint64_t operationId = 0;
      TabId tabId = kInvalidTabId;
      std::filesystem::path source;
    };

    void setStatus(std::string text) const;
    void resetEditorState() noexcept;

    TabManager& m_tabs;
    WorkspaceController& m_workspace;
    FileOperationManager& m_operations;
    InputDispatcher& m_dispatcher;
    WaylandConnection& m_wayland;
    Callbacks m_callbacks;
    std::optional<RenameTarget> m_inlineRenameTarget;
    std::unordered_map<std::uint64_t, CreateRequest> m_createRequests;
    std::optional<std::filesystem::path> m_renamePath;
    std::optional<std::filesystem::path> m_pendingInlineRenamePath;
    InputArea* m_inlineEditArea = nullptr;
    bool m_refreshAfterRename = false;
  };
} // namespace filemanager

#include "filemanager/interaction/inline_edit_controller.h"

#include "filemanager/admin/admin_session_client.h"
#include "filemanager/directory/directory_session.h"
#include "filemanager/interaction/file_interaction.h"
#include "filemanager/menus/menu_ids.h"
#include "filemanager/operations/file_creation.h"
#include "filemanager/views/file_list_header.h"
#include "filemanager/workspace/workspace_controller.h"
#include "render/scene/input_area.h"
#include "ui/controls/virtual_grid_view.h"
#include "wayland/toplevel_surface.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <cerrno>
#include <glib.h>
#include <linux/input-event-codes.h>
#include <ranges>
#include <sys/stat.h>
#include <utility>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace filemanager {

  InlineEditController::InlineEditController(
      TabManager& tabs,
      WorkspaceController& workspace,
      FileOperationManager& operations,
      InputDispatcher& dispatcher,
      WaylandConnection& wayland,
      Callbacks callbacks
  )
      : m_tabs(tabs),
        m_workspace(workspace),
        m_operations(operations),
        m_dispatcher(dispatcher),
        m_wayland(wayland),
        m_callbacks(std::move(callbacks)) {}

  void InlineEditController::setStatus(std::string text) const {
    if (m_callbacks.status)
      m_callbacks.status(std::move(text));
  }

  void InlineEditController::beginRename() {
    auto& tab = m_tabs.activeTab();
    if (!tab.capabilities().canRename) {
      if (tab.session.browsingTrash())
        setStatus("This action is unavailable in Wastebin");
      else if (tab.hasActiveAdminSession() && tab.session.loading())
        setStatus("Wait for the folder listing to finish");
      else if (!m_callbacks.currentDirectoryWritable || !m_callbacks.currentDirectoryWritable())
        setStatus("This directory is read-only");
      else
        setStatus("This action is currently unavailable");
      return;
    }
    const auto paths =
        m_callbacks.selectedPaths ? m_callbacks.selectedPaths() : std::vector<std::string>{};
    if (!paths.empty())
      beginRenamePath(paths.front());
  }

  void InlineEditController::beginRenamePath(const std::filesystem::path& path) {
    auto& tab = m_tabs.activeTab();
    auto& session = tab.session;
    const auto tabId = tab.id;
    if (session.browsingTrash()) {
      setStatus("This action is unavailable in Wastebin");
      return;
    }
    if (!tab.capabilities().canRename) {
      if (tab.hasActiveAdminSession() && session.loading()) {
        m_pendingInlineRenamePath = path;
        return;
      }
      setStatus(
          !m_callbacks.currentDirectoryWritable || !m_callbacks.currentDirectoryWritable()
              ? "This directory is read-only"
              : "This action is currently unavailable"
      );
      return;
    }
    auto* grid = m_workspace.activeGrid();
    auto* surface = m_callbacks.surface ? m_callbacks.surface() : nullptr;
    if (!grid || !surface || m_inlineRenameTarget)
      return;
    const bool isAdminTab = tab.hasActiveAdminSession();
    if (isAdminTab && m_operations.administratorOperationActive(tabId)) {
      setStatus("Wait for the current Administrator operation to finish");
      return;
    }
    if (!session.search().active() && path.parent_path() != session.path()) {
      m_pendingInlineRenamePath.reset();
      return;
    }
    const auto found = std::ranges::find(session.entries(), path, &FileEntry::absPath);
    if (found == session.entries().end()) {
      if (session.loading())
        m_pendingInlineRenamePath = path;
      else
        setStatus("The item is no longer available");
      return;
    }
    const auto adminSessionGen = tab.adminSession.sessionGeneration();
    const auto navGen = session.navigationGeneration();
    const bool entryHasIdentity = found->hasIdentity;
    const bool entryIsDirectory = found->isDir;
    const std::uint64_t entryDevice = found->device;
    const std::uint64_t entryInode = found->inode;
    const auto index = static_cast<std::size_t>(found - session.entries().begin());
    m_wayland.stopKeyRepeat();
    if (m_callbacks.clearTypeahead)
      m_callbacks.clearTypeahead();
    grid->setSelectedIndex(index, false);
    grid->scrollToIndex(index);
    m_workspace.activeListHeader().revealColumn(ViewColumn::Name);
    m_renamePath = path;
    const auto stablePath = path.string();
    InputArea* editArea = grid->beginInlineEdit(
        index,
        stablePath,
        path.filename().string(),
        [this,
         path,
         tabId,
         isAdminTab,
         adminSessionGen,
         navGen,
         entryHasIdentity,
         entryIsDirectory,
         entryDevice,
         entryInode](const std::string& newName) {
          if (newName.empty()) {
            setStatus(
                entryIsDirectory ? "A folder name cannot be empty." : "A file name cannot be empty."
            );
            cancelRename();
            return;
          }
          if (const auto reason = invalidFileNameReason(newName); !reason.empty()) {
            setStatus(std::string(reason));
            return;
          }
          if (m_inlineRenameTarget)
            return;
          const auto destination = path.parent_path() / newName;
          if (destination == path) {
            cancelRename();
            return;
          }
          if (isAdminTab) {
            auto* originTab = m_tabs.findTab(tabId);
            if (!originTab
                || tabId != m_tabs.activeTabId()
                || !originTab->hasActiveAdminSession()
                || originTab->adminSession.sessionGeneration() != adminSessionGen
                || !originTab->capabilities().canRename
                || originTab->session.navigationGeneration() != navGen
                || originTab->session.path() != path.parent_path()) {
              cancelRename();
              setStatus("Administrator session is no longer active");
              return;
            }
            if (!entryHasIdentity || entryInode == 0) {
              setStatus("Could not verify the selected item identity; refresh and try again");
              return;
            }
            if (const auto id = m_operations.renameChecked(
                    path.string(),
                    destination.string(),
                    entryDevice,
                    entryInode,
                    {},
                    adminOperationContext(originTab)
                ))
              m_inlineRenameTarget = RenameTarget{id, tabId, path};
            else
              setStatus("Wait for the current Administrator operation to finish");
            return;
          }
          if (m_tabs.activeTab().administratorBrowsing) {
            cancelRename();
            return;
          }
          struct stat state{};
          if (lstat(path.c_str(), &state) != 0) {
            setStatus("Could not inspect the item: " + std::string(g_strerror(errno)));
            return;
          }
          // Keep the editor and proposed name until success. Checked rename
          // rejects collisions without offering to overwrite another item.
          if (const auto id = m_operations.renameChecked(
                  path.string(),
                  destination.string(),
                  state.st_dev,
                  state.st_ino,
                  {}
              ))
            m_inlineRenameTarget = RenameTarget{id, tabId, path};
        },
        [this] { cancelRename(); }
    );
    if (editArea) {
      m_inlineEditArea = editArea;
      m_dispatcher.setFocus(editArea);
      if (surface)
        surface->requestLayout();
    } else {
      m_pendingInlineRenamePath = path;
      if (surface)
        surface->requestLayout();
    }
  }

  void InlineEditController::resetEditorState() noexcept {
    m_renamePath.reset();
    m_inlineEditArea = nullptr;
  }

  void InlineEditController::cancelRename() {
    m_wayland.stopKeyRepeat();
    if (m_callbacks.clearTypeahead)
      m_callbacks.clearTypeahead();
    if (m_renamePath) {
      if (auto* grid = m_workspace.activeGrid())
        grid->endInlineEdit(m_renamePath->string());
    }
    resetEditorState();
    if (auto* grid = m_workspace.activeGrid())
      m_dispatcher.setFocus(grid->focusArea());
    if (auto* surface = m_callbacks.surface ? m_callbacks.surface() : nullptr)
      surface->requestLayout();
    auto& session = m_tabs.activeTab().session;
    if (!session.loading() && session.hasPendingMonitorChanges())
      session.applyPendingMonitorChanges();
    if (m_refreshAfterRename) {
      m_refreshAfterRename = false;
      if (m_callbacks.enumerate)
        m_callbacks.enumerate(session.path());
    } else {
      session.resumeSearchOrdering();
    }
  }

  void InlineEditController::createNewItem(int id) {
    auto& tab = m_tabs.activeTab();
    auto& session = tab.session;
    const auto caps = tab.capabilities();
    const bool userTemplate = menu_id::isUserTemplate(id);
    if ((id >= menu_id::kCreateDocument && id <= menu_id::kCreatePresentation) || userTemplate) {
      if (!caps.canCreate || (userTemplate && tab.administratorBrowsing)) {
        setStatus("This action is unavailable in the current mode");
        return;
      }
      if (session.browsingTrash()
          || session.browsingArchive()
          || session.browsingRecent()
          || session.browsingNetwork()
          || !m_callbacks.currentDirectoryWritable
          || !m_callbacks.currentDirectoryWritable()) {
        setStatus("This directory does not support file creation");
        return;
      }
      const auto entry =
          m_callbacks.documentTemplate ? m_callbacks.documentTemplate(id) : std::nullopt;
      if (!entry) {
        setStatus("This template is no longer available");
        return;
      }
      if (tab.administratorBrowsing) {
        if (!m_operations.createFileFromTemplate(
                entry->source.string(),
                (session.path() / entry->defaultName).string(),
                adminOperationContext(&tab)
            ))
          setStatus("Wait for the current Administrator operation to finish");
        return;
      }
      std::error_code destinationError;
      auto destination =
          creationDestination(session.path(), entry->defaultName, false, destinationError);
      if (!destination) {
        setStatus(destinationError ? destinationError.message() : "Could not choose a filename");
        return;
      }
      if (const auto opId =
              m_operations.createFileFromTemplate(entry->source.string(), destination->string());
          opId != 0)
        m_createRequests[opId] =
            CreateRequest{tab.id, session.navigationGeneration(), *destination};
      return;
    }
    if (tab.administratorBrowsing) {
      if (!caps.canCreateBasic) {
        setStatus(
            session.loading() ? "Wait for the folder listing to finish"
                              : "This directory does not support file creation"
        );
        return;
      }
      const auto directory = session.path();
      const auto opId = id == menu_id::kCreateFolder
          ? m_operations.createFolder(
                (directory / "New Folder").string(),
                adminOperationContext(&tab)
            )
          : m_operations.createFile(
                (directory / (id == menu_id::kCreateTextFile ? "New File.txt" : "New File"))
                    .string(),
                adminOperationContext(&tab)
            );
      if (!opId)
        setStatus("Wait for the current Administrator operation to finish");
      return;
    }
    if (!caps.canCreate) {
      setStatus(tab.mutationUnavailableMessage());
      return;
    }
    if (session.browsingTrash()
        || !m_callbacks.currentDirectoryWritable
        || !m_callbacks.currentDirectoryWritable()) {
      setStatus("This directory does not support file creation");
      return;
    }
    const std::string defaultName = id == menu_id::kCreateFolder ? "New Folder" : "New File";
    std::error_code error;
    auto destination =
        creationDestination(session.path(), defaultName, id == menu_id::kCreateTextFile, error);
    if (!destination) {
      setStatus(error ? error.message() : "Could not choose a filename");
      return;
    }
    const auto opId = id == menu_id::kCreateFolder
        ? m_operations.createFolder(destination->string())
        : m_operations.createFile(destination->string());
    if (opId != 0)
      m_createRequests[opId] = CreateRequest{tab.id, session.navigationGeneration(), *destination};
  }

  void InlineEditController::operationFinished(
      const FileOperationManager::Operation& operation,
      bool adminContextCurrent
  ) {
    if (!operation.finished)
      return;
    if (operation.adminOrigin) {
      if (m_inlineRenameTarget && m_inlineRenameTarget->operationId == operation.id) {
        const auto target = *m_inlineRenameTarget;
        m_inlineRenameTarget.reset();
        auto* tab = m_tabs.findTab(target.tabId);
        if (adminContextCurrent
            && tab
            && tab->active
            && operation.succeeded
            && m_renamePath == operation.source) {
          m_refreshAfterRename = false;
          cancelRename();
        }
      }
      return;
    }
    if (m_inlineRenameTarget && m_inlineRenameTarget->operationId == operation.id) {
      const auto target = *m_inlineRenameTarget;
      m_inlineRenameTarget.reset();
      if (operation.succeeded
          && target.tabId == m_tabs.activeTabId()
          && m_renamePath == std::filesystem::path(operation.source)) {
        m_tabs.activeTab().session.clearPendingMonitorChanges();
        m_refreshAfterRename = false;
        cancelRename();
      }
    }
    const auto createIt = m_createRequests.find(operation.id);
    if (createIt == m_createRequests.end())
      return;
    const auto request = createIt->second;
    m_createRequests.erase(createIt);
    if (!operation.succeeded
        || (operation.kind != FileOperationManager::Kind::CreateFile
            && operation.kind != FileOperationManager::Kind::CreateFolder))
      return;
    if (auto* originTab = m_tabs.findTab(request.tabId); originTab
        && originTab->session.navigationGeneration() == request.navigation
        && std::filesystem::path(operation.destination).parent_path()
            == originTab->session.path()) {
      originTab->selectSingle(operation.destination, false);
      if (originTab->id == m_tabs.activeTabId())
        m_pendingInlineRenamePath = operation.destination;
      else if (auto* paneGrid = m_workspace.gridForPane(originTab->id))
        paneGrid->notifyDataChanged();
    }
  }

  void InlineEditController::deferRefresh(TabId tabId) {
    if (tabId == m_tabs.activeTabId())
      m_refreshAfterRename = true;
    else if (auto* tab = m_tabs.findTab(tabId))
      tab->needsRefresh = true;
  }

  void InlineEditController::beforeTabSwitch(BrowserTab& outgoing) {
    if (m_refreshAfterRename) {
      outgoing.needsRefresh = true;
      m_refreshAfterRename = false;
    }
    if (m_renamePath)
      cancelRename();
    m_pendingInlineRenamePath.reset();
    m_inlineRenameTarget.reset();
  }

  void InlineEditController::beforeNavigate(bool pathChanged, bool searchOpen) {
    if (pathChanged || searchOpen) {
      if (m_renamePath)
        cancelRename();
      m_pendingInlineRenamePath.reset();
      if (m_callbacks.clearTypeahead)
        m_callbacks.clearTypeahead();
    }
  }

  void InlineEditController::beforeAdministratorModeEnds() {
    m_pendingInlineRenamePath.reset();
    if (m_renamePath) {
      m_refreshAfterRename = false;
      cancelRename();
    }
  }

  void InlineEditController::retryPendingRename() {
    if (!m_pendingInlineRenamePath || m_tabs.activeTab().session.loading())
      return;
    const auto path = *m_pendingInlineRenamePath;
    m_pendingInlineRenamePath.reset();
    beginRenamePath(path);
  }

  bool InlineEditController::handleOutsidePress(float x, float y) {
    if (!m_renamePath || !m_inlineEditArea)
      return false;
    float editorX = 0.0F;
    float editorY = 0.0F;
    Node::absolutePosition(m_inlineEditArea, editorX, editorY);
    if (!pointerOutsideRect(
            x,
            y,
            editorX,
            editorY,
            m_inlineEditArea->width(),
            m_inlineEditArea->height()
        ))
      return false;
    m_dispatcher.setFocus(m_inlineEditArea);
    m_dispatcher.keyEvent(XKB_KEY_Return, 0, 0, true, false);
    if (m_renamePath)
      cancelRename();
    return true;
  }

} // namespace filemanager

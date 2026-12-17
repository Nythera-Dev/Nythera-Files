#include "filemanager/workspace/pane_view_adapter.h"

#include "core/files/display_text.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/directory/directory_session.h"
#include "filemanager/views/file_list_columns.h"
#include "filemanager/views/file_list_header.h"
#include "filemanager/views/file_view_items.h"
#include "filemanager/views/folder_columns.h"
#include "filemanager/workspace/browser_tab.h"
#include "filemanager/workspace/tab_manager.h"
#include "render/core/renderer.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/dialogs/file_entry_row.h"
#include "ui/dialogs/file_entry_tile.h"
#include "ui/dialogs/file_icon.h"

#include <algorithm>
#include <ranges>
#include <utility>

namespace filemanager {

  PaneViewAdapter::PaneViewAdapter(
      TabManager& tabs,
      FileManagerSettings& settings,
      ThumbnailService& thumbnails,
      FileListHeaderController& header,
      VirtualGridView* const& grid,
      std::function<BrowserTab*()> pane,
      const PaneViewAdapter::Callbacks& callbacks
  )
      : m_tabs(tabs),
        m_settings(settings),
        m_thumbnails(thumbnails),
        m_header(header),
        m_grid(grid),
        m_pane(std::move(pane)),
        m_callbacks(callbacks) {}

  std::size_t PaneViewAdapter::itemCount() const {
    const auto* pane = m_pane();
    return pane ? pane->session.entries().size() : 0;
  }

  std::optional<bool> PaneViewAdapter::selectedState(std::size_t index) const {
    const auto* pane = m_pane();
    if (pane == nullptr || index >= pane->session.entries().size())
      return false;
    return pane->isPathSelected(pane->session.entries()[index].absPath.string());
  }

  std::unique_ptr<Node> PaneViewAdapter::createTile() {
    const bool gridMode = m_header.gridMode();
    const float viewScale = m_header.viewScale();
    return filemanager::makeFileViewItem(gridMode, viewScale, &m_thumbnails);
  }

  void PaneViewAdapter::bindTile(Node& tile, std::size_t index, bool selected, bool hovered) {
    auto* pane = m_pane();
    if (pane == nullptr)
      return;
    auto& tab = *pane;
    auto& session = tab.session;
    if (index >= session.entries().size() || m_renderer == nullptr)
      return;
    const auto& listHeader = m_header;
    auto* grid = m_grid;
    const auto& entry = session.entries()[index];
    const bool searchResult = session.search().active();
    const auto location =
        searchResult ? filemanager::searchLocationText(entry.absPath) : std::string{};
    // Search provides viewport thumbnails separately from the shared artwork lookup.
    const bool allowThumbnails = !searchResult && tab.capabilities().canGenerateThumbnails;
    const bool allowFolderIcons = !session.browsingArchive()
        && !session.browsingTrash()
        && (!tab.hasActiveAdminSession() || session.usesUserMount());
    const auto useListingArtwork =
        [&entry, searchResult, archive = session.browsingArchive()](FileIcon* icon) {
          if (!searchResult && !archive)
            return;
          const bool broken = entry.isSymlink && entry.type == "inode/symlink";
          std::vector<std::string> names;
          if (!broken && !entry.isDir && !entry.type.empty()) {
            g_autoptr(GIcon) themed = g_content_type_get_icon(entry.type.c_str());
            if (themed && G_IS_THEMED_ICON(themed)) {
              for (const auto* name = g_themed_icon_get_names(G_THEMED_ICON(themed)); name && *name;
                   ++name)
                names.emplace_back(*name);
            }
          }
          names.emplace_back(entry.isDir ? "folder" : "text-x-generic");
          icon->setThemedIconNames(std::move(names));
          icon->setSymlinkState(entry.isSymlink, broken);
        };
    const bool manageThumbnail = tab.hasActiveAdminSession()
        && m_settings.thumbnailPolicy() != filemanager::ThumbnailPolicy::Never;
    const auto protectedThumbnail =
        manageThumbnail ? m_callbacks.protectedThumbnail(tab, entry, index) : std::nullopt;
    const bool cut = !session.browsingTrash()
        && tab.capabilities().canMutate
        && m_callbacks.isPathCut(entry.absPath);
    const bool gridFocused =
        grid != nullptr && grid->focusArea() != nullptr && grid->focusArea()->focused();
    const bool itemFocused = tab.id == m_tabs.activeTab().id
        && m_callbacks.selectionFocusVisible()
        && gridFocused
        && grid->selectedIndex() == index;
    const bool isDropTarget = (m_callbacks.dropTargetPaneId() == filemanager::kInvalidTabId
                               || m_callbacks.dropTargetPaneId() == tab.id)
        && m_callbacks.dropIndex() == index;
    if (listHeader.gridMode()) {
      auto& tileNode = static_cast<FileEntryTile&>(tile);
      tileNode.fileIcon()->setDirectoryIconLookupEnabled(allowFolderIcons);
      tileNode.setAllowThumbnailsAndMetadata(allowThumbnails);
      tileNode.setManageThumbnail(manageThumbnail);
      tileNode.bind(
          *m_renderer,
          entry,
          index,
          tile.width(),
          tile.height(),
          selected,
          hovered || isDropTarget,
          false,
          cut,
          protectedThumbnail,
          itemFocused
      );
      if (!location.empty())
        tileNode.setSearchLocation(location);
      useListingArtwork(tileNode.fileIcon());
    } else {
      auto& row = static_cast<FileEntryRow&>(tile);
      row.fileIcon()->setDirectoryIconLookupEnabled(allowFolderIcons);
      row.setAllowThumbnailsAndMetadata(allowThumbnails);
      row.setManageThumbnail(manageThumbnail);
      if (listHeader.columnMode()) {
        filemanager::configureFolderColumnRow(row, tile.width());
        row.bind(
            *m_renderer,
            entry,
            index,
            tile.width(),
            selected,
            hovered || isDropTarget,
            false,
            std::nullopt,
            cut,
            protectedThumbnail,
            itemFocused
        );
        useListingArtwork(row.fileIcon());
        return;
      }
      const auto displayFormat = m_settings.displayFormat();
      row.setDisplayFormat(displayFormat);
      row.setColumns(
          filemanager::fileRowCells(
              session,
              entry,
              listHeader.visibleColumns(),
              listHeader.listColumns(),
              displayFormat
          )
      );
      row.setColumnSidePadding(listHeader.sidePadding());
      const auto folderItems =
          m_settings.showFolderItemCount() ? session.folderItemCount(entry) : std::nullopt;
      row.bind(
          *m_renderer,
          entry,
          index,
          tile.width(),
          selected,
          hovered || isDropTarget,
          false,
          folderItems,
          cut,
          protectedThumbnail,
          itemFocused
      );
      if (!location.empty()
          && listHeader.columnLayout()
                 .visible[viewColumnIndex(filemanager::kSearchViewLocationSlot)])
        row.setSearchLocation(location);
      row.setColumnViewport(
          *m_renderer,
          std::max(tile.width(), listHeader.contentWidth()),
          listHeader.scrollOffset()
      );
      useListingArtwork(row.fileIcon());
    }
  }

  void PaneViewAdapter::onActivate(std::size_t index) {
    if (auto* pane = m_pane()) {
      if (pane->id != m_tabs.activeTab().id)
        (void)m_tabs.focusPane(pane->id);
      if (index < pane->session.entries().size())
        m_callbacks.activatePointerItem(index);
    }
  }

  void PaneViewAdapter::onMiddleActivate(std::size_t index) {
    if (auto* pane = m_pane(); pane != nullptr && pane->id != m_tabs.activeTab().id)
      (void)m_tabs.focusPane(pane->id);
    m_callbacks.activatePointerMiddleItem(index);
  }

  std::string PaneViewAdapter::itemTooltip(std::size_t index) const {
    const auto* pane = m_pane();
    if (pane == nullptr)
      return {};
    const auto& session = pane->session;
    if (index >= session.entries().size())
      return {};
    const auto& listHeader = m_header;
    const auto& entry = session.entries()[index];
    const auto hoveredColumn = m_callbacks.hoveredColumn();
    if (!listHeader.gridMode() && hoveredColumn && m_renderer) {
      const auto column = *hoveredColumn;
      const auto value = filemanager::fileColumnText(
          session,
          entry,
          column,
          m_settings.displayFormat(),
          m_settings.showFolderItemCount()
      );
      const auto width = listHeader.listColumns()[column] - listHeader.columnTextInset(column);
      if (!value.empty()
          && filemanager::measureListColumnText(
                 *m_renderer,
                 column,
                 session.search().active(),
                 value
             ) > width)
        return value;
    }
    auto found = session.trashOriginalPaths().find(entry.absPath.string());
    const auto description = guessFileTypeDescription(entry.absPath, entry.isDir, entry.type);
    auto tooltip = filemanager::sanitizeFilenameForDisplay(entry.name) + "\n" + description;
    if (session.search().active())
      tooltip += "\n" + filemanager::searchLocationText(entry.absPath);
    return found == session.trashOriginalPaths().end() ? tooltip
                                                       : tooltip
            + "\nOriginal location: "
            + filemanager::sanitizeFilenameForDisplay(found->second);
  }

  void PaneViewAdapter::onSecondaryActivate(std::size_t index, float anchorX, float anchorY) {
    if (auto* pane = m_pane(); pane != nullptr && pane->id != m_tabs.activeTab().id)
      (void)m_tabs.focusPane(pane->id);
    m_callbacks.openContextMenu(index, anchorX, anchorY);
  }

  void PaneViewAdapter::onSecondaryEmptyActivate(float anchorX, float anchorY) {
    if (auto* pane = m_pane(); pane != nullptr && pane->id != m_tabs.activeTab().id)
      (void)m_tabs.focusPane(pane->id);
    m_callbacks.openEmptyContextMenu(anchorX, anchorY);
  }

  InputArea* PaneViewAdapter::beginInlineEdit(
      Node& tile,
      const std::string& path,
      const std::string& name,
      std::function<void(const std::string&)> submit,
      std::function<void()> cancel
  ) {
    const auto* pane = m_pane();
    const auto& entries = (pane ? pane->session : m_tabs.activeTab().session).entries();
    const auto found = std::ranges::find(entries, std::filesystem::path(path), &FileEntry::absPath);
    const bool isDir = found != entries.end() && found->isDir;
    const bool gridMode = m_header.gridMode();
    if (gridMode)
      return static_cast<FileEntryTile&>(tile)
          .beginInlineEdit(path, name, std::move(submit), std::move(cancel), isDir);
    return static_cast<FileEntryRow&>(tile)
        .beginInlineEdit(path, name, std::move(submit), std::move(cancel), isDir);
  }

  void PaneViewAdapter::endInlineEdit(Node& tile, const std::string& path) {
    const bool gridMode = m_header.gridMode();
    if (gridMode)
      static_cast<FileEntryTile&>(tile).endInlineEdit(path);
    else
      static_cast<FileEntryRow&>(tile).endInlineEdit(path);
  }

  void PaneViewAdapter::setRenderer(Renderer* renderer) { m_renderer = renderer; }

} // namespace filemanager

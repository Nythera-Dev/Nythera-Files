#include "filemanager/app/file_manager.h"

#include "app/timer_poll_source.h"
#include "core/deferred_call.h"
#include "core/files/display_text.h"
#include "core/files/resource_paths.h"
#include "core/input/key_modifiers.h"
#include "core/input/key_symbols.h"
#include "core/input/keybind_matcher.h"
#include "core/log_file.h"
#include "core/text_clipboard.h"
#include "core/ui_phase.h"
#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/app/startup_path.h"
#include "filemanager/archive/file_archive_actions.h"
#include "filemanager/directory/file_sort.h"
#include "filemanager/directory/folder_size.h"
#include "filemanager/interaction/file_interaction.h"
#include "filemanager/menus/file_view_menu.h"
#include "filemanager/navigation/file_breadcrumbs.h"
#include "filemanager/navigation/path_autocomplete.h"
#include "filemanager/network/network_device_interaction.h"
#include "filemanager/network/network_explorer_view.h"
#include "filemanager/operations/file_creation.h"
#include "filemanager/operations/job_view_reporter.h"
#include "filemanager/operations/permanent_delete_prompt.h"
#include "filemanager/properties/property_operations.h"
#include "filemanager/settings/inline_settings_hint.h"
#include "filemanager/transfer/file_transfer_payload.h"
#include "filemanager/ui/byte_size_format.h"
#include "filemanager/views/file_list_columns.h"
#include "filemanager/views/file_view_items.h"
#include "filemanager/views/file_view_zoom.h"
#include "filemanager/views/view_columns.h"
#include "filemanager/wastebin/wastebin_fallback.h"
#include "filemanager/wastebin/wastebin_operations.h"
#include "filemanager/window/files_window_chrome.h"
#include "filemanager/window/window_decorations.h"
#include "filemanager/window/window_move_area.h"
#include "i18n/i18n_service.h"
#include "render/animation/motion_service.h"
#include "render/animation/surface_haze.h"
#include "render/core/renderer.h"
#include "render/render_target.h"
#include "render/scene/input_area.h"
#include "system/icon_resolver.h"
#include "theme/builtin_palettes.h"
#include "theme/fixed_palette.h"
#include "theme/fixed_palette_json.h"
#include "ui/builders.h"
#include "ui/controls/action_reveal.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/checkbox.h"
#include "ui/controls/flex.h"
#include "ui/controls/glyph.h"
#include "ui/controls/image.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/progress_bar.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/select_dropdown_popup.h"
#include "ui/controls/separator.h"
#include "ui/controls/spinner.h"
#include "ui/dialogs/file_entry_row.h"
#include "ui/dialogs/file_entry_tile.h"
#include "ui/dialogs/file_icon.h"
#include "ui/palette.h"
#include "ui/scroll_into_view.h"
#include "ui/style.h"
#include "ui/tooltip/tooltip_manager.h"
#include "util/string_utils.h"
#include "wayland/key_repeat_poll_source.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <clocale>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <format>
#include <future>
#include <iomanip>
#include <linux/input-event-codes.h>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>
#include <tuple>
#include <utility>
#include <wayland-client-protocol.h>
#include <xdg-shell-client-protocol.h>
#include <xkbcommon/xkbcommon-keysyms.h>

namespace {
  constexpr float kResizeDividerHoverOpacity = 0.62F;

  using namespace filemanager::menu_id;

  using filemanager::ViewColumn;
  using filemanager::viewColumnIndex;

  FileManager* g_activeInputHooksOwner = nullptr;

  constexpr std::array kManagedKeybindActions{
      KeybindAction::Validate, KeybindAction::Cancel, KeybindAction::Up,      KeybindAction::Down,
      KeybindAction::Left,     KeybindAction::Right,  KeybindAction::TabNext, KeybindAction::TabPrevious,
      KeybindAction::Copy,     KeybindAction::Save,   KeybindAction::Delete,
  };

  bool isNodeDescendantOf(const Node* node, const Node* ancestor) noexcept {
    if (ancestor == nullptr) {
      return false;
    }
    for (const Node* current = node; current != nullptr; current = current->parent()) {
      if (current == ancestor) {
        return true;
      }
    }
    return false;
  }

  void collectFocusableDescendants(Node* node, std::vector<InputArea*>& out) {
    if (node == nullptr || !node->visible()) {
      return;
    }
    if (auto* area = dynamic_cast<InputArea*>(node);
        area != nullptr && area->enabled() && area->focusable() && area->tabStop()) {
      out.push_back(area);
    }
    for (const auto& child : node->children()) {
      collectFocusableDescendants(child.get(), out);
    }
  }

} // namespace

class FileManager::NativeTextClipboard final : public TextClipboard {
public:
  NativeTextClipboard(NativeDataTransfer& transfer, std::function<void(std::string)> writeText)
      : m_transfer(transfer), m_writeText(std::move(writeText)) {}

  [[nodiscard]] std::optional<std::string> clipboardText() override { return std::nullopt; }

  void requestClipboardText(std::function<void(std::optional<std::string>)> callback) override {
    m_transfer.readTextSelection(std::move(callback));
  }

  void setClipboardText(std::string text) override {
    if (m_writeText) {
      m_writeText(std::move(text));
    }
  }

private:
  NativeDataTransfer& m_transfer;
  std::function<void(std::string)> m_writeText;
};

class FileManager::Adapter final : public VirtualGridAdapter {
public:
  explicit Adapter(FileManager& owner, std::size_t slotIndex = 0) : m_owner(owner), m_slotIndex(slotIndex) {}
  std::size_t itemCount() const override {
    const auto* pane = m_owner.paneForSlot(m_slotIndex);
    return pane ? pane->session.entries().size() : 0;
  }
  std::optional<bool> selectedState(std::size_t index) const override {
    const auto* pane = m_owner.paneForSlot(m_slotIndex);
    if (pane == nullptr || index >= pane->session.entries().size())
      return false;
    return pane->isPathSelected(pane->session.entries()[index].absPath.string());
  }
  std::unique_ptr<Node> createTile() override {
    const auto* header = m_owner.m_paneSlots[m_slotIndex].listHeader;
    const bool gridMode = header != nullptr ? header->gridMode() : m_owner.m_listHeader.gridMode();
    const float viewScale = header != nullptr ? header->viewScale() : m_owner.m_listHeader.viewScale();
    return filemanager::makeFileViewItem(gridMode, viewScale, &m_owner.m_pickerThumbnails);
  }
  void bindTile(Node& tile, std::size_t index, bool selected, bool hovered) override {
    auto* pane = m_owner.paneForSlot(m_slotIndex);
    if (pane == nullptr)
      return;
    auto& tab = *pane;
    auto& session = tab.session;
    if (index >= session.entries().size() || m_renderer == nullptr)
      return;
    const auto* header = m_owner.m_paneSlots[m_slotIndex].listHeader;
    const auto& listHeader = header != nullptr ? *header : m_owner.m_listHeader;
    auto* grid =
        m_owner.m_paneSlots[m_slotIndex].grid != nullptr ? m_owner.m_paneSlots[m_slotIndex].grid : m_owner.m_grid;
    const auto& entry = session.entries()[index];
    const bool searchResult = session.search().active();
    const auto location = searchResult ? filemanager::searchLocationText(entry.absPath) : std::string{};
    // Search provides viewport thumbnails separately from the shared artwork lookup.
    const bool allowThumbnails = !searchResult && tab.capabilities().canGenerateThumbnails;
    const auto useListingArtwork = [&entry, searchResult, archive = session.browsingArchive()](FileIcon* icon) {
      if (!searchResult && !archive)
        return;
      const bool broken = entry.isSymlink && entry.type == "inode/symlink";
      std::vector<std::string> names;
      if (!broken && !entry.isDir && !entry.type.empty()) {
        g_autoptr(GIcon) themed = g_content_type_get_icon(entry.type.c_str());
        if (themed && G_IS_THEMED_ICON(themed)) {
          for (const auto* name = g_themed_icon_get_names(G_THEMED_ICON(themed)); name && *name; ++name)
            names.emplace_back(*name);
        }
      }
      names.emplace_back(entry.isDir ? "folder" : "text-x-generic");
      icon->setThemedIconNames(std::move(names));
      icon->setSymlinkState(entry.isSymlink, broken);
    };
    const bool manageThumbnail =
        tab.hasActiveAdminSession() && m_owner.m_settings.thumbnailPolicy() != filemanager::ThumbnailPolicy::Never;
    const auto protectedThumbnail =
        manageThumbnail ? m_owner.m_protectedFiles.thumbnailPath(tab, entry, index) : std::nullopt;
    const bool cut =
        !session.browsingTrash() && tab.capabilities().canMutate && m_owner.m_clipboard.isPathCut(entry.absPath);
    const bool gridFocused = grid != nullptr && grid->focusArea() != nullptr && grid->focusArea()->focused();
    const bool itemFocused = tab.id == m_owner.activeTab().id
        && m_owner.m_selection.focusVisible()
        && gridFocused
        && grid->selectedIndex() == index;
    const bool isDropTarget = (m_owner.m_transfers.dropTargetPaneId() == filemanager::kInvalidTabId
                               || m_owner.m_transfers.dropTargetPaneId() == tab.id)
        && m_owner.m_transfers.dropIndex() == index;
    if (listHeader.gridMode()) {
      auto& tileNode = static_cast<FileEntryTile&>(tile);
      tileNode.setAllowThumbnailsAndMetadata(allowThumbnails);
      tileNode.setManageThumbnail(manageThumbnail);
      tileNode.bind(
          *m_renderer, entry, index, tile.width(), tile.height(), selected, hovered || isDropTarget, false, cut,
          protectedThumbnail, itemFocused
      );
      if (!location.empty())
        tileNode.setSearchLocation(location);
      useListingArtwork(tileNode.fileIcon());
    } else {
      auto& row = static_cast<FileEntryRow&>(tile);
      row.setAllowThumbnailsAndMetadata(allowThumbnails);
      row.setManageThumbnail(manageThumbnail);
      if (listHeader.columnMode()) {
        filemanager::configureFolderColumnRow(row, tile.width());
        row.bind(
            *m_renderer, entry, index, tile.width(), selected, hovered || isDropTarget, false, std::nullopt, cut,
            protectedThumbnail, itemFocused
        );
        useListingArtwork(row.fileIcon());
        return;
      }
      const auto displayFormat = m_owner.m_settings.displayFormat();
      row.setDisplayFormat(displayFormat);
      row.setColumns(
          filemanager::fileRowCells(
              session, entry, listHeader.visibleColumns(), listHeader.listColumns(), displayFormat
          )
      );
      row.setColumnSidePadding(listHeader.sidePadding());
      const auto folderItems = m_owner.m_settings.showFolderItemCount() ? session.folderItemCount(entry) : std::nullopt;
      row.bind(
          *m_renderer, entry, index, tile.width(), selected, hovered || isDropTarget, false, folderItems, cut,
          protectedThumbnail, itemFocused
      );
      if (!location.empty() && listHeader.columnLayout().visible[viewColumnIndex(filemanager::kSearchViewLocationSlot)])
        row.setSearchLocation(location);
      row.setColumnViewport(*m_renderer, std::max(tile.width(), listHeader.contentWidth()), listHeader.scrollOffset());
      useListingArtwork(row.fileIcon());
    }
  }
  void onActivate(std::size_t index) override {
    if (auto* pane = m_owner.paneForSlot(m_slotIndex)) {
      if (pane->id != m_owner.activeTab().id)
        (void)m_owner.m_tabs.focusPane(pane->id);
      if (index < pane->session.entries().size())
        m_owner.activatePointerItem(index);
    }
  }
  void onMiddleActivate(std::size_t index) override {
    if (auto* pane = m_owner.paneForSlot(m_slotIndex); pane != nullptr && pane->id != m_owner.activeTab().id)
      (void)m_owner.m_tabs.focusPane(pane->id);
    m_owner.activatePointerMiddleItem(index);
  }
  std::string itemTooltip(std::size_t index) const override {
    const auto* pane = m_owner.paneForSlot(m_slotIndex);
    if (pane == nullptr)
      return {};
    const auto& session = pane->session;
    if (index >= session.entries().size())
      return {};
    const auto* header = m_owner.m_paneSlots[m_slotIndex].listHeader;
    const auto& listHeader = header != nullptr ? *header : m_owner.m_listHeader;
    const auto& entry = session.entries()[index];
    if (!listHeader.gridMode() && m_owner.m_hoveredFileColumn && m_renderer) {
      const auto column = *m_owner.m_hoveredFileColumn;
      const auto value = filemanager::fileColumnText(
          session, entry, column, m_owner.m_settings.displayFormat(), m_owner.m_settings.showFolderItemCount()
      );
      const auto width = listHeader.listColumns()[column] - listHeader.columnTextInset(column);
      if (!value.empty()
          && filemanager::measureListColumnText(*m_renderer, column, session.search().active(), value) > width)
        return value;
    }
    auto found = session.trashOriginalPaths().find(entry.absPath.string());
    const auto description = guessFileTypeDescription(entry.absPath, entry.isDir, entry.type);
    auto tooltip = filemanager::sanitizeFilenameForDisplay(entry.name) + "\n" + description;
    if (session.search().active())
      tooltip += "\n" + filemanager::searchLocationText(entry.absPath);
    return found == session.trashOriginalPaths().end()
        ? tooltip
        : tooltip + "\nOriginal location: " + filemanager::sanitizeFilenameForDisplay(found->second);
  }
  void onSecondaryActivate(std::size_t index, float anchorX, float anchorY) override {
    if (auto* pane = m_owner.paneForSlot(m_slotIndex); pane != nullptr && pane->id != m_owner.activeTab().id)
      (void)m_owner.m_tabs.focusPane(pane->id);
    m_owner.m_menus.openContextMenu(index, anchorX, anchorY);
  }
  void onSecondaryEmptyActivate(float anchorX, float anchorY) override {
    if (auto* pane = m_owner.paneForSlot(m_slotIndex); pane != nullptr && pane->id != m_owner.activeTab().id)
      (void)m_owner.m_tabs.focusPane(pane->id);
    m_owner.m_menus.openEmptyContextMenu(anchorX, anchorY);
  }
  InputArea* beginInlineEdit(
      Node& tile, const std::string& path, const std::string& name, std::function<void(const std::string&)> submit,
      std::function<void()> cancel
  ) override {
    const auto* pane = m_owner.paneForSlot(m_slotIndex);
    const auto& entries = (pane ? pane->session : m_owner.activeSession()).entries();
    const auto found = std::ranges::find(entries, std::filesystem::path(path), &FileEntry::absPath);
    const bool isDir = found != entries.end() && found->isDir;
    const auto* header = m_owner.m_paneSlots[m_slotIndex].listHeader;
    const bool gridMode = header != nullptr ? header->gridMode() : m_owner.m_listHeader.gridMode();
    if (gridMode)
      return static_cast<FileEntryTile&>(tile).beginInlineEdit(path, name, std::move(submit), std::move(cancel), isDir);
    return static_cast<FileEntryRow&>(tile).beginInlineEdit(path, name, std::move(submit), std::move(cancel), isDir);
  }
  void endInlineEdit(Node& tile, const std::string& path) override {
    const auto* header = m_owner.m_paneSlots[m_slotIndex].listHeader;
    const bool gridMode = header != nullptr ? header->gridMode() : m_owner.m_listHeader.gridMode();
    if (gridMode)
      static_cast<FileEntryTile&>(tile).endInlineEdit(path);
    else
      static_cast<FileEntryRow&>(tile).endInlineEdit(path);
  }
  void setRenderer(Renderer* renderer) { m_renderer = renderer; }

private:
  FileManager& m_owner;
  std::size_t m_slotIndex = 0;
  Renderer* m_renderer = nullptr;
};

std::unique_ptr<VirtualGridAdapter> FileManager::makeAdapter(std::size_t slotIndex) {
  return std::make_unique<Adapter>(*this, slotIndex);
}

void FileManager::setPaneAdapterRenderers(Renderer* renderer) {
  if (m_adapter != nullptr)
    m_adapter->setRenderer(renderer);
  for (auto& slot : m_paneSlots) {
    if (slot.adapter != nullptr)
      static_cast<Adapter*>(slot.adapter.get())->setRenderer(renderer);
  }
}

namespace {
  constexpr float kToolbarHeight = filemanager::chrome::kToolbarHeight;
  constexpr float kToolbarGlyphSize = Style::fontSizeBody * 1.25F;
  constexpr float kFileToolbarButtonSize = 24.0F;
  // Grid, List and Column sizes matched against the visible Column glyph.
  constexpr std::array kFileViewGlyphSizes{19.5F, 21.0F, kToolbarGlyphSize};
  constexpr float kWindowPadding = filemanager::chrome::kWindowPadding;
  constexpr float kPaneGap = filemanager::chrome::kPaneGap;
  constexpr float kSidebarDividerWidth = filemanager::chrome::kSidebarDividerWidth;
  constexpr float kSidebarMinWidth = 150.0F;
  constexpr float kSidebarMaxWidth = 360.0F;
  constexpr float kStatusMinHeight = 30.0F;
  constexpr float kStatusMaxHeight = 76.0F;

  struct CompactSize {
    double value = 0.0;
    std::string unit;
    std::size_t unitIndex = 0;
  };

  CompactSize compactSize(std::uint64_t bytes, filemanager::SizeFormat units) {
    const auto scaled = filemanager::compactByteSize(bytes, units);
    return {scaled.value, std::string(scaled.unit), scaled.unitIndex};
  }

  std::unique_ptr<Button>
  makeToolbarButton(std::string_view text, std::function<void()> action, Button** out = nullptr) {
    auto button = filemanager::chrome::makeGhostToolbarButton(text, std::move(action), out);
    button->useForegroundHover();
    return button;
  }

  std::unique_ptr<Button>
  makeNavigationGlyphButton(std::string_view glyph, std::function<void()> action, Button** out) {
    auto button = makeToolbarButton("", std::move(action), out);
    button->setGlyph(glyph);
    button->setGlyphSize(kToolbarGlyphSize);
    button->glyph()->setHitTestVisible(false);
    return button;
  }

  filemanager::TabViewState loadSearchViewState(const filemanager::FileManagerSettings& settings) {
    return settings.loadSearchView();
  }

} // namespace

filemanager::TabManager::Callbacks FileManager::makeTabManagerCallbacks() {
  return filemanager::TabManager::Callbacks{
      .onBeforeTabSwitch =
          [this](filemanager::BrowserTab& outgoing, filemanager::BrowserTab&) {
            if (m_patternDropdown)
              m_patternDropdown->closeSelectDropdown();
            m_searchThumbnails.clear();
            m_protectedFiles.clearThumbnails();
            if (m_refreshAfterRename) {
              outgoing.needsRefresh = true;
              m_refreshAfterRename = false;
            }
            if (m_renamePath)
              cancelRename();
            m_pendingInlineRenamePath.reset();
            m_inlineRenameTarget.reset();
            setLocationEditMode(false);
            cancelFileGesture();
            cancelAllListHeaderGestures();
            m_menus.closeContextMenu();
            m_selection.resetForTabSwitch();
            if (m_grid != nullptr)
              m_grid->resetTransientStateForDataSwap();
          },
      .onActiveTabChanged =
          [this](filemanager::BrowserTab& active, const filemanager::TabViewState&) {
            recordLocationVisit(active);
            syncPaneBindings();
            applyActiveView();
            m_patternBar.sync(active.patternSelection);
            m_statusMessage = active.lastStatusMessage;
            m_statusMessageTimer.stop();
            if (!m_statusMessage.empty())
              m_statusMessageUntil = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            else
              m_statusMessageUntil = {};
            const bool searchView = active.session.search().active();
            const bool needsRefresh = active.needsRefresh;
            if (needsRefresh) {
              if (!searchView)
                active.pendingScrollOffsetAfterRefresh = active.displayedScrollState().offset;
              active.needsRefresh = false;
              active.session.refreshPreservingSelection(false);
            }
            if (!needsRefresh || searchView) {
              if (m_grid != nullptr) {
                m_grid->notifyDataChanged();
                restoreSelection(false);
              }
              if (active.pendingPasteSelection && !active.session.loading())
                m_clipboard.applyPendingPasteSelection(active);
              if (active.pendingRevealOnActivate) {
                active.pendingRevealOnActivate = false;
                if (m_grid != nullptr
                    && active.selectedPath()
                    && (!active.pendingDropScrollGeneration
                        || *active.pendingDropScrollGeneration == active.displayedScrollState().userScrollGeneration)) {
                  const auto entry =
                      std::ranges::find(active.session.entries(), *active.selectedPath(), &FileEntry::absPath);
                  if (entry != active.session.entries().end())
                    m_grid->scrollToIndex(static_cast<std::size_t>(entry - active.session.entries().begin()));
                }
              }
            }
            rebuildBreadcrumbs();
            if (m_locationInput != nullptr)
              m_locationInput->setValue(filemanager::fileLocationText(active.session.path()));
            updateNavigationControls();
            updateStatusBar();
            updateWindowTitle();
            updateAdminHeaderUi();
            updateSplitPaneHeaderStyles();
            m_tabBar.markDirty();
            if (m_surface)
              m_surface->requestLayout();
          },
      .onTabsChanged =
          [this] {
            updateAdminHeaderUi();
            m_tabBar.markDirty();
            if (m_surface)
              m_surface->requestLayout();
          },
      .onTabMetadataChanged =
          [this](filemanager::TabId tabId) {
            m_tabBar.markDirty();
            if (tabId == m_tabs.activeTabId()) {
              updateWindowTitle();
              updateAdminHeaderUi();
            }
            if (m_surface)
              m_surface->requestLayout();
          },
      .onSearchActivityChanged = [this](filemanager::TabId id) { m_tabBar.syncSearchActivity(id); },
      .onRequestCloseLastTab = [this] { requestQuit(m_surface.get()); },
      .isSizeColumnVisible =
          [this](filemanager::TabId tabId) {
            if (!m_settings.showFolderItemCount())
              return false;
            if (auto* tab = m_tabs.findTab(tabId))
              return tab->displayedViewState().columns.visible[viewColumnIndex(ViewColumn::Size)];
            return activeListHeader().columnLayout().visible[viewColumnIndex(ViewColumn::Size)];
          },
      .isRenaming =
          [this](filemanager::TabId tabId) { return tabId == m_tabs.activeTabId() && m_renamePath.has_value(); },
      .onDeferRefreshDuringRename =
          [this](filemanager::TabId tabId) {
            if (tabId == m_tabs.activeTabId())
              m_refreshAfterRename = true;
            else if (auto* tab = m_tabs.findTab(tabId))
              tab->needsRefresh = true;
          },
      .onCancelFileGesture = [this] { cancelFileGesture(); },
      .onReorderSearchResults =
          [this] {
            if (m_transfers.isDragPending() || m_transfers.isDraggingFiles() || (m_grid && m_grid->rubberBandActive()))
              cancelFileGesture();
          },
      .onActiveBeforeNavigate =
          [this](filemanager::BrowserTab& tab, const std::filesystem::path&, bool pathChanged) {
            if (pathChanged) {
              m_addressBarMenu.close();
              closePatternSelection();
            }
            if (tab.session.search().active())
              resetSearchSelection();
            if (pathChanged || tab.session.searchOpen()) {
              if (m_renamePath)
                cancelRename();
              m_pendingInlineRenamePath.reset();
              m_selection.clearTypeahead();
            }
            m_selection.clearLastPointerIndex();
          },
      .onActiveBeforePathChange =
          [this](filemanager::BrowserTab&, const std::filesystem::path&) {
            if (m_grid != nullptr) {
              m_grid->setSelectedIndex(std::nullopt, false);
              m_grid->notifyDataChanged();
            }
          },
      .onActiveAfterNavigatePathSet =
          [this](filemanager::BrowserTab& active, const std::filesystem::path& path, bool) {
            if (m_locationInput != nullptr)
              m_locationInput->setValue(filemanager::fileLocationText(path));
            applyActiveView();
            rebuildBreadcrumbs();
            updateNavigationControls();
            updateWindowTitle();
            m_tabBar.markDirty();
            recordLocationVisit(active);
            if (active.session.browsingNetwork()) {
              (void)m_networkDiscovery.refresh();
              updateStatusBar();
              if (m_surface)
                m_surface->requestLayout();
            }
          },
      .onActiveEnumerateStarted =
          [this](filemanager::BrowserTab& active, const std::filesystem::path& path, bool) {
            if (!active.session.browsingNetwork())
              setStatus("Loading…");
            rebuildBreadcrumbs();
            if (m_locationInput != nullptr)
              m_locationInput->setValue(filemanager::fileLocationText(path));
            if (m_surface)
              m_surface->requestLayout();
          },
      .onActiveEntriesLoaded =
          [this](filemanager::BrowserTab& active, bool chooseFirst) {
            rebuildBreadcrumbs();
            if (!active.session.search().active())
              m_statusSelectionSize.reset();
            m_searchThumbnails.clear();
            syncSearchUi();
            if (m_grid != nullptr) {
              m_grid->notifyDataChanged();
              if (active.pendingScrollOffsetAfterRefresh.has_value()) {
                const float savedOffset = *active.pendingScrollOffsetAfterRefresh;
                active.pendingScrollOffsetAfterRefresh.reset();
                m_grid->scrollView().requestScrollToOffset(savedOffset);
              }
            }
            restoreSelection(chooseFirst);
            updateStatusBar();
            if (m_surface)
              m_surface->requestLayout();
          },
      .onActiveEntriesChanged =
          [this](filemanager::BrowserTab& tab) {
            if (!tab.session.search().active())
              m_statusSelectionSize.reset();
            if (!tab.session.search().active() || tab.session.entries().empty())
              m_searchThumbnails.clear();
            syncSearchUi();
            if (m_grid != nullptr) {
              m_grid->notifyDataChanged();
              restoreSelection();
            }
            updateStatusBar();
            if (m_surface)
              m_surface->requestLayout();
          },
      .onActiveEntryChangedAt =
          [this](filemanager::BrowserTab&, std::size_t index) {
            if (m_grid != nullptr) {
              m_grid->notifyItemChanged(index);
              if (m_surface)
                m_surface->requestLayout();
            }
          },
      .onActiveMonitorQueryCompleted =
          [this](filemanager::BrowserTab& active) {
            if (m_columnMetadata.needsRefresh(active.session) && m_grid)
              m_grid->notifyDataChanged();
            if ((active.pendingPasteRevealPath || m_columnMetadata.needsRefresh(active.session)) && m_surface)
              m_surface->requestLayout();
          },
      .onActiveStatus =
          [this](filemanager::BrowserTab&, std::string text) {
            setStatus(std::move(text));
            if (m_surface)
              m_surface->requestLayout();
          },
      .onActiveStatusInfoChanged =
          [this](filemanager::BrowserTab&) {
            updateStatusBar();
            if (m_surface)
              m_surface->requestLayout();
          },
      .onApplyPendingPasteSelection =
          [this](filemanager::BrowserTab& tab) { m_clipboard.applyPendingPasteSelection(tab); },
      .onAnyViewLocationChanged =
          [this](filemanager::BrowserTab& tab) {
            const bool wasColumnMode = tab.viewState.columnMode;
            const bool keepColumn = m_preserveColumnModeTabId == tab.id;
            const auto viewDir = tab.viewDirectory();
            const bool isDirectory = !viewDir.empty()
                && !filemanager::isTrashTabPath(viewDir)
                && !filemanager::isRecentTabPath(viewDir)
                && !filemanager::isNetworkTabPath(viewDir);
            tab.viewState = directoryViewForPath(viewDir);
            if (isDirectory && (keepColumn || (wasColumnMode && !hasSavedDirectoryViewMode(viewDir))))
              tab.viewState.setMode(filemanager::BrowseViewMode::Column);
            tab.applyBrowsingViewOptions();
            if (tab.id != m_tabs.activeTabId()) {
              if (const auto* slot = findPaneSlot(tab.id))
                applyPaneViewState(static_cast<std::size_t>(slot - m_paneSlots.data()));
            }
          },
      .onAnyBeforePathChange =
          [this](filemanager::BrowserTab& tab, const std::filesystem::path&) {
            (void)tab.adminSession.cancelAuthentication();
            m_clipboard.onBeforePathChange(tab);
            m_transfers.onBeforePathChange(tab);
          },
      .onAnyEnumerateStarted =
          [this](filemanager::BrowserTab& tab, const std::filesystem::path&, bool) {
            m_clipboard.onEnumerateStarted(tab);
            updateSplitPaneHeaderStyles();
            m_tabBar.markDirty();
            if (m_surface)
              m_surface->requestLayout();
          },
      .onAnyEntriesLoaded =
          [this](filemanager::BrowserTab& tab, bool) {
            if (tab.id != m_tabs.activeTabId()) {
              if (auto* slot = findPaneSlot(tab.id); slot != nullptr && slot->grid != nullptr) {
                slot->grid->notifyDataChanged();
                if (tab.pendingScrollOffsetAfterRefresh.has_value()) {
                  const float savedOffset = *tab.pendingScrollOffsetAfterRefresh;
                  tab.pendingScrollOffsetAfterRefresh.reset();
                  slot->grid->scrollView().requestScrollToOffset(savedOffset);
                }
                updateSplitPaneHeaderStyles();
                if (m_surface)
                  m_surface->requestLayout();
              }
            }
          },
      .onAnyEntriesChanged =
          [this](filemanager::BrowserTab& tab) {
            if (tab.id != m_tabs.activeTabId()) {
              if (auto* slot = findPaneSlot(tab.id); slot != nullptr && slot->grid != nullptr) {
                slot->grid->notifyDataChanged();
                if (m_surface)
                  m_surface->requestLayout();
              }
            }
          },
      .onAnyEntryChangedAt =
          [this](filemanager::BrowserTab& tab, std::size_t index) {
            if (tab.id != m_tabs.activeTabId()) {
              if (auto* slot = findPaneSlot(tab.id); slot != nullptr && slot->grid != nullptr) {
                slot->grid->notifyItemChanged(index);
                if (m_surface)
                  m_surface->requestLayout();
              }
            }
          },
      .onAnyMonitorQueryCompleted =
          [this](filemanager::BrowserTab& tab) {
            if (tab.id != m_tabs.activeTabId()) {
              if (auto* slot = findPaneSlot(tab.id); slot != nullptr && slot->grid != nullptr) {
                slot->grid->notifyDataChanged();
                if (m_surface)
                  m_surface->requestLayout();
              }
            }
          },
      .onTabAdminSessionChanged =
          [this](filemanager::BrowserTab& tab, const filemanager::AdminSessionStatus& status) {
            if (status.state == filemanager::AdminSessionState::Failed && tab.administratorBrowsing) {
              // If the session was already active and failed (inactivity expiry, unexpected termination,
              // or protocol failure), recover the tab back to unprivileged browsing.
              finishAdministratorMode(tab.id, status.message.empty() ? "Administrator Mode ended." : status.message);
              return;
            }
            updateSplitPaneHeaderStyles();
            m_tabBar.markDirty();
            if (tab.id == m_tabs.activeTabId()) {
              updateWindowTitle();
              updateAdminHeaderUi();
            }
            if (m_surface)
              m_surface->requestLayout();
          },
      .onInvalidateMountCapacities =
          [this](const std::filesystem::path& path) { m_places.invalidateMountCapacitiesForPath(path); },
      .onResolvePathAsync = [this](const std::filesystem::path& path) { m_pathCache.resolveAsync(path); },
      .archivePassword = m_modalDialog.makeArchivePasswordResolver(),
      .recentItems =
          [this] {
            if (!m_settings.recentActivityEnabled())
              return std::vector<filemanager::RecentActivityItem>{};
            (void)m_recentActivity.load();
            return m_recentActivity.recentItems();
          },
      .browseSmbServer =
          [this](std::string uri, GCancellable* cancellable, auto complete) {
            m_shareOpener.browseSmbServer(
                std::move(uri), cancellable, [complete = std::move(complete)](auto shares, std::string error) {
                  std::vector<FileEntry> entries;
                  entries.reserve(shares.size());
                  for (auto& share : shares) {
                    FileEntry entry;
                    entry.name = std::move(share.label);
                    entry.absPath = std::move(share.uri);
                    entry.isDir = true;
                    entry.type = "inode/directory";
                    entries.push_back(std::move(entry));
                  }
                  complete(std::move(entries), std::move(error));
                }
            );
          },
  };
}

FileManager::FileManager(std::string initialPath)
    : FileManager(
          StartupOptions{
              .explicitPath = initialPath.empty() ? std::nullopt : std::optional<std::filesystem::path>(initialPath),
              .forceNewWindow = true,
          }
      ) {}

FileManager::FileManager(StartupOptions options)
    : m_startupOptions(std::move(options)), m_operations([this](const FileOperationManager::Operation& operation) {
        if (operation.adminOrigin) {
          const auto& origin = *operation.adminOrigin;
          auto* tab = m_tabs.findTab(origin.tabId);
          const bool sameSession = m_windowOpen
              && tab
              && tab->hasActiveAdminSession()
              && tab->adminSession.sessionGeneration() == origin.sessionGeneration;
          const bool sameContext = sameSession
              && tab->session.navigationGeneration() == origin.navigation
              && tab->session.path() == origin.directory;
          if (sameContext && tab->active)
            setStatus(operation.status);
          else if (sameSession && operation.finished)
            tab->lastStatusMessage = operation.status;

          if (operation.finished) {
            using Kind = FileOperationManager::Kind;
            if (m_inlineRenameTarget && m_inlineRenameTarget->operationId == operation.id) {
              m_inlineRenameTarget.reset();
              if (sameContext && tab->active && operation.succeeded && m_renamePath == operation.source) {
                m_refreshAfterRename = false;
                cancelRename();
              }
            }
            if (sameContext && operation.succeeded) {
              if (operation.kind == Kind::Rename) {
                tab->renameSelectedPath(operation.source, operation.destination);
              } else if (operation.kind == Kind::CreateFolder || operation.kind == Kind::CreateFile) {
                tab->selectSingle(operation.destination);
                if (tab->active)
                  m_pendingInlineRenamePath = operation.destination;
              }
            }
            m_transfers.onOperationFinished(operation);
            m_clipboard.onOperationFinished(operation);
            if (operation.mutated || operation.outcomeUncertain) {
              for (const auto& other : m_tabs.tabs()) {
                if (!m_windowOpen || other->session.browsingTrash() || (other.get() == tab && !sameSession))
                  continue;
                const auto& directory = other->session.path();
                if (directory != origin.directory
                    && (operation.source.empty() || directory != std::filesystem::path(operation.source).parent_path())
                    && std::ranges::none_of(operation.movedSources, [&](const auto& source) {
                         return directory == std::filesystem::path(source).parent_path();
                       }))
                  continue;
                if (sameContext && other.get() == tab)
                  tab->operationResultAfterRefresh = operation.status;
                if (other->active) {
                  other->session.setNextEnumerateUserInitiated(false);
                  other->session.refreshPreservingSelection();
                } else {
                  other->needsRefresh = true;
                }
              }
              m_places.refreshCapacities();
            }
            if (!m_operations.active() && ((!m_windowOpen && m_clipboard.pendingClipboardReads() == 0) || m_quitting))
              m_running = false;
          }
          syncProgressWindow();
          return;
        }
        if (operation.finished) {
          setStatus(operation.status);
          if (operation.succeeded && operation.kind == FileOperationManager::Kind::Rename) {
            for (const auto& tabPtr : m_tabs.tabs())
              tabPtr->renameSelectedPath(operation.source, operation.destination);
          }
          if (m_inlineRenameTarget && m_inlineRenameTarget->operationId == operation.id) {
            const auto renameTarget = *m_inlineRenameTarget;
            m_inlineRenameTarget.reset();
            if (operation.succeeded
                && renameTarget.tabId == m_tabs.activeTabId()
                && m_renamePath == std::filesystem::path(operation.source)) {
              // The completion below refreshes once, after selection follows the new path.
              activeSession().clearPendingMonitorChanges();
              m_refreshAfterRename = false;
              cancelRename();
            }
          }
          if (const auto createIt = m_createRequests.find(operation.id); createIt != m_createRequests.end()) {
            const auto createReq = createIt->second;
            m_createRequests.erase(createIt);
            if (operation.succeeded
                && (operation.kind == FileOperationManager::Kind::CreateFile
                    || operation.kind == FileOperationManager::Kind::CreateFolder)) {
              if (auto* originTab = m_tabs.findTab(createReq.tabId); originTab
                  && (originTab->session.navigationGeneration() == createReq.navigation
                      && std::filesystem::path(operation.destination).parent_path() == originTab->session.path())) {
                originTab->selectSingle(operation.destination, false);
                if (originTab->id == m_tabs.activeTabId())
                  m_pendingInlineRenamePath = operation.destination;
                else if (auto* slot = findPaneSlot(originTab->id); slot != nullptr && slot->grid != nullptr)
                  slot->grid->notifyDataChanged();
              }
            }
          }
          m_transfers.onOperationFinished(operation);
          const bool pastedEntries = m_clipboard.onOperationFinished(operation);
          const bool wastebinOperation = operation.kind == FileOperationManager::Kind::Restore
              || operation.kind == FileOperationManager::Kind::EmptyWastebin;
          const bool anyTrashChange = wastebinOperation
              || operation.kind == FileOperationManager::Kind::Trash
              || operation.kind == FileOperationManager::Kind::TrashToHome;
          if (!operation.succeeded && !operation.cancelled && operation.trashFallback.has_value() && m_windowOpen) {
            m_trashFallbackDialog.show(
                *operation.trashFallback,
                [this](std::vector<std::string> sources) {
                  if (!sources.empty() && m_windowOpen)
                    m_operations.trashToHomeWastebin(std::move(sources));
                },
                [this](std::vector<std::string> sources) {
                  if (sources.empty() || !m_windowOpen)
                    return;
                  const auto prompt = filemanager::permanentDeletePrompt(sources, sources.size());
                  showDialog(
                      "Permanently delete?", prompt,
                      {{"Cancel", 0, filemanager::DialogChoiceStyle::Cancel},
                       {"Delete", 1, filemanager::DialogChoiceStyle::Destructive}},
                      [this, sources = std::move(sources)](int response) mutable {
                        if (response == 1 && m_windowOpen)
                          m_operations.removePermanently(std::move(sources));
                      },
                      nullptr, filemanager::DialogStyle::Warning
                  );
                }
            );
          }
          // A drop target can request an archive export while the pointer is
          // still held. Refreshing the view here would cancel the source drag.
          const bool dirtyChange = !operation.temporaryArchiveExport
              && (operation.succeeded || operation.mutated || wastebinOperation || pastedEntries);
          if (dirtyChange && m_windowOpen) {
            if (wastebinOperation || operation.undoUnavailable || !operation.succeeded)
              activeTab().operationResultAfterRefresh = operation.status;
            enumerate(activeSession().path());
          }
          if (dirtyChange) {
            const auto activeId = m_tabs.activeTabId();
            const bool historyReplay = operation.kind == FileOperationManager::Kind::Undo
                || operation.kind == FileOperationManager::Kind::Redo;
            const auto matchesDir = [this](const std::filesystem::path& tabPath, const std::filesystem::path& dir) {
              if (dir.empty())
                return false;
              if (filemanager::normalizeTabPath(tabPath) == filemanager::normalizeTabPath(dir))
                return true;
              const auto same = m_pathCache.sameDirectoryPathCached(tabPath, dir);
              return same.value_or(true);
            };
            const auto srcParent = operation.source.empty() ? std::filesystem::path{}
                                                            : std::filesystem::path(operation.source).parent_path();
            const std::filesystem::path dstPath(operation.destination);
            const auto dstParent = dstPath.empty() ? std::filesystem::path{} : dstPath.parent_path();
            for (const auto& tabPtr : m_tabs.tabs()) {
              if (tabPtr->id == activeId)
                continue;
              if (tabPtr->session.browsingTrash()) {
                if (anyTrashChange || historyReplay)
                  tabPtr->needsRefresh = true;
                continue;
              }
              if (tabPtr->session.search().active()
                  || historyReplay
                  || matchesDir(tabPtr->session.path(), srcParent)
                  || matchesDir(tabPtr->session.path(), dstPath)
                  || matchesDir(tabPtr->session.path(), dstParent)) {
                tabPtr->needsRefresh = true;
                continue;
              }
              for (const auto& completed : operation.completedEntries) {
                if (matchesDir(tabPtr->session.path(), std::filesystem::path(completed.path).parent_path())) {
                  tabPtr->needsRefresh = true;
                  break;
                }
              }
            }
          }
          if (operation.succeeded || operation.mutated)
            m_places.refreshCapacities();
          if (!m_operations.active() && !m_windowOpen && m_clipboard.pendingClipboardReads() == 0)
            m_running = false;
          if (!m_operations.active() && m_quitting)
            m_running = false;
        } else {
          using Kind = FileOperationManager::Kind;
          const bool transferProgressKind = operation.kind == Kind::Copy
              || operation.kind == Kind::Duplicate
              || operation.kind == Kind::Move
              || operation.kind == Kind::Compress
              || operation.kind == Kind::Extract
              || operation.kind == Kind::TrashToHome;
          if (transferProgressKind) {
            updateStatusBar();
          } else {
            setStatus(operation.status);
          }
        }
        syncProgressWindow();
      }),
      m_adapter(std::make_unique<Adapter>(*this)),
      m_tabs(initialWindowLocation(), directoryViewForPath(initialWindowLocation()), makeTabManagerCallbacks()),
      m_menus(
          m_wayland, m_renderContext, m_menuAnimations, m_dispatcher, m_settings, m_operations, m_tabs, m_listHeader,
          m_places, m_checksumDialog, m_helpDialog, m_protectedFiles, m_launcher, m_clipboard, m_transfer,
          {
              .mainSurface = [this] { return m_surface.get(); },
              .lastInputSerial = [this] { return m_lastInputSerial; },
              .setLastInputSerial = [this](std::uint32_t serial) { m_lastInputSerial = serial; },
              .isModalOpen = [this] { return m_modalDialog.isOpen(); },
              .isRenaming = [this] { return m_renamePath.has_value(); },
              .alwaysShowTabBar = [this] { return m_alwaysShowTabBar; },
              .openTabsInBackground = [this] { return m_openTabsInBackground; },
              .canChangeSelection = [this] { return canChangeSelection(); },
              .selectedPath = [this] { return activeTab().selectedPath(); },
              .selectedPaths = [this] -> const std::unordered_set<std::string>& { return activeTab().selectedPaths(); },
              .selectedPathsOrdered = [this] { return selectedPaths(); },
              .symlinkSelection = [this] { return symlinkSelection(); },
              .checksumMenuEntry = [this] { return checksumMenuEntry(); },
              .onSelectSingleForContextMenu =
                  [this](std::size_t index) { m_selection.selectSingleForContextMenu(index); },
              .onClearSelectionForEmptyMenu = [this] { m_selection.clearSelectionForEmptyMenu(); },
              .onStatus = [this](std::string text) { setStatus(std::move(text)); },
              .onRequestLayout =
                  [this] {
                    if (m_surface)
                      m_surface->requestLayout();
                  },
              .activateArchiveAction = [this](int id) { return activateArchiveAction(id); },
              .activateSearchScopeEntry = [this](
                                              const ContextMenuControlEntry& entry
                                          ) { return m_searchBarController.activateScopeEntry(entry); },
              .activateSearchFilterEntry = [this](
                                               const ContextMenuControlEntry& entry
                                           ) { return m_searchBarController.activateFilterEntry(entry); },
              .activateSearchHistoryEntry = [this](
                                                const ContextMenuControlEntry& entry
                                            ) { return m_searchBarController.activateHistoryEntry(entry); },
              .selectSearchMode = [this](filemanager::SearchMode mode) { selectSearchMode(mode); },
              .enterAdministratorMode = [this](
                                            filemanager::TabId tabId, std::optional<std::filesystem::path> target
                                        ) { (void)enterAdministratorMode(tabId, std::move(target)); },
              .showChecksumDialog = [this] { showChecksumDialog(); },
              .launchNewWindow = [this](const std::filesystem::path& path) { launchNewWindow(path); },
              .activateSelected = [this] { activateSelected(); },
              .activatePath = [this](const std::filesystem::path& path) { activatePath(path); },
              .browseArchive =
                  [this](const auto& path) {
                    const auto& tab = activeTab();
                    const auto& entries = tab.session.entries();
                    const auto entry = std::ranges::find(entries, path, &FileEntry::absPath);
                    if (entry != entries.end() && filemanager::canBrowseArchive(tab, *entry))
                      navigateLocation({path, std::string{}});
                  },
              .openArchiveMember =
                  [this](const std::filesystem::path& member, bool withApp) { openArchiveMember(member, withApp); },
              .pinPlace = [this](const std::filesystem::path& path) { pinPlace(path); },
              .openProperties = [this](const std::filesystem::path& path) { openProperties(path); },
              .openVolumeProperties =
                  [this](const filemanager::Place& place) {
                    if (!m_propertiesWindow)
                      m_propertiesWindow = std::make_unique<PropertiesWindow>(
                          m_wayland, m_renderContext, m_settings, m_runtimeState, m_operations, m_pickerThumbnails,
                          [this](std::string text) {
                            writeDesktopClipboard(std::move(text), "text/plain;charset=utf-8");
                          }
                      );
                    if (!m_propertiesWindow->openVolume(place, m_surface.get()))
                      setStatus("Could not open Properties window");
                  },
              .requestQuit = [this] { requestQuit(m_surface.get()); },
              .openNewTab = [this] { (void)openNewTab(); },
              .reopenClosedTab = [this] { (void)reopenClosedTab(); },
              .closeTab = [this](filemanager::TabId tabId) { (void)closeTab(tabId); },
              .duplicateTab = [this](filemanager::TabId tabId) { (void)duplicateTab(tabId); },
              .closeOtherTabs = [this](filemanager::TabId tabId) { (void)closeOtherTabs(tabId); },
              .closeTabsToRight = [this](filemanager::TabId tabId) { (void)closeTabsToRight(tabId); },
              .contextMenuTabId = [this] { return m_tabBar.contextMenuTabId(); },
              .openFolderInNewTab = [this](
                                        const std::filesystem::path& path, bool activate
                                    ) { (void)openFolderInNewTab(path, activate); },
              .openQuickLook = [this] { (void)openQuickLook(); },
              .openPreferences = [this] { openPreferences(); },
              .setPreviewMode = [this](filemanager::PreviewMode mode) { setPreviewMode(mode); },
              .setThumbnailPolicy = [this](filemanager::ThumbnailPolicy policy) { setThumbnailPolicy(policy); },
              .inspectThumbnailCache = [this](bool clear) { inspectThumbnailCache(clear); },
              .goToLinkTarget = [this](const std::filesystem::path& link) { goToLinkTarget(link); },
              .navigate = [this](const std::filesystem::path& path) { navigate(path); },
              .navigateTrash = [this] { navigateTrash(); },
              .enumerate = [this](const std::filesystem::path& path) { enumerate(path); },
              .setAlwaysShowTabBar = [this](bool show) { setAlwaysShowTabBar(show); },
              .setOpenTabsInBackground = [this](bool bg) { setOpenTabsInBackground(bg); },
              .handleLocationInputAction = [this](int id) { handleLocationInputAction(id); },
              .recordAdminTabUserActivity = [this](filemanager::BrowserTab& tab) { recordAdminTabUserActivity(tab); },
              .changeSelection = [this](SelectionChange change) { changeSelection(change); },
              .togglePatternSelection = [this] { togglePatternSelection(); },
              .duplicateSelection = [this] { duplicateSelection(); },
              .createSelectionSymlink = [this] { createSelectionSymlink(); },
              .showSymlinkDialog = [this] { showSymlinkDialog(); },
              .restoreWastebinSelection = [this](bool chooseDest) { restoreWastebinSelection(chooseDest); },
              .confirmEmptyWastebin = [this] { confirmEmptyWastebin(); },
              .copyToDesktopClipboard = [this](bool cut) { copyToDesktopClipboard(cut); },
              .beginRename = [this] { beginRename(); },
              .trashSelection = [this] { confirmTrashSelection(); },
              .confirmPermanentDelete = [this] { confirmPermanentDelete(); },
              .createNewItem = [this](int id) { createNewItem(id); },
              .setViewMode = [this](filemanager::BrowseViewMode mode) { setViewMode(mode); },
              .adjustViewScale = [this](float scale) { adjustViewScale(scale); },
              .setSortField = [this](FileDialogSortField field) { setSortField(field); },
              .toggleSortOrder = [this] { toggleSortOrder(); },
              .toggleSearchHidden = [this] { toggleSearchOption(&filemanager::SearchOptions::showHidden); },
              .persistFileViewState = [this] { persistFileViewState(); },
              .saveFolderView = [this](bool reset) { saveCurrentFolderView(reset); },
              .syncSortOrHiddenEntries =
                  [this] {
                    if (m_grid) {
                      m_grid->notifyDataChanged();
                      restoreSelection();
                    }
                  },
              .activeListHeader = [this] -> filemanager::FileListHeaderController& { return activeListHeader(); },
              .splitPane = [this](filemanager::SplitDirection dir) { splitActivePane(dir); },
              .openLocationInSplit = [this](
                                         const filemanager::BrowserLocation& location, filemanager::SplitDirection dir
                                     ) { openLocationInSplit(location, dir); },
              .moveTabToSplit = [this](
                                    filemanager::TabId sourceTabId, filemanager::SplitDirection dir
                                ) { moveTabToActiveSplit(sourceTabId, dir); },
              .closeSplitPane = [this] { closeSplitPane(activeTab().id); },
              .focusNextPane = [this] { focusNextSplitPane(); },
              .refreshNetwork =
                  [this] {
                    if (m_networkDiscovery.refresh())
                      updateStatusBar();
                  },
          }
      ),
      m_tabBar(
          m_tabs, m_settings, m_menuAnimations, m_dispatcher, m_wayland,
          {
              .isAlwaysShowTabBar = [this] { return m_alwaysShowTabBar; },
              .homePath = [] { return std::filesystem::path(g_get_home_dir()); },
              .onNewTab = [this] { openNewTab(); },
              .onActivateTab = [this](filemanager::TabId tabId) { activateTab(tabId); },
              .onCloseTab = [this](filemanager::TabId tabId) { closeTab(tabId); },
              .onReorderTab =
                  [this](filemanager::TabId tabId, std::size_t targetIndex) { m_tabs.reorderTab(tabId, targetIndex); },
              .onOpenTabContextMenu = [this](
                                          std::vector<ContextMenuControlEntry> entries, float x, float y
                                      ) { m_menus.openTabContextMenu(std::move(entries), x, y); },
              .onRequestLayout =
                  [this] {
                    if (m_surface)
                      m_surface->requestLayout();
                  },
              .onRequestRedraw =
                  [this] {
                    if (m_surface)
                      m_surface->requestRedraw();
                  },
              .canHandlePointer = [this] { return !hasActiveGesture(true, true, false); },
              .pointerSerial = [this] { return m_pointerSerial; },
          }
      ),
      m_transfers(
          m_wayland, m_renderContext, m_dispatcher, m_transfer, m_operations, m_tabs, m_places, m_pathCache,
          m_clipboard,
          {
              .mainSurface = [this] { return m_surface.get(); },
              .sceneRoot = [this] { return m_root.get(); },
              .grid = [this] { return m_grid; },
              .isWindowOpen = [this] { return m_windowOpen; },
              .isQuitting = [this] { return m_quitting; },
              .isRenaming = [this] { return m_renamePath.has_value(); },
              .keyboardModifiers = [this] { return m_keyboardModifiers; },
              .pointerSerial = [this] { return m_pointerSerial; },
              .selectedPathsOrdered = [this] { return selectedOperationPaths(); },
              .selectedPath = [this] { return activeTab().selectedPath(); },
              .onClickUnmovedDragItem = [this](
                                            std::size_t index, std::uint32_t clickTime
                                        ) { m_selection.handleUnmovedDragClick(index, clickTime); },
              .onCancelPlaceReorder = [this] { m_places.cancelGesture(); },
              .onClearLastPointerIndex = [this] { m_selection.clearLastPointerIndex(); },
              .onSynthesizeMotion = [this](const PointerEvent& motion) { handlePointer(motion); },
              .onUpdateNavigationControls = [this] { updateNavigationControls(); },
              .onStatus = [this](std::string text) { setStatus(std::move(text)); },
              .fileDropTabAt = [this](float x, float y) { return m_tabBar.fileDropTabAt(x, y); },
              .paneAt = [this](float x, float y) { return paneAt(x, y); },
              .gridForPane = [this](filemanager::TabId paneId) -> VirtualGridView* {
                if (auto* slot = findPaneSlot(paneId))
                  return slot->grid;
                return paneId == m_tabs.activeTabId() ? m_grid : nullptr;
              },
          }
      ) {
  if (const auto stateDir = m_runtimeState.stateDir(); !stateDir.empty()) {
    m_recentActivity.setStoragePath(stateDir / "history/recent_activity.json");
    m_recentActivity.setLockPath(stateDir / "locks/recent_activity.json.lock");
    m_searchHistory.setStoragePath(stateDir / "history/search-history.json");
    m_searchHistory.setLockPath(stateDir / "locks/search-history.json.lock");
  }
  m_recentActivity.setRetention(m_settings.recentRetention());
  (void)m_recentActivity.load();
  m_searchHistory.setRetention(m_settings.searchHistoryRetention());
  (void)m_searchHistory.load();
  m_menus.loadInitialPreference();
  m_alwaysShowTabBar = m_settings.alwaysShowTabBar();
  m_openTabsInBackground = m_settings.openTabsInBackground();
  m_listHeader.loadInitialState();
  m_listHeader.applyTabViewState(activeTab().viewState);
  updateWindowTitle();
  m_settings.setSearchReloadCallback([this](const filemanager::SearchSettings& previous) {
    refreshSearchSettings(previous);
  });
  m_operations.setConflictResolver(m_modalDialog.makeConflictResolver());
  m_operations.setArchivePasswordResolver(m_modalDialog.makeArchivePasswordResolver());
  m_operations.setAdminConflictResolver(
      m_modalDialog.makeConflictResolver(filemanager::ConflictPathAccess::ExecutorOnly)
  );
  m_networkDeviceLabels = m_runtimeState.loadNetworkDeviceLabels();
  m_networkDiscovery.setPlacesProvider([this] { return m_places.discoverPlaces(); });
  m_networkDiscovery.setOnSnapshotChanged([this](const net::discovery::NetworkDiscoverySnapshot& snap) {
    syncNetworkExplorerViews();
    if (!m_selectedNetworkDeviceId.empty()) {
      std::optional<net::discovery::DiscoveredDevice> selected;
      for (const auto& dev : snap.devices) {
        if (dev.id == m_selectedNetworkDeviceId) {
          selected = dev;
          break;
        }
      }
      m_networkDevicePreview.setDevice(
          std::move(selected), snap.adapters, m_enumeratingNetworkSmb, m_networkPreviewStatus
      );
    }
    if (m_windowOpen && activeSession().browsingNetwork()) {
      updateStatusBar();
      if (m_surface) {
        m_surface->requestLayout();
        m_surface->requestRedraw();
      }
    }
  });
  m_operations.setWastebinLockPath(m_runtimeState.wastebinLockPath());
  installInputHooks();
}

bool FileManager::hasActiveGesture(bool includeStatusResize, bool includeListHeader, bool includeTabBar) const {
  const bool anyListHeaderGesture = includeListHeader && std::ranges::any_of(m_paneSlots, [](const PaneSlot& slot) {
                                      return slot.listHeader != nullptr && slot.listHeader->gestureActive();
                                    });
  return m_transfers.isDragPending()
      || m_transfers.isDraggingFiles()
      || m_transfer.dragging()
      || m_places.gestureActive()
      || anyListHeaderGesture
      || (includeListHeader && m_listHeader.gestureActive())
      || (includeTabBar && m_tabBar.gestureActive())
      || m_activeSplitResize.has_value()
      || m_resizingSidebar
      || m_previewResize.has_value()
      || (includeStatusResize && m_resizingStatus)
      || (m_grid && m_grid->rubberBandActive());
}

bool FileManager::canChangeSelection() const {
  return m_grid && !activeSession().loading() && !m_renamePath && !hasActiveGesture();
}

void FileManager::duplicateSelection() {
  auto& tab = activeTab();
  if (!tab.capabilities().canCreate
      || tab.session.browsingTrash()
      || tab.session.loading()
      || !currentDirectoryWritable())
    return;
  auto paths = selectedOperationPaths();
  if (paths.empty())
    return;
  if (const auto id = m_operations.duplicate(
          std::move(paths), tab.session.path().string(),
          filemanager::adminOperationContext(tab.administratorBrowsing ? &tab : nullptr)
      ))
    m_clipboard.registerPasteRequest(id, PasteRequest{tab.id, tab.session.path(), tab.session.navigationGeneration()});
}

void FileManager::createSelectionSymlink() {
  auto& tab = activeTab();
  if (!tab.capabilities().canCreate || tab.session.browsingTrash() || !currentDirectoryWritable())
    return;
  const auto selection = symlinkSelection();
  if (!selection) {
    setStatus("Select one regular file or folder to create a symlink");
    return;
  }
  const auto& [path, directory] = *selection;
  auto name = path.filename().string();
  // Treat compound filename extensions as a unit and retain a leading dot.
  const auto extension = directory ? std::string::npos : name.find('.', 1);
  name.insert(extension == std::string::npos ? name.size() : extension, "-link");
  if (const auto id = m_operations.createSymlink(
          path.string(), (tab.session.path() / name).string(), true,
          filemanager::adminOperationContext(tab.administratorBrowsing ? &tab : nullptr)
      ))
    m_clipboard.registerPasteRequest(id, PasteRequest{tab.id, tab.session.path(), tab.session.navigationGeneration()});
}

FileManager::SymlinkDialogHandlers FileManager::makeSymlinkDialogHandlers() {
  const auto& tab = activeTab();
  const PasteRequest request{tab.id, tab.session.path(), tab.session.navigationGeneration()};
  const bool admin = tab.administratorBrowsing;
  const auto generation = tab.adminSession.sessionGeneration();
  const auto dialogAlive = std::make_shared<bool>(true);
  const auto pickerOwned = std::make_shared<bool>(false);
  return {
      .onSubmit = [this, request, admin, generation](const std::string& name, const std::string& target)
          -> std::optional<filemanager::ModalDialogHost::SymlinkError> {
        using Field = filemanager::ModalDialogHost::SymlinkField;
        using Err = filemanager::ModalDialogHost::SymlinkError;
        if (m_places.hasActiveDeviceOperations() || m_operations.replaying())
          return Err{"Wait for the current operation to finish.", Field::None};
        auto* currentTab = m_tabs.findTab(request.tabId);
        if (currentTab == nullptr
            || request.tabId != m_tabs.activeTabId()
            || request.navigation != currentTab->session.navigationGeneration()
            || currentTab->administratorBrowsing != admin
            || (admin && currentTab->adminSession.sessionGeneration() != generation)
            || currentTab->session.browsingTrash()
            || !currentTab->capabilities().canCreate)
          return Err{"The displayed folder changed. Reopen the dialog in the destination folder.", Field::None};
        if (name.empty())
          return Err{"Enter a symlink name.", Field::Name};
        if (const auto reason = filemanager::invalidFileNameReason(name); !reason.empty())
          return Err{std::string(reason), Field::Name};
        if (target.empty() || target.contains('\0'))
          return Err{"Enter a target path.", Field::Target};
        const auto destination = request.destination / name;
        if (!admin) {
          std::error_code error;
          const auto status = std::filesystem::symlink_status(destination, error);
          if (std::filesystem::exists(status))
            return Err{"An item with that name already exists.", Field::Name};
          if (error && error != std::errc::no_such_file_or_directory)
            return Err{error.message(), Field::Name};
        }
        if (request.destination == currentTab->session.path() && !currentTab->session.currentDirectoryWritable())
          return Err{"The destination folder does not support file creation.", Field::None};
        const auto id = m_operations.createSymlink(
            filemanager::expandHomePath(target, g_get_home_dir()), destination.string(), false,
            filemanager::adminOperationContext(admin ? currentTab : nullptr)
        );
        if (id == 0)
          return Err{"The symlink operation could not be started.", Field::None};
        m_clipboard.registerPasteRequest(id, request);
        return std::nullopt;
      },
      .onBrowseTarget =
          [this, alive = std::weak_ptr<bool>(m_alive), dialogAlive, pickerOwned,
           baseDirectory = request.destination](const std::string& currentTarget) {
            if (!*dialogAlive || m_modalDialog.closeQueued())
              return;
            FileDialogOptions options{
                .mode = FileDialogMode::SelectFileOrFolder,
                .startDirectory = filemanager::resolveSymlinkTargetPickerStartDirectory(
                    currentTarget, baseDirectory, g_get_home_dir()
                ),
                .title = "Choose Symlink Target",
            };
            *pickerOwned = true;
            if (!FileDialog::open(
                    std::move(options),
                    [this, alive, dialogAlive, pickerOwned](std::optional<std::filesystem::path> path) {
                      *pickerOwned = false;
                      const auto locked = alive.lock();
                      if (!locked || !*locked || !*dialogAlive || m_modalDialog.closeQueued() || !path)
                        return;
                      m_modalDialog.setSymlinkTargetPath(path->string());
                    }
                )) {
              *pickerOwned = false;
              m_modalDialog.showSymlinkTargetError("Could not open the target picker.");
            }
          },
      .onDismiss =
          [this, dialogAlive, pickerOwned] {
            *dialogAlive = false;
            if (*pickerOwned) {
              *pickerOwned = false;
              if (m_destinationPicker && m_destinationPicker->isOpen())
                m_destinationPicker->closeFileDialogWithoutResult();
              FileDialog::cancelIfPending();
            }
          },
  };
}

void FileManager::showSymlinkDialog() {
  const auto& tab = activeTab();
  if (!tab.capabilities().canCreate
      || m_modalDialog.isOpen()
      || tab.session.browsingTrash()
      || !currentDirectoryWritable())
    return;
  auto handlers = makeSymlinkDialogHandlers();
  m_modalDialog.showSymlinkDialog(
      std::move(handlers.onSubmit), std::move(handlers.onBrowseTarget), std::move(handlers.onDismiss)
  );
}

void FileManager::beginRename() {
  if (!activeTab().capabilities().canRename) {
    if (activeSession().browsingTrash())
      setStatus("This action is unavailable in Wastebin");
    else if (activeTab().hasActiveAdminSession() && activeSession().loading())
      setStatus("Wait for the folder listing to finish");
    else if (!currentDirectoryWritable())
      setStatus("This directory is read-only");
    else
      setStatus("This action is currently unavailable");
    return;
  }
  const auto paths = selectedPaths();
  if (!paths.empty())
    beginRenamePath(paths.front());
}

void FileManager::beginRenamePath(const std::filesystem::path& path) {
  auto& tab = activeTab();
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
    setStatus(!currentDirectoryWritable() ? "This directory is read-only" : "This action is currently unavailable");
    return;
  }
  if (!m_grid || !m_surface || m_inlineRenameTarget.has_value())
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
  m_selection.clearTypeahead();
  m_grid->setSelectedIndex(index, false);
  m_grid->scrollToIndex(index);
  activeListHeader().revealColumn(ViewColumn::Name);
  m_renamePath = path;
  const auto stablePath = path.string();
  InputArea* editor = m_grid->beginInlineEdit(
      index, stablePath, path.filename().string(),
      [this, path, tabId, isAdminTab, adminSessionGen, navGen, entryHasIdentity, entryIsDirectory, entryDevice,
       entryInode](const std::string& newName) {
        if (newName.empty()) {
          setStatus(entryIsDirectory ? "A folder name cannot be empty." : "A file name cannot be empty.");
          cancelRename();
          return;
        }
        if (const auto reason = filemanager::invalidFileNameReason(newName); !reason.empty()) {
          setStatus(std::string(reason));
          return;
        }
        if (m_inlineRenameTarget.has_value())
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
                  path.string(), destination.string(), entryDevice, entryInode, {},
                  filemanager::adminOperationContext(originTab)
              ))
            m_inlineRenameTarget = InlineRenameTarget{id, tabId, path};
          else
            setStatus("Wait for the current Administrator operation to finish");
          return;
        }
        if (activeTab().administratorBrowsing) {
          cancelRename();
          return;
        }
        struct stat state{};
        if (lstat(path.c_str(), &state) != 0) {
          setStatus("Could not inspect the item: " + std::string(g_strerror(errno)));
          return;
        }
        // Keep the editor and the proposed name until success. Checked rename
        // rejects collisions without offering to overwrite another item.
        if (const auto id =
                m_operations.renameChecked(path.string(), destination.string(), state.st_dev, state.st_ino, {})) {
          m_inlineRenameTarget = InlineRenameTarget{id, tabId, path};
        }
      },
      [this] { cancelRename(); }
  );
  if (editor != nullptr) {
    m_inlineEditArea = editor;
    m_dispatcher.setFocus(editor);
    if (m_surface)
      m_surface->requestLayout();
  } else {
    m_pendingInlineRenamePath = path;
    if (m_surface)
      m_surface->requestLayout();
  }
}

void FileManager::cancelRename() {
  m_wayland.stopKeyRepeat();
  m_selection.clearTypeahead();
  if (m_renamePath && m_grid)
    m_grid->endInlineEdit(m_renamePath->string());
  m_renamePath.reset();
  m_inlineEditArea = nullptr;
  if (m_grid)
    m_dispatcher.setFocus(m_grid->focusArea());
  if (m_surface)
    m_surface->requestLayout();
  auto& session = activeSession();
  if (!session.loading() && session.hasPendingMonitorChanges())
    session.applyPendingMonitorChanges();
  if (m_refreshAfterRename) {
    m_refreshAfterRename = false;
    enumerate(session.path());
  } else {
    session.resumeSearchOrdering();
  }
}

void FileManager::installInputHooks() {
  if (!m_textClipboard) {
    m_textClipboard = std::make_unique<NativeTextClipboard>(
        m_transfer, [this, alive = std::weak_ptr<bool>(m_alive)](std::string text) {
          const auto locked = alive.lock();
          if (locked && *locked)
            writeDesktopClipboard(std::move(text), "text/plain;charset=utf-8");
        }
    );
  }
  g_activeInputHooksOwner = this;
  for (const auto action : kManagedKeybindActions) {
    KeybindMatcher::setMatcher(
        action, [this, alive = std::weak_ptr<bool>(m_alive), action](std::uint32_t sym, std::uint32_t modifiers) {
          const auto locked = alive.lock();
          if (!locked || !*locked)
            return false;
          if (action == KeybindAction::TabPrevious) {
            const std::uint32_t mods = modifiers & (KeyMod::Ctrl | KeyMod::Shift | KeyMod::Alt | KeyMod::Super);
            if ((sym == XKB_KEY_ISO_Left_Tab && (mods == 0U || mods == KeyMod::Shift))
                || (sym == XKB_KEY_Tab && mods == KeyMod::Shift))
              return true;
          } else if (action == KeybindAction::TabNext) {
            const std::uint32_t mods = modifiers & (KeyMod::Ctrl | KeyMod::Shift | KeyMod::Alt | KeyMod::Super);
            if (sym == XKB_KEY_Tab && mods == 0U)
              return true;
          }
          return m_configService.matchesKeybind(action, sym, modifiers);
        }
    );
  }
  Input::setValidateKeyMatcher([this,
                                alive = std::weak_ptr<bool>(m_alive)](std::uint32_t sym, std::uint32_t modifiers) {
    const auto locked = alive.lock();
    if (locked && *locked && m_configService.matchesKeybind(KeybindAction::Validate, sym, modifiers))
      return true;
    const std::uint32_t mods = modifiers & (KeyMod::Ctrl | KeyMod::Shift | KeyMod::Alt | KeyMod::Super);
    return mods == 0U && (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter);
  });
  Input::setTextClipboard(m_textClipboard.get());
  Input::setReadlineShortcutsEnabled(m_settings.readlineShortcuts());
}

void FileManager::uninstallInputHooks() {
  if (g_activeInputHooksOwner != this)
    return;
  g_activeInputHooksOwner = nullptr;
  for (const auto action : kManagedKeybindActions)
    KeybindMatcher::setMatcher(action, {});
  Input::setValidateKeyMatcher({});
  Input::setTextClipboard(nullptr);
}

FileManager::~FileManager() {
  for (auto& slot : m_paneSlots)
    slot.folderColumns.reset();
  m_columnMetadata.reset();
  *m_alive = false;
  m_addressBarMenu.cancelListing();
  m_wastebinMaintenance.shutdown();
  m_networkDiscovery.shutdown();
  m_shareOpener.shutdown();
  uninstallInputHooks();
  m_operations.shutdown();
  m_checksumDialog.dismiss();
  m_helpDialog.dismiss();
  if (m_patternDropdown)
    m_patternDropdown->closeSelectDropdown();
  m_menuAnimations.cancelAll();
  m_tabBar.detachUi();
  m_menus.closeContextMenu();
  m_transfers.shutdown();
  m_clipboard.shutdown();
  m_customSearches.forceCloseImmediate();
  m_modalDialog.forceCloseImmediate();
  m_launcher.closeApplicationPicker();
  if (m_destinationPicker) {
    m_destinationPicker->closeFileDialogWithoutResult();
    FileDialog::cancelIfPending();
    FileDialog::setPresenter(nullptr);
    m_destinationPicker.reset();
  }
  m_places.shutdown();
  m_protectedFiles.shutdown();
  m_pathCache.cancel();
  m_tabs.shutdownAll();
  m_dispatcher.setTextInputContext(nullptr, nullptr);
  m_dispatcher.setSceneRoot(nullptr);
  if (m_surface)
    m_surface->setSceneRoot(nullptr);
  m_selection.shutdown();
  m_statusSelectionSize.reset();
  releaseSearchThumbnails();
  m_selectionPreview.detach();
  m_networkDevicePreview.detach();
  m_filePreviewRoot = nullptr;
  m_networkPreviewRoot = nullptr;
  TooltipManager::instance().shutdown();
  m_renderContext.cleanup();
  m_sharedContext.cleanup();
}

int FileManager::run() {
  setDiskLogLevel(m_settings.diskLogLevel());
  Logger("files").info("Nythera Files {} starting (pid={})", NYTHERA_VERSION, static_cast<int>(::getpid()));
  installInputHooks();
  std::setlocale(LC_ALL, "");
  std::setlocale(LC_NUMERIC, "C");
  i18n::Service::instance().init();
  Style::setRtl(i18n::Service::instance().rtl());
  m_configService.addReloadCallback(
      [this] {
        Input::setReadlineShortcutsEnabled(m_settings.readlineShortcuts());
        m_appearance.applyThemeAndAppearance();
        IconResolver::invalidateThemeContent();
        if (m_grid)
          m_grid->notifyDataChanged();
        m_places.markDirty(false);
        m_tabBar.updateTheme();
        updateAdminHeaderUi();
        m_modalDialog.updateTheme();
        m_customSearches.updateTheme();
        if (m_settingsWindow)
          m_settingsWindow->updateTheme();
        if (m_root)
          m_root->setFill(colorSpecFromRole(
              ColorRole::SurfaceContainerLow,
              detachedPanelBackgroundOpacityForTransparencyMode(m_settings.transparencyMode())
          ));
        if (m_surface)
          m_surface->requestLayout();
        if (m_modalDialog.isOpen())
          m_modalDialog.requestLayout();
        m_customSearches.requestLayoutIfOpen();
      },
      "file-manager-theme"
  );
  m_settings.setReloadCallback([this](const toml::table& previous) { applyFilesPreferences(previous); });
  applyThumbnailLimits();
  m_operations.setTransferVerification(
      m_settings.verifyTransferChecksums() ? std::optional(m_settings.transferChecksumAlgorithm()) : std::nullopt
  );
  m_operations.setTransferReportAction([this](const auto& operation, auto action) {
    handleTransferReportAction(operation, action);
  });
  m_operations.setUndoRedoEnabled(m_settings.undoRedoEnabled());
  m_operations.setUndoHistoryLimit(static_cast<std::size_t>(m_settings.undoHistoryLimit()));
  syncRelativeTimeRefreshTimer();
  m_wastebinMaintenance.sync(true, false);
  m_themeService.setResolvedCallback([this](const nythera::theme::GeneratedPalette& generated, std::string_view) {
    m_appearance.applyFilesPalette(generated);
  });
  m_appearance.applyThemeAndAppearance();
  m_wayland.setNativeDataTransfer(&m_transfer);
  m_wayland.setTextInputService(&m_textInputService);
  m_wayland.setKeyboardFocusCallback([this](wl_surface* /*surface*/, bool entered) {
    if (!entered) {
      m_keyboardModifiers = 0;
      m_wayland.stopKeyRepeat();
      m_selection.clearTypeahead();
    } else {
      m_keyboardModifiers = m_wayland.keyboardModifiers();
    }
  });
  m_transfers.setupDragHandlers();
  m_wayland.connect();
  m_transfer.setDragIconResources(m_wayland.compositor(), m_wayland.shm());
  if (!m_wayland.hasXdgShell() || m_wayland.compositor() == nullptr || m_wayland.shm() == nullptr)
    throw std::runtime_error("Wayland compositor, shm, and xdg-shell are required");
  m_sharedContext.initialize(m_wayland.display());
  m_renderContext.initialize(m_sharedContext);
  m_renderContext.setTextFontFamily(m_settings.effectiveFontFamily());
  m_renderContext.setTextBaseDirection(i18n::Service::instance().rtl());
  TooltipManager::instance().initialize(m_wayland, &m_configService, &m_renderContext);
  TooltipManager::instance().setFreshHoverPolicy([this] {
    return m_menus.hasOpenPopup()
        || (m_patternDropdown && m_patternDropdown->isSelectDropdownOpen())
        || m_transfers.isDraggingFiles()
        || m_places.gestureActive()
        || m_transfers.isDragPending()
        || m_tabBar.gestureActive()
        || m_resizingSidebar
        || (m_modalDialog.isOpen()
            && (!activeModalDialog().hoverTooltipsEnabled() || activeModalDialog().pointerCaptured()))
        || (m_destinationPicker && m_destinationPicker->isOpen())
        || (!m_modalDialog.isOpen() && m_dispatcher.pointerCaptured())
        || (m_grid && m_grid->rubberBandActive());
  });
  m_dispatcher.setHoverChangeCallback([this](InputArea*, InputArea* next) {
    if (m_surface && !activeModalDialog().hoverTooltipsEnabled())
      TooltipManager::instance().onHoverChange(
          next, m_surface->xdgSurface(), m_wayland.outputForSurface(m_surface->wlSurface())
      );
  });
  m_dispatcher.setFocusChangeCallback([this](InputArea* previous, InputArea* next) {
    InputArea* gridArea = m_grid ? m_grid->focusArea() : nullptr;
    if (next != nullptr && next != gridArea) {
      if (auto* scroll = findEnclosingScrollView(next))
        scrollNodeIntoScrollView(*scroll, nullptr, *next, Style::spaceSm);
    }
    if (m_grid != nullptr && (previous == gridArea || next == gridArea)) {
      if (next == gridArea && m_wayland.lastInputSource() == WaylandSeat::InputSource::Keyboard)
        m_selection.setFocusVisible(true);
      else if (next != gridArea)
        m_selection.setFocusVisible(false);
      m_grid->notifyDataChanged();
      if (m_surface)
        m_surface->requestRedraw();
    }
  });
  m_surface = std::make_unique<ToplevelSurface>(m_wayland);
  m_surface->setRenderContext(&m_renderContext);
  m_surface->setAnimationManager(&m_menuAnimations);
  m_surface->setCloseRequestCallback([this] { return handleWindowCloseRequest(); });
  m_surface->setHazeProfile("files-main");
  m_surface->setClosedCallback([this] {
    m_networkDiscovery.cancel();
    saveWindowSessionState();
    m_instanceRetryTimer.stop();
    m_instanceCoordinator.stop();
    m_fileManagerBus.stop();
    m_customSearches.forceCloseImmediate();
    if (m_modalDialog.isOpen())
      m_modalDialog.forceCloseImmediate();
    m_windowOpen = false;
    if (!m_operations.active())
      m_tabs.shutdownAll();
    if (m_destinationPicker) {
      m_destinationPicker->closeFileDialogWithoutResult();
      FileDialog::cancelIfPending();
    }
    if (m_propertiesWindow)
      m_propertiesWindow->close();
    if (m_settingsWindow)
      m_settingsWindow->close();
    cancelFileGesture();
    TooltipManager::instance().forceDestroy();
    m_places.cancelCapacityQueries();
    m_menus.closeAll();
    struct MainCloseRequest {
      FileManager* self;
      std::weak_ptr<bool> alive;
    };
    g_idle_add(
        [](gpointer context) -> gboolean {
          std::unique_ptr<MainCloseRequest> request(static_cast<MainCloseRequest*>(context));
          const auto locked = request->alive.lock();
          if (!locked || !*locked)
            return G_SOURCE_REMOVE;
          auto* self = request->self;
          self->m_dispatcher.setSceneRoot(nullptr);
          self->releaseSearchThumbnails();
          self->m_selectionPreview.detach();
          self->m_networkDevicePreview.detach();
          self->m_filePreviewRoot = nullptr;
          self->m_networkPreviewRoot = nullptr;
          self->m_previewPane = self->m_previewDivider = nullptr;
          self->m_previewResize.reset();
          if (self->m_surface) {
            self->m_surface->setSceneRoot(nullptr);
            self->m_surface.reset();
          }
          self->detachSplitWorkspace();
          self->m_listHeader.detachUi();
          self->m_places.detachUi();
          self->m_menus.detachUi();
          self->m_tabBar.detachUi();
          self->m_transfers.detachUi();
          if (self->m_patternDropdown)
            self->m_patternDropdown->closeSelectDropdown();
          self->m_patternBar.detach();
          self->m_statusSelectionSize.reset();
          self->m_addressBarMenu.close();
          self->m_root.reset();
          self->m_patternDropdown.reset();
          self->syncProgressWindow();
          self->m_decorationStrip = nullptr;
          self->m_decorationMoveArea = nullptr;
          self->m_minimizeButton = nullptr;
          self->m_maximizeButton = nullptr;
          self->m_closeButton = nullptr;
          self->m_appBar = nullptr;
          self->m_windowMoveArea = nullptr;
          self->m_windowResizeAreas.fill(nullptr);
          self->m_appBrandContainer = nullptr;
          self->m_adminHeaderContainer = nullptr;
          self->m_adminHeaderSeparator = nullptr;
          self->m_adminHeaderShield = nullptr;
          self->m_adminHeaderLabel = nullptr;
          self->m_adminFinishButton = nullptr;
          self->m_grid = nullptr;
          self->m_splitButton = nullptr;
          self->m_fileControlsReveal = nullptr;
          self->m_viewButtons.fill(nullptr);
          self->m_addressBar = nullptr;
          self->m_locationInput = nullptr;
          self->m_searchBarController.detachUi();
          self->m_statusLabel = nullptr;
          self->m_statusDetailLabel = nullptr;
          self->m_networkCoverageLabel = nullptr;
          self->m_statusSummary = nullptr;
          self->m_selectionDependencyHint = nullptr;
          self->m_transferStatusRow = nullptr;
          self->m_transferStatusIcon = nullptr;
          self->m_transferStatusOpLabel = nullptr;
          self->m_transferStatusProgress = nullptr;
          self->m_transferStatusPercentLabel = nullptr;
          self->m_transferStatusBytesLabel = nullptr;
          self->m_transferStatusSpeedLabel = nullptr;
          self->m_transferStatusThrottle = {};
          if (!self->m_operations.active() && self->m_clipboard.pendingClipboardReads() == 0)
            self->m_running = false;
          return G_SOURCE_REMOVE;
        },
        new MainCloseRequest{this, m_alive}
    );
  });
  m_surface->setConfigureCallback([this](std::uint32_t, std::uint32_t) { m_surface->requestLayout(); });
  m_surface->setPrepareFrameCallback([this](bool update, bool layout) { prepareFrame(update, layout); });
  m_windowTitle =
      filemanager::windowTitleForPath(activeSession().path(), g_get_home_dir(), activeTab().hasActiveAdminSession());
  const auto geometry = (m_settings.rememberWindowGeometry() ? m_runtimeState.loadMainWindowGeometry() : std::nullopt)
                            .value_or(filemanager::WindowGeometryState{});
  m_desktopDecorationPolicy = filemanager::detectDesktopDecorationPolicy(filemanager::currentDesktopEnvironmentInfo());
  const auto initialDecorations = filemanager::resolveWindowDecorations(
      m_settings.windowDecorationsMode(), m_desktopDecorationPolicy, ToplevelDecorationMode::Unknown
  );
  ToplevelSurfaceConfig config{
      .width = geometry.width,
      .height = geometry.height,
      .minWidth = 560,
      .minHeight = 380,
      .maxWidth = 0,
      .maxHeight = 0,
      .title = m_windowTitle,
      .appId = "dev.nythera.FileManager",
      .maximized = geometry.maximized,
      .enableDecorationNegotiation = true,
      .decorationPreference = initialDecorations.requestedPreference,
  };
  m_surface->setDecorationModeCallback([this](ToplevelDecorationMode) { syncWindowDecorations(false); });
  wl_output* output = m_wayland.outputs().empty() ? nullptr : m_wayland.outputs().front().output;
  if (!m_surface->initialize(output, config))
    throw std::runtime_error("could not create xdg_toplevel");
  m_dispatcher.setTextInputContext(m_surface->wlSurface(), &m_textInputService);

  struct InitialScanRequest {
    FileManager* self;
    std::weak_ptr<bool> alive;
  };
  g_idle_add_full(
      G_PRIORITY_DEFAULT_IDLE,
      +[](gpointer data) -> gboolean {
        std::unique_ptr<InitialScanRequest> req(static_cast<InitialScanRequest*>(data));
        if (const auto locked = req->alive.lock(); locked && *locked && req->self->m_windowOpen)
          (void)req->self->m_networkDiscovery.startInitialScan();
        return G_SOURCE_REMOVE;
      },
      new InitialScanRequest{this, m_alive}, nullptr
  );

  m_thumbnailPendingSub = m_pickerThumbnails.subscribePendingUpload([this] {
    if (m_surface)
      m_surface->requestUpdate();
    if (m_quickLookOpen)
      m_modalDialog.requestLayout();
    if (m_propertiesWindow)
      m_propertiesWindow->requestThumbnailUpdate();
  });

  m_pickerHosts.registerHost(
      [this](wl_surface* surface) -> std::optional<LayerPopupParentContext> {
        auto* parent = m_surface.get();
        if (m_settingsWindow && m_settingsWindow->wlSurface() == surface)
          parent = m_settingsWindow->surface();
        else if (activeModalDialog().ownsSurface(surface))
          parent = activeModalDialog().surface();
        if (!parent || surface != parent->wlSurface())
          return std::nullopt;
        return LayerPopupParentContext{
            .surface = surface,
            .xdgSurface = parent->xdgSurface(),
            .xdgToplevel = parent->xdgToplevel(),
            .output = m_wayland.outputForSurface(surface),
            .width = parent->width(),
            .height = parent->height()
        };
      },
      {}, {},
      [this] -> std::optional<LayerPopupParentContext> {
        if (activeModalDialog().isOpen())
          return m_pickerHosts.contextForSurface(activeModalDialog().wlSurface());
        return m_surface ? m_pickerHosts.contextForSurface(m_surface->wlSurface()) : std::nullopt;
      }
  );
  m_destinationPicker = std::make_unique<FileDialogPopup>();
  m_destinationPicker->initialize(m_wayland, m_configService, m_renderContext, m_pickerHosts, m_pickerThumbnails);
  FileDialog::setPresenter(m_destinationPicker.get());
  m_menus.initializePopups(m_configService, m_pickerHosts);

  m_wayland.setPointerEventCallback([this](const PointerEvent& event) {
    if (event.type == PointerEvent::Type::Button && event.pressed)
      m_addressBarMenu.cancelListing();
    if (m_launcher.handleAppPickerPointer(event))
      return;
    if (m_destinationPicker && m_destinationPicker->onPointerEvent(event))
      return;
    if (m_propertiesWindow && m_propertiesWindow->isOpen() && m_propertiesWindow->ownsSurface(event.surface))
      m_propertiesWindow->handlePointer(event);
    else if (m_settingsWindow && m_settingsWindow->isOpen() && m_settingsWindow->ownsSurface(event.surface))
      (void)m_settingsWindow->handlePointer(event);
    else
      handlePointer(event);
  });
  m_dispatcher.setCursorShapeCallback([this](std::uint32_t serial, std::uint32_t shape) {
    m_wayland.setCursorShape(serial, shape);
  });
  m_wayland.setKeyboardEventCallback([this](const KeyboardEvent& event) {
    if (event.pressed && !event.repeat) {
      m_addressBarMenu.cancelListing();
      m_lastInputSerial = m_wayland.lastInputSerial();
    }
    if (m_launcher.isApplicationPickerOpen() && m_launcher.handleKeyboard(event))
      return;
    if (m_destinationPicker && m_destinationPicker->handlesKeyboardForSurface(m_wayland.lastKeyboardSurface()))
      m_destinationPicker->onKeyboardEvent(event);
    else if (m_menus.isContextMenuOpen() && m_menus.handleKeyboard(event))
      return;
    else if (m_patternDropdown && m_patternDropdown->isSelectDropdownOpen())
      m_patternDropdown->onKeyboardEvent(event);
    else if (activeModalDialog().ownsSurface(m_wayland.lastKeyboardSurface()))
      activeModalDialog().handleKeyboard(event);
    else if (
        m_propertiesWindow
        && m_propertiesWindow->isOpen()
        && m_propertiesWindow->ownsSurface(m_wayland.lastKeyboardSurface())
    )
      m_propertiesWindow->handleKeyboard(event);
    else if (
        m_settingsWindow && m_settingsWindow->isOpen() && m_settingsWindow->ownsSurface(m_wayland.lastKeyboardSurface())
    )
      m_settingsWindow->handleKeyboard(event);
    else if (m_modalDialog.isOpen()) {
      // While a nested editor is open, the management surface stays visible but modal.
      if (!m_customSearches.isChildOpen())
        m_modalDialog.handleKeyboard(event);
    } else if (m_progressWindow.ownsSurface(m_wayland.lastKeyboardSurface()))
      m_progressWindow.handleKeyboard(event);
    else
      handleKeyboard(event);
  });
  m_wayland.setKeyboardModifiersCallback([this](std::uint32_t modifiers) {
    m_keyboardModifiers = modifiers;
    m_transfer.updateDragTarget();
    if (m_transfers.isDraggingFiles() && m_surface)
      m_surface->requestUpdate();
  });
  restoreWindowTabs();
  navigate(activeSession().path(), false);
  if (!m_recentActivity.storagePath().empty()) {
    (void)m_settingsFileWatcher.watch(
        m_recentActivity.storagePath(),
        [this] {
          if (m_windowOpen && m_settings.recentActivityEnabled() && activeSession().browsingRecent())
            enumerate(activeSession().path());
        },
        FileWatcher::WatchTrigger::WriteCompleted
    );
  }
  startInstanceCoordinator();
  startFileManagerBus();
  if (!m_instanceCoordinator.listening() && !filemanager::InstanceCoordinator::defaultSocketPath().empty()) {
    m_instanceRetryTimer.startRepeating(std::chrono::seconds(1), [this] {
      startInstanceCoordinator();
      if (m_instanceCoordinator.listening())
        m_instanceRetryTimer.stop();
    });
  }
  m_settings.setProblemCallback(filemanager::notifyInvalidConfiguration);
  m_settings.setManualReloadCallback(filemanager::notifyConfigurationReloaded);
  TimerPollSource timers;
  KeyRepeatPollSource keyRepeat(m_wayland);
  MainLoop loop(
      m_wayland,
      [this, &timers, &keyRepeat] {
        return std::vector<PollSource*>{&m_gioPollSource,
                                        &m_configPollSource,
                                        &m_settings,
                                        &m_pickerThumbnails,
                                        &timers,
                                        &keyRepeat,
                                        &m_transfer,
                                        &m_instanceCoordinator,
                                        &m_settingsFileWatchSource};
      },
      [this] { return !m_running && !m_transfer.ownsSelection() && !m_transfer.busy(); },
      [this] {
        if (m_destinationPicker) {
          m_destinationPicker->closeFileDialogWithoutResult();
          FileDialog::cancelIfPending();
        }
        m_launcher.closeApplicationPicker();
        m_tabBar.detachUi();
        cancelFileGesture();
        TooltipManager::instance().forceDestroy();
        m_dispatcher.setTextInputContext(nullptr, nullptr);
        m_dispatcher.setSceneRoot(nullptr);
        m_customSearches.forceCloseImmediate();
        m_modalDialog.forceCloseImmediate();
        m_progressWindow.close();
        if (m_surface) {
          m_surface->setSceneRoot(nullptr);
          m_surface.reset();
        }
      },
      [this] { m_running = false; }
  );
  loop.run();
  Logger("files").info("Nythera Files shutting down cleanly");
  flushLogFile();
  return 0;
}

void FileManager::restoreWastebinSelection(bool chooseDestination) {
  const auto& session = activeSession();
  if (!session.browsingTrash() || !m_windowOpen)
    return;
  if (m_places.hasActiveDeviceOperations()) {
    setStatus("Wait for the device operation to finish");
    return;
  }
  if (std::ranges::any_of(m_operations.operations(), [](const auto& operation) {
        return operation.kind == FileOperationManager::Kind::EmptyWastebin && !operation.finished;
      })) {
    setStatus("Wait for Wastebin emptying to finish");
    return;
  }
  std::vector<std::string> uris;
  for (const auto& path : selectedPaths()) {
    const auto found = session.trashUris().find(path);
    if (found == session.trashUris().end()) {
      setStatus("A selected Wastebin item is no longer available; refresh the view");
      return;
    }
    uris.push_back(found->second);
  }
  if (uris.empty())
    return;
  if (!chooseDestination) {
    m_operations.restore(std::move(uris));
    return;
  }
  FileDialogOptions options{
      .mode = FileDialogMode::SelectFolder, .startDirectory = g_get_home_dir(), .title = "Restore to…"
  };
  const std::weak_ptr<bool> alive = m_alive;
  if (!FileDialog::open(
          std::move(options), [this, alive, tabId = activeTab().id, uris = std::move(uris)](auto destination) mutable {
            const auto locked = alive.lock();
            if (!locked || !*locked || !m_windowOpen || !destination)
              return;
            if (const auto* tab = m_tabs.findTab(tabId); tab && !tab->hasActiveAdminSession())
              m_operations.restore(std::move(uris), destination->string());
          }
      ))
    setStatus("Could not open the destination picker");
}

void FileManager::confirmTrashSelection() {
  const auto& tab = activeTab();
  const auto& session = tab.session;
  if (session.browsingTrash())
    return;
  if (!tab.capabilities().canMutate || !tab.capabilities().canTrash) {
    setStatus(tab.mutationUnavailableMessage());
    return;
  }
  auto targets = selectedOperationPaths();
  if (targets.empty())
    return;
  if (!m_settings.confirmMoveToWastebin()) {
    m_operations.trash(std::move(targets));
    return;
  }
  std::string message;
  if (targets.size() == 1) {
    const auto name = std::filesystem::path(targets.front()).filename().string();
    message = "Move \"" + filemanager::sanitizeFilenameForDisplay(name) + "\" to Wastebin?";
  } else {
    message = std::format("Move {} selected items to Wastebin?", targets.size());
  }
  showDialog(
      "Move to Wastebin?", std::move(message),
      {{"Cancel", 0, filemanager::DialogChoiceStyle::Cancel},
       {"Move to Wastebin", 1, filemanager::DialogChoiceStyle::Destructive}},
      [this, tabId = tab.id, targets = std::move(targets)](int response) mutable {
        const auto* origin = m_tabs.findTab(tabId);
        if (response != 1
            || !origin
            || origin->session.browsingTrash()
            || !origin->capabilities().canMutate
            || !origin->capabilities().canTrash)
          return;
        m_operations.trash(std::move(targets));
      }
  );
}

void FileManager::confirmEmptyWastebin() {
  if (!m_windowOpen)
    return;
  if (m_operations.active() || m_places.hasActiveDeviceOperations()) {
    setStatus("Wait for the current operation to finish before emptying Wastebin");
    return;
  }
  if (!m_settings.confirmEmptyWastebin()) {
    emptyWastebinAfterConfirmation(activeTab().id, 1);
    return;
  }
  showDialog(
      "Empty Wastebin?",
      "Permanently delete all items in Wastebin, including Wastebins on mounted filesystems?\n\n"
      "This cannot be undone. These items cannot be restored from Wastebin afterwards.",
      {{"Cancel", 0, filemanager::DialogChoiceStyle::Cancel},
       {"Empty Wastebin", 1, filemanager::DialogChoiceStyle::Destructive}},
      [this, id = activeTab().id](int response) { emptyWastebinAfterConfirmation(id, response); }, nullptr,
      filemanager::DialogStyle::Warning
  );
}

void FileManager::emptyWastebinAfterConfirmation(filemanager::TabId originatingTab, int response) {
  if (response != 1 || !m_windowOpen || !m_tabs.findTab(originatingTab))
    return;
  if (m_operations.active() || m_places.hasActiveDeviceOperations())
    setStatus("Wait for the current operation to finish before emptying Wastebin");
  else
    m_operations.emptyWastebin(true);
}

void FileManager::pinPlace(const std::filesystem::path& path) {
  auto& tab = activeTab();
  if (!tab.administratorBrowsing) {
    m_places.savePlace(path);
    return;
  }
  const auto generation = tab.adminSession.sessionGeneration();
  (void)tab.adminSession.statInfoAsync(
      path, true,
      [this, alive = std::weak_ptr<bool>(m_alive), path, id = tab.id,
       generation](bool ok, const auto& record, auto, const std::string&) {
        const auto token = alive.lock();
        if (!token || !*token)
          return;
        const auto* origin = m_tabs.findTab(id);
        if (!m_windowOpen
            || !origin
            || !origin->hasActiveAdminSession()
            || origin->adminSession.sessionGeneration() != generation)
          return;
        if (ok && record.exists && record.isDir)
          m_places.savePlace(path, true);
        else if (origin->active)
          setStatus("This folder is unavailable");
      }
  );
}

void FileManager::handleLocationInputAction(int id) {
  if (m_locationInput == nullptr)
    return;
  switch (id) {
  case kLocationCut:
    m_locationInput->cutSelectedText();
    break;
  case kLocationCopy:
    (void)m_locationInput->copySelectedText();
    break;
  case kLocationPaste:
    pasteLocationFromClipboard();
    break;
  case kLocationSelectAll:
    m_locationInput->selectAll();
    break;
  default:
    break;
  }
}

void FileManager::submitLocationInput(std::string value) {
  if (!filemanager::isSmbLocationInput(value)) {
    navigate(filemanager::expandHomePath(value, g_get_home_dir()));
    setLocationEditMode(false);
    return;
  }

  setLocationEditMode(false);
  if (activeTab().hasActiveAdminSession()) {
    setStatus("Network browsing is unavailable in Administrator Mode");
    return;
  }

  value.replace(0, 3, "smb");
  openNetworkDestination({
      .protocol = net::discovery::FilesystemProtocol::Smb,
      .label = "SMB location",
      .uri = std::move(value),
      .mountedPath = {},
  });
}

void FileManager::confirmPermanentDelete() {
  const auto& tab = activeTab();
  const auto& session = tab.session;
  if (!tab.capabilities().canMutate) {
    setStatus(tab.mutationUnavailableMessage());
    return;
  }
  auto targets = selectedOperationPaths();
  if (targets.empty())
    return;
  if (session.browsingTrash()) {
    std::vector<std::string> uris;
    for (const auto& path : targets) {
      const auto item = session.trashUris().find(path);
      if (item == session.trashUris().end()) {
        setStatus("A selected Wastebin item is no longer available; refresh the view");
        return;
      }
      if (!item->second.starts_with("smb://"))
        return;
      uris.push_back(item->second);
    }
    const auto prompt = filemanager::permanentDeletePrompt(targets, targets.size());
    showDialog(
        "Permanently delete?", prompt,
        {{"Cancel", 0, filemanager::DialogChoiceStyle::Cancel},
         {"Delete", 1, filemanager::DialogChoiceStyle::Destructive}},
        [this, uris = std::move(uris)](int response) mutable {
          if (response == 1 && m_windowOpen)
            m_operations.removeWastebinItems(std::move(uris));
        },
        nullptr, filemanager::DialogStyle::Warning
    );
    return;
  }
  const auto prompt = filemanager::permanentDeletePrompt(targets, targets.size());
  showDialog(
      "Permanently delete?", prompt,
      {{"Cancel", 0, filemanager::DialogChoiceStyle::Cancel},
       {"Delete", 1, filemanager::DialogChoiceStyle::Destructive}},
      [this, tabId = tab.id, admin = tab.administratorBrowsing, generation = tab.adminSession.sessionGeneration(),
       navigation = session.navigationGeneration(), targets = std::move(targets)](int response) mutable {
        auto* origin = m_tabs.findTab(tabId);
        if (response != 1 || !origin || origin->administratorBrowsing != admin)
          return;
        if (!admin) {
          if (origin->capabilities().canMutate)
            m_operations.removePermanently(std::move(targets));
          return;
        }
        if (!origin->hasActiveAdminSession()
            || origin->adminSession.sessionGeneration() != generation
            || origin->session.navigationGeneration() != navigation)
          return;
        if (!origin->session.loading()) {
          if (!origin->capabilities().canMutate)
            setStatus("The folder is no longer writable.");
          else if (!m_operations.removePermanently(std::move(targets), filemanager::adminOperationContext(origin)))
            setStatus("Wait for the current Administrator operation to finish");
          return;
        }
        // A refresh temporarily clears the directory writability cache. Ask the
        // authenticated helper for current access before using the confirmed paths.
        const auto directory = origin->session.path();
        const auto alive = std::weak_ptr<bool>(m_alive);
        if (!origin->adminSession.statInfoAsync(
                directory, true,
                [this, alive, tabId, generation, navigation, directory, targets = std::move(targets)](
                    bool ok, const filemanager::AdminStatRecord& record, filemanager::AdminStatusCode,
                    const std::string& reason
                ) mutable {
                  const auto token = alive.lock();
                  if (!token || !*token)
                    return;
                  auto context = filemanager::adminOperationContext(m_tabs.findTab(tabId));
                  if (!context
                      || !context->active
                      || context->origin.sessionGeneration != generation
                      || context->origin.navigation != navigation
                      || context->origin.directory != directory)
                    return;
                  if (!ok || !record.exists || !record.isDir || !record.writable) {
                    setStatus(reason.empty() ? "The folder is no longer writable." : reason);
                    return;
                  }
                  context->canMutate = true;
                  if (!m_operations.removePermanently(std::move(targets), context))
                    setStatus("Wait for the current Administrator operation to finish");
                }
            ))
          setStatus("Could not verify access for the Administrator operation");
      },
      nullptr, filemanager::DialogStyle::Warning
  );
}

void FileManager::createNewItem(int id) {
  auto& tab = activeTab();
  auto& session = tab.session;
  const auto caps = tab.capabilities();
  const bool userTemplate = filemanager::menu_id::isUserTemplate(id);
  if ((id >= kCreateDocument && id <= kCreatePresentation) || userTemplate) {
    if (!caps.canCreate || (userTemplate && tab.administratorBrowsing)) {
      setStatus("This action is unavailable in the current mode");
      return;
    }
    if (session.browsingTrash()
        || session.browsingArchive()
        || session.browsingRecent()
        || session.browsingNetwork()
        || !currentDirectoryWritable()) {
      setStatus("This directory does not support file creation");
      return;
    }
    const auto entry = m_menus.documentTemplate(id);
    if (!entry) {
      setStatus("This template is no longer available");
      return;
    }
    if (tab.administratorBrowsing) {
      if (!m_operations.createFileFromTemplate(
              entry->source.string(), (session.path() / entry->defaultName).string(),
              filemanager::adminOperationContext(&tab)
          ))
        setStatus("Wait for the current Administrator operation to finish");
      return;
    }
    std::error_code destinationError;
    auto destination = filemanager::creationDestination(session.path(), entry->defaultName, false, destinationError);
    if (!destination) {
      setStatus(destinationError ? destinationError.message() : "Could not choose a filename");
      return;
    }
    if (const auto opId = m_operations.createFileFromTemplate(entry->source.string(), destination->string());
        opId != 0) {
      m_createRequests[opId] = CreateRequest{tab.id, session.navigationGeneration(), *destination};
    }
    return;
  }
  if (tab.administratorBrowsing) {
    if (!caps.canCreateBasic) {
      setStatus(
          session.loading() ? "Wait for the folder listing to finish" : "This directory does not support file creation"
      );
      return;
    }
    const auto directory = session.path();
    const auto opId = id == kCreateFolder
        ? m_operations.createFolder((directory / "New Folder").string(), filemanager::adminOperationContext(&tab))
        : m_operations.createFile(
              (directory / (id == kCreateTextFile ? "New File.txt" : "New File")).string(),
              filemanager::adminOperationContext(&tab)
          );
    if (!opId)
      setStatus("Wait for the current Administrator operation to finish");
    return;
  }
  if (!caps.canCreate) {
    setStatus(tab.mutationUnavailableMessage());
    return;
  }
  if (session.browsingTrash() || !currentDirectoryWritable()) {
    setStatus("This directory does not support file creation");
    return;
  }
  const std::string defaultName = id == kCreateFolder ? "New Folder" : "New File";
  std::error_code error;
  auto destination = filemanager::creationDestination(session.path(), defaultName, id == kCreateTextFile, error);
  if (!destination) {
    setStatus(error ? error.message() : "Could not choose a filename");
    return;
  }
  const auto opId = id == kCreateFolder ? m_operations.createFolder(destination->string())
                                        : m_operations.createFile(destination->string());
  if (opId != 0)
    m_createRequests[opId] = CreateRequest{tab.id, session.navigationGeneration(), *destination};
}

filemanager::SettingsWindow& FileManager::settingsWindow() {
  if (!m_settingsWindow) {
    m_settingsWindow = std::make_unique<filemanager::SettingsWindow>(
        m_wayland, m_renderContext, m_configService, m_settings, m_runtimeState,
        filemanager::SettingsWindow::Callbacks{
            .onPreferencesChanged = [this](const toml::table& previous) { applyFilesPreferences(previous); },
            .onSearchSettingsChanged =
                [this](const filemanager::SearchSettings& previous) { refreshSearchSettings(previous); },
            .onManageCustomSearches = [this] { m_customSearches.manageCustomSearches(); },
            .onEditCustomSearch = [this](
                                      std::optional<filemanager::CustomSearch> profile
                                  ) { m_customSearches.editCustomSearch(std::move(profile)); },
            .onManageCache =
                [this](auto cache, bool clear, auto reply) { manageCache(cache, clear, std::move(reply)); },
            .onDependenciesRefreshed =
                [this](const auto&) {
                  m_searchBarController.refreshContentBackends();
                  for (const auto& tab : m_tabs.tabs())
                    configureSearchBackend(tab->session);
                  m_searchBarController.syncUi();
                  syncSelectionDependencyHint();
                },
            .onExportTheme =
                [this](const auto& path, std::string& error) { return m_appearance.exportTheme(path, error); },
            .onPickColor = [this](
                               std::string title, Color color, std::function<void(Color)> apply
                           ) { showPreferenceColorPicker(std::move(title), color, std::move(apply)); },
            .onClearRecentHistory =
                [this] {
                  if (!m_recentActivity.update([](auto& store) { return store.clearHistory(); }))
                    return false;
                  m_places.markDirty();
                  if (activeSession().browsingRecent())
                    enumerate(activeSession().path());
                  return true;
                },
            .onClearSearchHistory =
                [this] { return m_searchHistory.update([](auto& store) { return store.clear(); }); },
            .editCustomTool = [this](
                                  auto* parent, auto tool, auto save
                              ) { m_integrationDialogs.editCustomTool(parent, tool, std::move(save)); },
            .manageAssociations =
                [this](auto* parent, auto save) { m_integrationDialogs.manageAssociations(parent, std::move(save)); },
            .editCustomAction = [this](
                                    auto* parent, auto id, auto save
                                ) { m_customActionDialog.edit(parent, std::move(id), std::move(save)); },
            .removeCustomAction = [this](
                                      auto* parent, auto id, auto save
                                  ) { m_customActionDialog.remove(parent, std::move(id), std::move(save)); },
            .editContextMenu =
                [this](auto* parent, auto menu, auto save) { m_contextMenuDialog.edit(parent, menu, std::move(save)); },
            .openDirectory =
                [this](const auto& directory) {
                  if (openFolderInNewTab(directory, true) == filemanager::kInvalidTabId)
                    return false;
                  if (m_surface)
                    m_wayland.activateSurface(m_surface->wlSurface());
                  return true;
                },
            .openTemplatesDirectory = [this] -> std::string {
              std::error_code error;
              const auto directory = filemanager::document_templates::ensureUserDirectory(error);
              if (error)
                return "Could not open the Templates folder: " + error.message();
              if (directory.empty())
                return "The XDG Templates folder is disabled.";
              if (openFolderInNewTab(directory, true) == filemanager::kInvalidTabId)
                return "Could not open the Templates folder.";
              if (m_surface)
                m_wayland.activateSurface(m_surface->wlSurface());
              return {};
            },
        }
    );
  }
  return *m_settingsWindow;
}

void FileManager::openPreferences() {
  if (!settingsWindow().open(m_surface.get()))
    setStatus("Could not open Settings window");
}

void FileManager::openOptionalDependencies() {
  auto& window = settingsWindow();
  if (window.open(m_surface.get()))
    window.showOptionalDependencies();
  else
    setStatus("Could not open Settings window");
}

void FileManager::openProperties(const std::filesystem::path& path) {
  if (activeSession().browsingArchive()) {
    showArchiveMemberProperties(path);
    return;
  }
  if (!activeTab().capabilities().canOpenProperties) {
    setStatus("Properties is unavailable in Administrator Mode");
    return;
  }
  if (!m_propertiesWindow)
    m_propertiesWindow = std::make_unique<PropertiesWindow>(
        m_wayland, m_renderContext, m_settings, m_runtimeState, m_operations, m_pickerThumbnails,
        [this](std::string text) { writeDesktopClipboard(std::move(text), "text/plain;charset=utf-8"); }
    );
  PropertiesWindow::AdministratorTab administrator;
  if (activeTab().administratorBrowsing)
    administrator = [this, id = activeTab().id] { return m_tabs.findTab(id); };
  const auto selected = activeTab().selectedPathsOrdered();
  std::vector<std::filesystem::path> selection;
  selection.reserve(selected.size());
  for (const auto& item : selected)
    selection.emplace_back(item);
  const bool opened = selection.size() > 1
      ? m_propertiesWindow->openSelection(selection, m_surface.get(), std::move(administrator))
      : m_propertiesWindow->open(path, m_surface.get(), std::move(administrator));
  if (!opened)
    setStatus("Could not open Properties window");
}

void FileManager::applyFilesPreferences(const toml::table& previous) {
  m_integrationDialogs.onPreferencesChanged();
  const auto& current = m_settings.preferences();
  const auto changed = [&](std::string_view key) { return previous["files"][key] != current["files"][key]; };
  if (changed("log_level")) {
    setDiskLogLevel(m_settings.diskLogLevel());
    Logger("files").info("Disk logging level set to {}", logLevelName(m_settings.diskLogLevel()));
  }
  if (changed("fzf_search") || changed("search_default_mode")) {
    for (const auto& tab : m_tabs.tabs()) {
      if (tab->session.searchOpen())
        configureSearchBackend(tab->session);
    }
    syncSearchUi();
  }
  if (changed("search_default_scope") || changed("search_default_custom_scope")) {
    const auto& searchSettings = m_settings.searchSettings();
    const auto [selection, profile] = defaultSearchSelection();
    for (const auto& tab : m_tabs.tabs()) {
      if (tab->session.searchOpen() && !tab->session.search().active()) {
        tab->session.configureSearchScope(
            selection, profile, searchSettings.exclusions, searchSettings.standardOptions,
            m_settings.globalSearchPolicy()
        );
      }
    }
    syncSearchUi();
  }
  if (changed("search_global_include_system")
      || changed("search_global_include_internal")
      || changed("search_global_include_removable")
      || changed("search_global_include_network")) {
    const auto& searchSettings = m_settings.searchSettings();
    const auto policy = m_settings.globalSearchPolicy();
    for (const auto& tab : m_tabs.tabs()) {
      if (!tab->session.searchOpen())
        continue;
      auto selection = tab->session.searchSelection();
      if (changed("search_global_include_system") && !selection.includeSystemExplicit)
        selection.includeSystem = policy.includeSystem;
      std::optional<filemanager::CustomSearch> profile;
      if (selection.scope == filemanager::SearchScope::Custom) {
        const auto found =
            std::ranges::find(searchSettings.profiles, selection.profile, &filemanager::CustomSearch::name);
        if (found != searchSettings.profiles.end())
          profile = *found;
      }
      tab->session.configureSearchScope(
          std::move(selection), std::move(profile), searchSettings.exclusions, searchSettings.standardOptions, policy
      );
    }
    syncSearchUi();
  }
  if (changed("search_thumbnail_policy")) {
    m_searchThumbnails.clear();
    if (m_grid)
      m_grid->notifyDataChanged();
    if (m_surface)
      m_surface->requestLayout();
  }
  if (changed("search_history_enabled"))
    syncSearchUi();
  if (changed("search_history_retention"))
    m_searchHistory.setRetention(m_settings.searchHistoryRetention());
  if (changed("readline_shortcuts"))
    Input::setReadlineShortcutsEnabled(m_settings.readlineShortcuts());
  if (previous["theme"] != current["theme"]
      || changed("font_family")
      || changed("icon_theme")
      || changed("animations_enabled")
      || changed("animation_speed")
      || changed("haze_enabled")
      || changed("branding_mode")) {
    m_appearance.applyThemeAndAppearance();
    m_places.markDirty();
    m_tabBar.updateTheme();
    updateAdminHeaderUi();
    m_modalDialog.updateTheme();
    if (m_settingsWindow)
      m_settingsWindow->updateTheme();
    if (m_grid)
      m_grid->notifyDataChanged();
    if (m_root)
      m_root->setFill(colorSpecFromRole(
          ColorRole::SurfaceContainerLow,
          detachedPanelBackgroundOpacityForTransparencyMode(m_settings.transparencyMode())
      ));
    if (m_surface)
      m_surface->requestLayout();
  }
  if (changed("address_bar_mode") && !m_editingLocation && m_locationInput)
    setLocationEditMode(false, true);
  if (changed("address_bar_style") && m_addressBar) {
    m_addressBarMenu.close();
    m_addressBar->setStyle(m_settings.addressBarStyle());
  }
  if (changed("recent_retention"))
    m_recentActivity.setRetention(m_settings.recentRetention());
  if (activeSession().browsingRecent() && (changed("recent_activity_enabled") || changed("recent_retention")))
    enumerate(activeSession().path());
  if (changed("show_places_personal")
      || changed("show_places_devices")
      || changed("show_places_network")
      || changed("show_places_capacity")
      || changed("recent_activity_enabled")
      || changed("show_recent_sidebar")
      || changed("show_frequent_locations")
      || changed("frequent_locations_count")
      || changed("recent_retention")) {
    m_places.markDirty(true);
    if (m_surface)
      m_surface->requestLayout();
  }
  if (changed("admin_mode_enabled") && !m_settings.adminModeEnabled()) {
    m_menus.closeAll();
    for (const auto& tab : m_tabs.tabs()) {
      if (tab->administratorBrowsing || tab->hasActiveAdminSession()) {
        finishAdministratorMode(tab->id, "Administrator Mode is disabled in Settings.", /*modeDisabled=*/true);
      } else if (tab->adminSession.cancelAuthentication()) {
        constexpr auto message = "Administrator Mode is disabled in Settings.";
        if (tab->active)
          setStatus(message);
        else
          tab->lastStatusMessage = message;
      }
    }
  }
  if (changed("admin_inactivity_timeout_seconds")) {
    const int timeoutSeconds = m_settings.adminInactivityTimeoutSeconds();
    for (const auto& tab : m_tabs.tabs()) {
      if (!tab->adminSession.hasCustomTimeoutForTesting())
        tab->adminSession.setInactivityTimeoutMs(static_cast<std::uint32_t>(timeoutSeconds) * 1000U);
    }
  }
  if (m_settingsWindow)
    m_settingsWindow->onPreferencesReloaded();
  if (changed("show_menu_bar")) {
    m_menus.loadInitialPreference();
    m_menus.syncResponsiveMenuBar(m_lastHeaderWidth);
  }
  if (changed("window_decorations"))
    syncWindowDecorations(true);
  if (m_propertiesWindow && (changed("metadata_scope") || changed("metadata_cache")))
    m_propertiesWindow->refreshExtendedMetadata();
  if (m_propertiesWindow && (changed("thumbnail_policy") || changed("thumbnail_max_file_mib")))
    m_propertiesWindow->requestThumbnailUpdate();
  if (changed("metadata_scope") || changed("metadata_cache") || changed("metadata_prefetch")) {
    m_columnMetadata.reset();
    for (const auto& tab : m_tabs.tabs())
      tab->session.clearColumnMetadata();
    if (m_grid)
      m_grid->notifyDataChanged();
    if (m_surface)
      m_surface->requestLayout();
  }
  if (changed("metadata_cache_mib"))
    m_columnMetadata.applyCacheBudget();
  if (changed("thumbnail_max_file_mib") || changed("thumbnail_cache_mib"))
    applyThumbnailLimits();
  if (changed("preview_mode") || changed("thumbnail_policy") || changed("thumbnail_max_file_mib")) {
    const auto mode = m_settings.previewMode();
    if (mode != filemanager::PreviewMode::Hidden)
      m_lastVisiblePreviewMode = mode;
    if (changed("thumbnail_policy") || changed("thumbnail_max_file_mib")) {
      m_searchThumbnails.clear();
      if (m_grid)
        m_grid->notifyDataChanged();
    }
    if (m_surface)
      m_surface->requestLayout();
    if (m_quickLookOpen)
      m_modalDialog.requestLayout();
  }
  if (changed("open_tabs_in_background"))
    m_openTabsInBackground = m_settings.openTabsInBackground();
  if (changed("always_show_tab_bar")) {
    m_alwaysShowTabBar = m_settings.alwaysShowTabBar();
    m_tabBar.markDirty();
    if (m_surface)
      m_surface->requestLayout();
  }
  if (changed("saved_places") || changed("place_order") || changed("hidden_mounts"))
    m_places.reloadPreferences();
  if (changed("size_format")
      || changed("show_folder_item_count")
      || changed("date_format")
      || changed("date_custom_format")) {
    if (changed("show_folder_item_count") && !m_settings.showFolderItemCount()) {
      for (const auto& tab : m_tabs.tabs())
        tab->session.clearFolderCounts();
    }
    if (changed("date_format"))
      syncRelativeTimeRefreshTimer();
    if (m_grid)
      m_grid->notifyDataChanged();
    updateStatusBar();
    if (changed("size_format"))
      m_places.markDirty(true);
    if (m_propertiesWindow && m_propertiesWindow->isOpen())
      m_propertiesWindow->refreshDisplayFormatting();
    if (m_surface)
      m_surface->requestLayout();
  }
  if (changed("wastebin_auto_cleanup_enabled") || changed("wastebin_auto_cleanup_days"))
    m_wastebinMaintenance.sync(m_settings.wastebinAutoCleanupEnabled(), true);
  if (changed("verify_transfer_checksums") || changed("transfer_checksum_algorithm"))
    m_operations.setTransferVerification(
        m_settings.verifyTransferChecksums() ? std::optional(m_settings.transferChecksumAlgorithm()) : std::nullopt
    );
  if (changed("undo_redo_enabled"))
    m_operations.setUndoRedoEnabled(m_settings.undoRedoEnabled());
  if (changed("undo_history_limit"))
    m_operations.setUndoHistoryLimit(static_cast<std::size_t>(m_settings.undoHistoryLimit()));
  applyFileViewPreferences(previous);
}

void FileManager::syncRelativeTimeRefreshTimer() {
  if (!nythera::files::dateTimeFormatNeedsPeriodicRefresh(m_settings.dateFormat())) {
    m_relativeTimeRefreshTimer.stop();
    return;
  }
  if (m_relativeTimeRefreshTimer.active())
    return;
  m_relativeTimeRefreshTimer.startRepeating(std::chrono::seconds(30), [this] {
    if (!m_windowOpen || m_quitting)
      return;
    if (m_grid && !activeListHeader().gridMode())
      m_grid->notifyDataChanged();
    if (m_propertiesWindow && m_propertiesWindow->isOpen())
      m_propertiesWindow->refreshDisplayFormatting();
    if (m_surface)
      m_surface->requestLayout();
  });
}

filemanager::TabViewState FileManager::directoryViewForPath(const std::filesystem::path& path) const {
  if (path.empty()
      || filemanager::isTrashTabPath(path)
      || filemanager::isRecentTabPath(path)
      || filemanager::isNetworkTabPath(path))
    return m_settings.loadDirectoryView();
  std::error_code error;
  const auto absolute = std::filesystem::absolute(path, error);
  const auto directory = error ? path : absolute;
  return filemanager::FileManagerSettings::resolveDirectoryView(
      m_settings.preferences(), directory,
      m_settings.autoSaveFolderView() ? m_runtimeState.loadFolderView(directory) : toml::table{}
  );
}

bool FileManager::hasSavedDirectoryViewMode(const std::filesystem::path& path) const {
  if (path.empty()
      || filemanager::isTrashTabPath(path)
      || filemanager::isRecentTabPath(path)
      || filemanager::isNetworkTabPath(path))
    return false;
  std::error_code error;
  const auto absolute = std::filesystem::absolute(path, error);
  const auto directory = error ? path : absolute;
  return filemanager::FileManagerSettings::hasSavedDirectoryViewMode(
      m_settings.preferences(), directory,
      m_settings.autoSaveFolderView() ? m_runtimeState.loadFolderView(directory) : toml::table{}
  );
}

void FileManager::applyFileViewPreferences(const toml::table& previous, bool resetActiveFolder) {
  using filemanager::FileManagerSettings;
  const auto& current = m_settings.preferences();
  const auto changed = [&](std::string_view key) { return previous["files"][key] != current["files"][key]; };

  bool directoryChanged = changed("view_mode")
      || changed("grid_view")
      || changed("view_scale")
      || changed("folder_views")
      || changed("auto_save_folder_view");
  filemanager::visitDirectoryViewFields([&](auto key, auto) { directoryChanged |= changed(key); });
  bool searchChanged = changed("search_view_scale");
  filemanager::visitSearchViewFields([&](auto key, auto) {
    searchChanged |= changed(filemanager::FileManagerSettings::searchViewKey(key).back());
  });
  const bool searchColumns = changed("search_column_widths") || changed("search_column_layout");
  const bool searchGrid = changed("search_grid_view");
  const bool searchScale =
      changed("search_view_scale") || changed("search_list_view_scale") || changed("search_grid_view_scale");
  const bool searchSortField = changed("search_sort_field");
  const bool searchSortOrder = changed("search_sort_descending");
  const bool searchFoldersFirst = changed("search_folders_first");
  const bool searchHiddenLast = changed("search_hidden_last");
  const bool searchPadding = changed("search_list_side_padding");
  if (!(resetActiveFolder || directoryChanged || searchChanged))
    return;

  const auto search = loadSearchViewState(m_settings);
  bool updateActiveView = false;
  bool activeVisibilityChanged = false;
  bool activeSortingChanged = false;
  const auto resetPath = resetActiveFolder ? activeTab().viewDirectory() : std::filesystem::path{};
  for (const auto& tab : m_tabs.tabs()) {
    auto& searchState = tab->searchViewState;
    const bool searching = tab->session.search().active();
    const bool active = tab.get() == &activeTab();
    const auto searchBefore = searchState;
    if (searchChanged) {
      if (searchGrid)
        searchState.gridMode = search.gridMode;
      if (searchScale) {
        searchState.viewScale = search.viewScale;
        searchState.gridScale = search.gridScale;
      }
      if (searchSortField)
        searchState.sortField = search.sortField;
      if (searchSortOrder)
        searchState.sortOrder = search.sortOrder;
      if (searchFoldersFirst)
        searchState.foldersFirst = search.foldersFirst;
      if (searchHiddenLast)
        searchState.hiddenLast = search.hiddenLast;
      if (searchColumns) {
        searchState.columns = search.columns;
        searchState.widths = search.widths;
      }
      if (searchPadding)
        searchState.sidePadding = search.sidePadding;
    }
    if (searching && (searchFoldersFirst || searchHiddenLast))
      tab->applySearchViewOptions();
    const auto before = tab->viewState;
    auto& state = tab->viewState;
    if (!resetPath.empty() && tab->viewDirectory() == resetPath) {
      state = directoryViewForPath(tab->viewDirectory());
    } else if (directoryChanged) {
      const auto path = tab->viewDirectory();
      const auto remembered = m_runtimeState.loadFolderView(path);
      const auto oldDefaults = FileManagerSettings::resolveDirectoryView(
          previous, path, previous["files"]["auto_save_folder_view"].value_or(true) ? remembered : toml::table{}
      );
      const auto newDefaults = FileManagerSettings::resolveDirectoryView(
          current, path, m_settings.autoSaveFolderView() ? remembered : toml::table{}
      );
      const auto oldExplicit = FileManagerSettings::resolveDirectoryView(previous, path);
      const auto newExplicit = FileManagerSettings::resolveDirectoryView(current, path);
      if (oldDefaults.mode() != newDefaults.mode() || oldExplicit.mode() != newExplicit.mode())
        state.setMode(newDefaults.mode());
      filemanager::visitDirectoryViewFields([&](auto, auto member) {
        // Update per-field defaults, even when other fields have temporary edits.
        if (!filemanager::sameViewField(oldDefaults.*member, newDefaults.*member)
            || !filemanager::sameViewField(oldExplicit.*member, newExplicit.*member))
          state.*member = newDefaults.*member;
      });
    }

    const bool visibilityChanged = !searching && before.showHidden != state.showHidden;
    const bool sortingChanged = !searching
        && (before.sortField != state.sortField
            || before.sortOrder != state.sortOrder
            || before.foldersFirst != state.foldersFirst
            || before.hiddenLast != state.hiddenLast);
    if (!searching && state.mode() != filemanager::BrowseViewMode::List && before.mode() != state.mode())
      tab->session.clearFolderCounts();
    if (!searching)
      tab->applyBrowsingViewOptions();
    if (!active && (visibilityChanged || sortingChanged))
      tab->needsRefresh = true;

    const bool searchSortChanged = searchSortField || searchSortOrder || searchFoldersFirst || searchHiddenLast;
    if (active) {
      updateActiveView = searching ? searchBefore != searchState : before != state;
      activeVisibilityChanged = visibilityChanged;
      activeSortingChanged = sortingChanged || (searching && searchSortChanged);
    } else {
      if (searching && searchSortChanged)
        tab->session.sortEntries();
      if (auto* slot = findPaneSlot(tab->id)) {
        const auto slotIdx = static_cast<std::size_t>(slot - m_paneSlots.data());
        if (searching ? (searchBefore != searchState) : (before != state))
          applyPaneViewState(slotIdx);
        if (visibilityChanged) {
          tab->needsRefresh = false;
          tab->session.refreshPreservingSelection(false);
        } else if (sortingChanged || (searching && searchSortChanged)) {
          tab->needsRefresh = false;
          tab->session.sortEntries(true);
          if (slot->grid != nullptr)
            slot->grid->notifyDataChanged();
        }
      }
    }
  }
  if (searchColumns && activeSession().search().active()) {
    for (const auto& slot : m_paneSlots) {
      if (slot.listHeader != nullptr)
        slot.listHeader->reloadColumnPreferences();
    }
  }
  if (updateActiveView)
    applyActiveView();
  if (activeVisibilityChanged) {
    activeSession().refreshPreservingSelection();
  } else if (activeSortingChanged) {
    activeSession().sortEntries(true);
    if (m_grid) {
      m_grid->notifyDataChanged();
      restoreSelection(false);
    }
  }
  if (updateActiveView || activeVisibilityChanged || activeSortingChanged)
    updateNavigationControls();
}

void FileManager::cancelAllListHeaderGestures() {
  m_listHeader.cancelGesture();
  for (const auto& slot : m_paneSlots) {
    if (slot.listHeader != nullptr)
      slot.listHeader->cancelGesture();
  }
}

void FileManager::persistFileViewState() { persistFileViewStateForTab(activeTab(), activeListHeader()); }

void FileManager::persistFileViewStateForTab(
    filemanager::BrowserTab& tab, filemanager::FileListHeaderController& header
) {
  auto& state = tab.displayedViewState();
  const auto previous = state;
  state.setMode(header.mode());
  state.showHidden = tab.session.showHidden();
  state.foldersFirst = tab.session.foldersFirst();
  state.hiddenLast = tab.session.hiddenLast();
  state.sortField = header.sortField();
  state.sortOrder = header.sortOrder();
  if (tab.session.search().active()) {
    (state.gridMode ? state.gridScale : state.viewScale) = header.viewScale();
    state.columns = header.columnLayout();
    state.widths = header.preferredColumns();
    if (!m_settings.saveSearchView(state, previous))
      setStatus("Unable to save search view preferences");
    return;
  }

  (state.gridMode ? state.gridScale : state.viewScale) = header.viewScale();
  state.columns = header.columnLayout();
  state.widths = header.preferredColumns();
  if (previous == state || !m_settings.autoSaveFolderView() || tab.viewDirectory().empty())
    return;
  const auto path = tab.viewDirectory();
  if (!m_runtimeState.saveFolderView(path, filemanager::FileManagerSettings::directoryViewPatch(state, previous))) {
    setStatus("Unable to remember folder view");
    return;
  }
  const auto resolved = directoryViewForPath(path);
  for (const auto& other : m_tabs.tabs()) {
    if (other.get() == &tab || other->viewDirectory() != path)
      continue;
    const auto before = other->viewState;
    if (state.mode() != previous.mode())
      other->viewState.setMode(resolved.mode());
    filemanager::visitDirectoryViewFields([&](auto, auto member) {
      if (!filemanager::sameViewField(state.*member, previous.*member))
        other->viewState.*member = resolved.*member;
    });
    if (!other->session.search().active())
      other->applyBrowsingViewOptions();
    const bool visibilityChanged = before.showHidden != other->viewState.showHidden;
    const bool sortingChanged = before.sortField != other->viewState.sortField
        || before.sortOrder != other->viewState.sortOrder
        || before.foldersFirst != other->viewState.foldersFirst
        || before.hiddenLast != other->viewState.hiddenLast;
    other->needsRefresh |= visibilityChanged || sortingChanged;
    if (auto* slot = findPaneSlot(other->id)) {
      const auto slotIdx = static_cast<std::size_t>(slot - m_paneSlots.data());
      if (before != other->viewState)
        applyPaneViewState(slotIdx);
      if (visibilityChanged && !other->session.search().active()) {
        other->needsRefresh = false;
        other->session.refreshPreservingSelection(false);
      } else if (sortingChanged && !other->session.search().active()) {
        other->needsRefresh = false;
        other->session.sortEntries(true);
        if (slot->grid != nullptr)
          slot->grid->notifyDataChanged();
      }
    }
  }
}

void FileManager::saveCurrentFolderView(bool reset) {
  using filemanager::FileManagerSettings;
  auto& tab = activeTab();
  const auto path = tab.viewDirectory();
  if (path.empty() || tab.session.search().active())
    return;
  const auto preferences = m_settings.preferences();
  const auto id = FileManagerSettings::folderViewId(preferences, path);
  if (id.empty())
    return;
  const auto defaults = m_settings.loadDirectoryView(id);
  const bool ok = reset ? m_settings.resetFolderView(id) : m_settings.saveDirectoryView(id, tab.viewState, defaults);
  if (!ok) {
    setStatus(m_settings.lastSaveError());
    return;
  }
  if (reset && !m_runtimeState.resetFolderView(path)) {
    setStatus("Unable to reset remembered folder view");
    return;
  }
  applyFileViewPreferences(preferences, reset);
  if (m_settingsWindow)
    m_settingsWindow->onPreferencesReloaded();
  setStatus(reset ? "Folder view reset" : "Folder view saved");
}

void FileManager::launchNewWindow(const std::filesystem::path& path) {
  std::error_code pathError;
  const auto executable = std::filesystem::read_symlink("/proc/self/exe", pathError);
  if (pathError) {
    setStatus("Could not locate the Files executable");
    return;
  }
  const std::string executableText = executable.string();
  const std::string pathText = path.string();
  gchar* argv[] = {
      const_cast<gchar*>(executableText.c_str()), const_cast<gchar*>("--new-window"),
      const_cast<gchar*>(pathText.c_str()), nullptr
  };
  GError* error = nullptr;
  if (!g_spawn_async(nullptr, argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, &error)) {
    setStatus(error ? error->message : "Could not open a new window");
    g_clear_error(&error);
  }
}

void FileManager::activateSelected() {
  if (m_grid == nullptr)
    return;
  const auto& entries = activeSession().entries();
  const auto selected = m_grid->selectedIndex();
  if (!selected || *selected >= entries.size())
    return;
  activatePath(entries[*selected].absPath);
}

void FileManager::goToLinkTarget(const std::filesystem::path& link) {
  auto& tab = activeTab();
  if (tab.session.browsingTrash())
    return;
  const auto& entries = tab.session.entries();
  const auto entry = std::ranges::find(entries, link, &FileEntry::absPath);
  if (entry == entries.end() || !entry->isSymlink)
    return;
  const auto target = filemanager::resolveLinkTarget(link);
  if (!target) {
    setStatus("The link target is unavailable");
    return;
  }
  if (target->directory) {
    navigate(target->path);
    return;
  }

  // Navigation clears the prior selection before its asynchronous listing.
  navigate(target->path.parent_path(), true, target->path.filename().native());
  tab.selectSingle(target->path);
  tab.selectionPathToReveal = target->path;
}

void FileManager::activatePath(const std::filesystem::path& path) {
  auto& tab = activeTab();
  const auto& session = tab.session;
  const auto found = std::ranges::find(session.entries(), path, &FileEntry::absPath);
  if (found == session.entries().end())
    return;
  const auto& entry = *found;
  if (session.browsingSmbServer()) {
    openNetworkDestination({
        .protocol = net::discovery::FilesystemProtocol::Smb,
        .label = entry.name,
        .uri = entry.absPath.native(),
        .mountedPath = {},
    });
    return;
  }
  if (session.browsingArchive()) {
    if (entry.isDir)
      navigateLocation({session.path(), entry.absPath.native()});
    else
      openArchiveMember(entry.absPath, false);
    return;
  }
  const bool nativeArchive = filemanager::canBrowseArchive(tab, entry);
  if (m_launcher.openArchiveExternally(tab, entry, nativeArchive))
    return;
  if (nativeArchive) {
    tab.session.navigateLocation({entry.absPath, std::string{}}, true, {}, [this, id = tab.id, entry] {
      return activeTab().id == id && m_launcher.openArchiveExternally(activeTab(), entry, false, true);
    });
    return;
  }
  if (entry.isDir) {
    navigate(entry.absPath);
    return;
  }
  if (tab.administratorBrowsing && !filemanager::userCanReadPath(path)) {
    m_launcher.openProtectedFileWithDefault(tab.id, path);
    return;
  }
  if (session.browsingTrash() && !session.trashUris().contains(entry.absPath.string())) {
    setStatus("This Wastebin item is no longer available; refresh the view");
    return;
  }
  g_autoptr(GFile) file = session.browsingTrash()
      ? g_file_new_for_uri(session.trashUris().at(entry.absPath.string()).c_str())
      : g_file_new_for_path(entry.absPath.c_str());
  std::function<void()> onSuccess;
  if (m_settings.recentActivityEnabled()
      && !session.browsingTrash()
      && !tab.hasActiveAdminSession()
      && !tab.administratorBrowsing)
    onSuccess = [this, path] { recordFileOpen(path); };
  m_launcher.launchFileUri(tab.id, file, {}, std::move(onSuccess));
}

void FileManager::setStatus(std::string text) {
  m_statusMessage = std::move(text);
  m_statusMessageUntil = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  updateStatusBar();
  m_statusMessageTimer.stop();
  if (!m_statusMessage.empty())
    m_statusMessageTimer.start(std::chrono::seconds(5), [this] {
      m_statusMessage.clear();
      updateStatusBar();
      if (m_surface)
        m_surface->requestRedraw();
    });
}

void FileManager::togglePatternSelection() {
  auto& tab = activeTab();
  if (tab.patternSelection.isOpen()) {
    closePatternSelection();
    return;
  }
  if (!tab.canSelectByPattern() || !m_grid || m_renamePath || hasActiveGesture())
    return;
  if (m_editingLocation)
    setLocationEditMode(false);
  tab.patternSelection.open(tab.session.path(), tab.selectedPaths(), tab.session.search().active());
  refreshPatternSelection();
  if (auto* input = m_patternBar.inputArea())
    m_dispatcher.setFocus(input);
}

void FileManager::closePatternSelection() {
  auto& pattern = activeTab().patternSelection;
  pattern.close();
  if (m_patternDropdown)
    m_patternDropdown->closeSelectDropdown();
  if (m_grid && m_patternBar.ownsFocus(m_dispatcher.focusedArea()))
    m_dispatcher.setFocus(m_grid->focusArea());
  m_patternBar.sync(pattern);
}

void FileManager::editPatternSelection(filemanager::PatternSelection::Options options) {
  auto& pattern = activeTab().patternSelection;
  if (!pattern.isOpen())
    return;
  pattern.setOptions(std::move(options));
  refreshPatternSelection();
}

void FileManager::refreshPatternSelection() {
  auto& tab = activeTab();
  m_patternBar.sync(tab.patternSelection);
  if (!tab.patternSelection.canApply())
    return;
  tab.applyPatternSelection();
  restoreSelection();
  if (m_grid)
    m_grid->notifyDataChanged();
  updateSelectionSummary();
  if (m_surface)
    m_surface->requestLayout();
}

void FileManager::updateSelectionSummary() {
  updateStatusBar();
  if (m_surface && m_previewPane && m_previewPane->visible())
    m_surface->requestLayout();
  if (m_quickLookOpen)
    m_modalDialog.requestLayout();
}

std::string FileManager::formatCount(std::size_t count) {
  static const auto locale = [] {
    try {
      return std::locale("");
    } catch (const std::runtime_error&) {
      return std::locale::classic();
    }
  }();
  return std::format(locale, "{:L}", count);
}

void FileManager::updateStatusBar() {
  if (!m_statusLabel)
    return;
  auto& tab = activeTab();
  const auto& session = tab.session;
  const bool browsingNetwork = session.browsingNetwork();
  const auto& network = m_networkDiscovery.snapshot();
  if (m_networkCoverageLabel) {
    std::string_view notice;
    if (browsingNetwork && m_networkDiscovery.hasSnapshot()) {
      if (!network.nmapAvailable && !network.avahiAvailable)
        notice = "Reduced scan coverage · Nmap and Avahi missing";
      else if (!network.nmapAvailable)
        notice = "Reduced scan coverage · Nmap missing";
      else if (!network.avahiAvailable)
        notice = "Reduced scan coverage · Avahi missing";
    }
    m_networkCoverageLabel->setText(notice);
    m_networkCoverageLabel->setVisible(!notice.empty());
    m_networkCoverageLabel->setParticipatesInLayout(!notice.empty());
  }
  if (tab.displayedViewState().columnMode && m_surface)
    m_surface->requestLayout();
  const bool virtualSelection = session.browsingArchive() || session.browsingTrash();
  if (virtualSelection || !tab.hasSelection())
    m_statusSelectionSize.reset();
  else
    m_statusSelectionSize.update(tab.id, tab.selectedPaths());
  syncSelectionDependencyHint();
  using Kind = FileOperationManager::Kind;
  std::vector<const FileOperationManager::Operation*> activeTransfers;
  for (const auto& op : m_operations.operations()) {
    if (op.finished)
      continue;
    if (op.kind == Kind::Copy
        || op.kind == Kind::Duplicate
        || op.kind == Kind::Move
        || op.kind == Kind::Compress
        || op.kind == Kind::Extract
        || op.kind == Kind::TrashToHome) {
      activeTransfers.push_back(&op);
    }
  }
  const bool showTransfer = !activeTransfers.empty() && m_transferStatusRow != nullptr;
  if (m_statusSummary) {
    m_statusSummary->setVisible(!showTransfer);
    m_statusSummary->setParticipatesInLayout(!showTransfer);
  }
  if (m_transferStatusRow) {
    m_transferStatusRow->setVisible(showTransfer);
    m_transferStatusRow->setParticipatesInLayout(showTransfer);
  }
  if (!showTransfer)
    m_transferStatusThrottle = {};
  if (showTransfer) {
    const auto formatBytes = [this](std::uint64_t bytes) {
      const auto formatted = compactSize(bytes, m_settings.sizeFormat());
      std::ostringstream out;
      out << std::fixed << std::setprecision(formatted.value == std::round(formatted.value) ? 0 : 1) << formatted.value;
      return out.str() + " " + formatted.unit;
    };
    const bool anyVerifying = std::ranges::any_of(activeTransfers, [](const auto* op) { return op->verifying; });
    const Kind firstKind = activeTransfers.front()->kind;
    const bool sameKind =
        std::ranges::all_of(activeTransfers, [firstKind](const auto* op) { return op->kind == firstKind; });
    std::string glyph = "copy";
    std::string opLabel = "Transferring";
    if (anyVerifying) {
      glyph = "shield-check";
      opLabel = "Verifying";
    } else if (!sameKind) {
      glyph = "copy";
      opLabel = std::to_string(activeTransfers.size()) + " transfers";
    } else {
      switch (firstKind) {
      case Kind::Copy:
        glyph = "copy";
        opLabel = "Copying";
        break;
      case Kind::Duplicate:
        glyph = "files";
        opLabel = "Duplicating";
        break;
      case Kind::Move:
        glyph = "arrows-move";
        opLabel = "Moving";
        break;
      case Kind::Compress:
      case Kind::Extract:
        glyph = "archive";
        opLabel = firstKind == Kind::Compress ? "Compressing" : "Extracting";
        break;
      case Kind::TrashToHome:
        glyph = "trash";
        opLabel = "Moving to Wastebin";
        break;
      default:
        break;
      }
      if (activeTransfers.size() > 1)
        opLabel += " (" + std::to_string(activeTransfers.size()) + ")";
    }

    std::uint64_t processedBytes = 0;
    std::uint64_t totalBytes = 0;
    std::uint64_t speed = 0;
    double fractionSum = 0.0;
    std::size_t pausedCount = 0;
    std::size_t queuedCount = 0;
    for (const auto* op : activeTransfers) {
      if (op->paused)
        ++pausedCount;
      if (op->status == "Queued")
        ++queuedCount;
      if (op->verifying) {
        processedBytes += op->verificationBytes;
        totalBytes += op->verificationTotal;
        fractionSum += op->verificationTotal > 0
            ? std::clamp(
                  static_cast<double>(op->verificationBytes) / static_cast<double>(op->verificationTotal), 0.0, 1.0
              )
            : 0.0;
      } else {
        processedBytes += op->processedBytes;
        totalBytes += op->totalBytes;
        speed += op->displaySpeedBytesPerSecond > 0 ? op->displaySpeedBytesPerSecond : op->speedBytesPerSecond;
        fractionSum += op->totalBytes > 0
            ? std::clamp(static_cast<double>(op->processedBytes) / static_cast<double>(op->totalBytes), 0.0, 1.0)
            : std::clamp(op->fraction, 0.0, 1.0);
      }
    }
    const auto now = std::chrono::steady_clock::now();
    const bool immediate = !m_transferStatusThrottle.active
        || m_transferStatusThrottle.count != activeTransfers.size()
        || m_transferStatusThrottle.anyVerifying != anyVerifying
        || m_transferStatusThrottle.pausedCount != pausedCount
        || m_transferStatusThrottle.queuedCount != queuedCount
        || m_transferStatusThrottle.opLabel != opLabel
        || now - m_transferStatusThrottle.lastUpdated >= filemanager::JobViewReporter::kDisplayUpdateInterval;
    if (!immediate)
      return;
    m_transferStatusThrottle = {
        .active = true,
        .count = activeTransfers.size(),
        .anyVerifying = anyVerifying,
        .pausedCount = pausedCount,
        .queuedCount = queuedCount,
        .opLabel = opLabel,
        .lastUpdated = now,
    };
    const bool allPaused = pausedCount == activeTransfers.size();
    const bool allQueued = queuedCount == activeTransfers.size();
    const double fraction = totalBytes > 0
        ? std::clamp(static_cast<double>(processedBytes) / static_cast<double>(totalBytes), 0.0, 1.0)
        : std::clamp(fractionSum / static_cast<double>(activeTransfers.size()), 0.0, 1.0);

    if (m_transferStatusIcon)
      m_transferStatusIcon->setGlyph(glyph);
    if (m_transferStatusOpLabel)
      m_transferStatusOpLabel->setText(opLabel);
    if (m_transferStatusProgress)
      m_transferStatusProgress->setProgress(static_cast<float>(fraction));
    if (m_transferStatusPercentLabel) {
      m_transferStatusPercentLabel->setText(std::to_string(static_cast<unsigned>(std::lround(fraction * 100.0))) + "%");
    }
    if (m_transferStatusBytesLabel) {
      std::string bytesText;
      if (totalBytes > 0)
        bytesText = formatBytes(processedBytes) + " / " + formatBytes(totalBytes);
      else if (processedBytes > 0)
        bytesText = formatBytes(processedBytes);
      m_transferStatusBytesLabel->setText(bytesText);
      const bool showBytes = !bytesText.empty();
      m_transferStatusBytesLabel->setVisible(showBytes);
      m_transferStatusBytesLabel->setParticipatesInLayout(showBytes);
    }
    if (m_transferStatusSpeedLabel) {
      std::string speedText;
      if (speed > 0)
        speedText = formatBytes(speed) + "/s";
      else if (allPaused)
        speedText = "Paused";
      else if (allQueued)
        speedText = "Queued";
      m_transferStatusSpeedLabel->setText(speedText);
      const bool showSpeed = !speedText.empty();
      m_transferStatusSpeedLabel->setVisible(showSpeed);
      m_transferStatusSpeedLabel->setParticipatesInLayout(showSpeed);
    }
    if (m_statusLabel->hasTooltip())
      m_statusLabel->clearTooltip();
    if (m_surface)
      m_surface->requestLayout();
    return;
  }

  std::string primary;
  std::string details;
  std::string freeSpace;
  const bool hasStatusMessage = !m_statusMessage.empty() && std::chrono::steady_clock::now() < m_statusMessageUntil;
  if (browsingNetwork) {
    const auto count = network.devices.size();
    primary = formatCount(count) + (count == 1 ? " device" : " devices");
    if (hasStatusMessage)
      details = m_statusMessage;
    else if (m_networkDiscovery.isScanning())
      details = "Scanning local network…";
  } else if (hasStatusMessage) {
    primary = m_statusMessage;
  } else if (session.administratorAccessDenied()) {
    primary = filemanager::DirectorySession::kAdministratorAccessDeniedMessage;
  } else if (tab.selectionCount() == 1) {
    const std::filesystem::path path(*tab.selectedPaths().begin());
    const auto entry = std::ranges::find(session.entries(), path, &FileEntry::absPath);
    const std::string name = entry == session.entries().end() ? path.filename().string() : entry->name;
    primary = filemanager::sanitizeFilenameForDisplay(name);
    if (const auto& info = tab.selectionInfo(); info && info->path == path) {
      details = info->type;
      if (!info->target.empty())
        details += "  |  Target: " + filemanager::sanitizeFilenameForDisplay(info->target);
    } else {
      const bool isDir = entry != session.entries().end() && entry->isDir;
      const std::string entryType = entry != session.entries().end() ? entry->type : std::string{};
      details = guessFileTypeDescription(path, isDir, entryType);
      if (tab.selectionInfoPendingPath() != path)
        querySelectionInfoAsync(path);
    }
    if (virtualSelection && entry != session.entries().end()) {
      details += "  |  ";
      if (entry->isDir)
        details += "Size unavailable";
      else
        details += filemanager::formatCompactByteSize(entry->size, m_settings.sizeFormat());
    }
    if (session.search().active())
      details += "  |  " + filemanager::sanitizeFilenameForDisplay(path.parent_path().string());
  } else if (tab.hasSelection()) {
    cancelSelectionInfoQuery();
    std::size_t folders = 0, files = 0;
    std::uint64_t bytes = 0;
    for (const auto& entry : session.entries()) {
      if (!tab.isPathSelected(entry.absPath.string()))
        continue;
      if (entry.isDir)
        ++folders;
      else {
        ++files;
        bytes += entry.size;
      }
    }
    primary = formatCount(tab.selectionCount()) + " selected";
    details = formatCount(folders) + " folders, " + formatCount(files) + " files";
    if (virtualSelection) {
      details += "  |  ";
      if (files) {
        details += filemanager::formatCompactByteSize(bytes, m_settings.sizeFormat());
        if (folders)
          details += " (partial)";
      } else {
        details += "Size unavailable";
      }
    }
  } else {
    cancelSelectionInfoQuery();
    std::size_t folders = 0, files = 0;
    std::uint64_t bytes = 0;
    for (const auto& entry : session.entries()) {
      if (entry.isDir)
        ++folders;
      else {
        ++files;
        bytes += entry.size;
      }
    }
    primary = formatCount(folders) + (folders == 1 ? " folder" : " folders");
    details = formatCount(files) + (files == 1 ? " file" : " files");
    if (files) {
      const auto size = compactSize(bytes, m_settings.sizeFormat());
      std::ostringstream out;
      out << std::fixed << std::setprecision(size.value == std::round(size.value) ? 0 : 1) << size.value;
      details += " · " + out.str() + " " + size.unit;
    }
    if (!session.search().active() && !session.browsingTrash()) {
      if (tab.statusFreeSpacePath() != session.path())
        queryStatusFreeSpaceAsync(session.path());
      if (tab.statusFreeSpacePath() == session.path() && tab.freeSpaceBytes().has_value()) {
        const auto size = compactSize(*tab.freeSpaceBytes(), m_settings.sizeFormat());
        std::ostringstream out;
        out << std::fixed << std::setprecision(size.value == std::round(size.value) ? 0 : 1) << size.value;
        freeSpace = out.str() + " " + size.unit + " free";
      }
    }
  }
  if (!browsingNetwork && tab.hasSelection() && !virtualSelection && !session.administratorAccessDenied()) {
    std::string sizeText;
    if (const auto& size = m_statusSelectionSize.result()) {
      if (size->failed && size->files == 0 && size->folders == 0 && size->links == 0 && size->other == 0)
        sizeText = "Size unavailable";
      else {
        sizeText = filemanager::formatCompactByteSize(size->bytes, m_settings.sizeFormat());
        if (size->partial())
          sizeText += " (partial)";
      }
    } else {
      sizeText = "Calculating size…";
    }
    if (!details.empty())
      details += "  |  ";
    details += sizeText;
  }
  m_statusLabel->setText(primary);
  if (m_statusDetailLabel)
    m_statusDetailLabel->setText(details.empty() ? "" : "  |  " + details);
  if (freeSpace.empty()) {
    if (m_statusLabel->hasTooltip())
      m_statusLabel->clearTooltip();
  } else {
    const auto currentTooltip = m_statusLabel->tooltipContent();
    const auto* currentText = std::get_if<std::string>(&currentTooltip);
    if (!currentText || *currentText != freeSpace)
      m_statusLabel->setTooltip(std::move(freeSpace));
  }
}

void FileManager::updateWindowTitle() {
  m_windowTitle =
      filemanager::windowTitleForPath(activeSession().path(), g_get_home_dir(), activeTab().hasActiveAdminSession());
  if (m_surface)
    m_surface->setTitle(m_windowTitle);
}

std::unique_ptr<Flex> FileManager::buildHeaderAppBar() {
  auto appBar = std::make_unique<Flex>();
  m_appBar = appBar.get();
  filemanager::chrome::styleAppBar(*appBar);

  // The controls are added above this area so they keep their own pointer gestures.
  auto moveArea = filemanager::makeWindowMoveArea(m_dispatcher, m_surface, m_wayland);
  m_windowMoveArea = static_cast<InputArea*>(appBar->addChild(std::move(moveArea)));

  auto appName = filemanager::chrome::buildBrandMark(&m_appBrandNythera, &m_appBrandFiles);
  m_appBrandContainer = appName.get();
  appBar->addChild(std::move(appName));

  auto adminHeader = std::make_unique<Flex>();
  m_adminHeaderContainer = adminHeader.get();
  adminHeader->setAlign(FlexAlign::Center);
  adminHeader->setGap(Style::spaceSm);

  auto separator = std::make_unique<Box>();
  m_adminHeaderSeparator = separator.get();
  separator->setFrameSize(1.0F, 18.0F);
  separator->setFill(colorSpecFromRole(filemanager::kAdminWarningColorRole));
  adminHeader->addChild(std::move(separator));

  auto shield = std::make_unique<Glyph>();
  m_adminHeaderShield = shield.get();
  shield->setGlyph("shield");
  shield->setGlyphSize(15.0F);
  shield->setColor(colorSpecFromRole(filemanager::kAdminWarningColorRole));
  adminHeader->addChild(std::move(shield));

  auto adminLabel = std::make_unique<Label>();
  m_adminHeaderLabel = adminLabel.get();
  adminLabel->setText("Administrator Mode");
  adminLabel->setFontSize(Style::fontSizeBody);
  adminLabel->setFontWeight(FontWeight::SemiBold);
  adminLabel->setColor(colorSpecFromRole(filemanager::kAdminWarningColorRole));
  adminLabel->setMaxLines(1);
  adminHeader->addChild(std::move(adminLabel));

  auto finishButton = std::make_unique<Button>();
  m_adminFinishButton = finishButton.get();
  finishButton->setText("Finish");
  finishButton->setVariant(ButtonVariant::Outline);
  finishButton->setControlHeight(24.0F);
  finishButton->setPadding(3.0F, 8.0F);
  finishButton->setRadius(Style::scaledRadiusSm(1.0F));
  finishButton->setFocusHighlightEnabled(false);
  finishButton->setTooltip("Exit Administrator Mode for this tab");
  finishButton->setOnClick([this] { finishAdministratorMode(activeTab().id, "Exited Administrator Mode."); });
  adminHeader->addChild(std::move(finishButton));

  appBar->addChild(std::move(adminHeader));

  auto appSpacer = std::make_unique<Flex>();
  appSpacer->setFlexGrow(1.0F);
  appSpacer->setHitTestVisible(false);
  appBar->addChild(std::move(appSpacer));
  m_menus.attachMenuBarUi(*appBar, kToolbarHeight);

  updateAdminHeaderUi();
  return appBar;
}

void FileManager::addWindowResizeAreas(Flex& root) {
  filemanager::chrome::addWindowResizeAreas(
      root, m_windowResizeAreas, m_dispatcher, [this] { return m_surface ? m_surface->xdgToplevel() : nullptr; },
      m_wayland
  );
}

std::unique_ptr<Flex> FileManager::buildWindowDecorationStrip() {
  auto strip = std::make_unique<Flex>();
  m_decorationStrip = strip.get();
  strip->setAlign(FlexAlign::Center);
  strip->setGap(2.0F);
  strip->setMinHeight(26.0F);
  strip->setPadding(0.0F, 2.0F);

  auto moveArea = filemanager::makeWindowMoveArea(m_dispatcher, m_surface, m_wayland);
  m_decorationMoveArea = static_cast<InputArea*>(strip->addChild(std::move(moveArea)));

  auto spacer = std::make_unique<Flex>();
  spacer->setFlexGrow(1.0F);
  spacer->setHitTestVisible(false);
  strip->addChild(std::move(spacer));

  auto makeWindowControlButton = [](std::string_view glyph, std::string_view tooltip, std::function<void()> action,
                                    Button** out) {
    auto button = std::make_unique<Button>();
    button->setGlyph(glyph);
    button->setGlyphSize(14.0F);
    button->setVariant(ButtonVariant::Ghost);
    button->useForegroundHover();
    button->setControlHeight(24.0F);
    button->setMinWidth(24.0F);
    button->setMaxWidth(24.0F);
    button->setPadding(2.0F);
    button->setRadius(Style::scaledRadiusSm(1.0F));
    button->setFocusHighlightEnabled(false);
    button->setTooltip(tooltip);
    button->setOnClick(std::move(action));
    if (out != nullptr)
      *out = button.get();
    return button;
  };

  strip->addChild(makeWindowControlButton("minus", "Minimise", [this] { minimizeMainWindow(); }, &m_minimizeButton));
  strip->addChild(
      makeWindowControlButton("square", "Maximise", [this] { toggleMaximizeMainWindow(); }, &m_maximizeButton)
  );
  strip->addChild(makeWindowControlButton("x", "Close", [this] { closeMainWindowFromDecoration(); }, &m_closeButton));
  return strip;
}

void FileManager::syncWindowDecorations(bool sendPreference) {
  const auto negotiatedMode = m_surface ? m_surface->decorationMode() : ToplevelDecorationMode::Unknown;
  const auto resolved = filemanager::resolveWindowDecorations(
      m_settings.windowDecorationsMode(), m_desktopDecorationPolicy, negotiatedMode
  );
  if (sendPreference && m_surface)
    m_surface->setDecorationPreference(resolved.requestedPreference);

  const bool showStrip = resolved.showClientDecorationStrip;
  bool changedLayout = false;
  if (m_decorationStrip != nullptr) {
    changedLayout = m_decorationStrip->visible() != showStrip;
    m_decorationStrip->setVisible(showStrip);
    m_decorationStrip->setParticipatesInLayout(showStrip);
  }
  if (m_maximizeButton != nullptr) {
    const bool maximized = m_surface && m_surface->isMaximized();
    m_maximizeButton->setGlyph(maximized ? "copy" : "square");
    m_maximizeButton->setTooltip(maximized ? "Restore" : "Maximise");
  }
  if (m_surface && (changedLayout || sendPreference))
    m_surface->requestLayout();
}

void FileManager::minimizeMainWindow() {
  if (m_surface)
    m_surface->setMinimized();
}

void FileManager::toggleMaximizeMainWindow() {
  if (m_surface)
    m_surface->setMaximized(!m_surface->isMaximized());
}

void FileManager::closeMainWindowFromDecoration() {
  if (m_surface && m_windowOpen)
    ToplevelSurface::handleToplevelClose(m_surface.get(), nullptr);
}

void FileManager::layoutWindowDragAreas(Renderer& renderer, float width, float height) {
  if (m_decorationMoveArea != nullptr && m_decorationStrip != nullptr && m_decorationStrip->visible()) {
    m_decorationMoveArea->setSize(m_decorationStrip->width(), m_decorationStrip->height());
    m_decorationMoveArea->layout(renderer);
  }
  m_windowMoveArea->setSize(m_appBar->width(), m_appBar->height());
  m_windowMoveArea->layout(renderer);
  filemanager::chrome::layoutWindowResizeAreas(renderer, m_windowResizeAreas, width, height);
}

void FileManager::updateAdminHeaderUi(int headerWidth) {
  if (headerWidth > 0)
    m_lastHeaderWidth = headerWidth;
  const bool adminActive = activeTab().hasActiveAdminSession();
  // At narrow header widths, prioritise the administrator status and Finish control over branding.
  const bool compactNarrowAdmin = adminActive && m_lastHeaderWidth < 760;

  const auto branding = m_settings.brandingMode();
  const bool showBrand = !compactNarrowAdmin && branding != filemanager::BrandingMode::Off;
  const bool showWordmark = showBrand && branding == filemanager::BrandingMode::Full;
  if (m_appBrandContainer) {
    m_appBrandContainer->setVisible(showBrand);
    m_appBrandContainer->setParticipatesInLayout(showBrand);
    m_appBrandNythera->setText(showWordmark ? "NYTHERA" : "N");
    m_appBrandFiles->setVisible(showWordmark);
    m_appBrandFiles->setParticipatesInLayout(showWordmark);
  }
  if (m_adminHeaderContainer != nullptr) {
    m_adminHeaderContainer->setVisible(adminActive);
    m_adminHeaderContainer->setParticipatesInLayout(adminActive);
  }
  if (m_adminHeaderSeparator != nullptr) {
    m_adminHeaderSeparator->setVisible(adminActive && showBrand);
    m_adminHeaderSeparator->setParticipatesInLayout(adminActive && showBrand);
    m_adminHeaderSeparator->setFill(colorSpecFromRole(filemanager::kAdminWarningColorRole));
  }
  if (m_adminHeaderShield != nullptr)
    m_adminHeaderShield->setColor(colorSpecFromRole(filemanager::kAdminWarningColorRole));
  if (m_adminHeaderLabel != nullptr)
    m_adminHeaderLabel->setColor(colorSpecFromRole(filemanager::kAdminWarningColorRole));
  if (m_adminFinishButton != nullptr) {
    auto btnPalette = Button::defaultPalette(ButtonVariant::Outline);
    btnPalette.normal = Button::ButtonStateColors{
        .bg = colorSpecFromRole(ColorRole::ErrorContainer),
        .border = colorSpecFromRole(filemanager::kAdminWarningColorRole),
        .label = colorSpecFromRole(filemanager::kAdminWarningColorRole),
    };
    btnPalette.hover = Button::ButtonStateColors{
        .bg = colorSpecFromRole(filemanager::kAdminWarningColorRole),
        .border = colorSpecFromRole(filemanager::kAdminWarningColorRole),
        .label = colorSpecFromRole(ColorRole::OnError),
    };
    btnPalette.pressed = Button::ButtonStateColors{
        .bg = colorSpecFromRole(filemanager::kAdminWarningColorRole),
        .border = colorSpecFromRole(filemanager::kAdminWarningColorRole),
        .label = colorSpecFromRole(ColorRole::OnError),
    };
    m_adminFinishButton->setCustomPalette(btnPalette);
  }
}

bool FileManager::enterAdministratorMode(
    filemanager::TabId tabId, std::optional<std::filesystem::path> targetDirectory
) {
  auto* tab = m_tabs.findTab(tabId);
  if (tab == nullptr)
    return false;
  if (!m_settings.adminModeEnabled()) {
    if (tab->active)
      setStatus("Administrator Mode is disabled in Settings.");
    return false;
  }
  if (tab->session.browsingArchive()) {
    setStatus("Administrator Mode is unavailable inside archives");
    return false;
  }
  if (tab->session.browsingTrash() || (targetDirectory && filemanager::isTrashTabPath(*targetDirectory))) {
    if (tabId == m_tabs.activeTabId())
      setStatus("Administrator Mode is unavailable in Wastebin");
    return false;
  }
  if (tab->hasActiveAdminSession()) {
    if (targetDirectory && !targetDirectory->empty()) {
      tab->session.navigate(*targetDirectory, true);
      if (tabId == m_tabs.activeTabId()) {
        rebuildBreadcrumbs();
        updateNavigationControls();
        updateWindowTitle();
      }
      return true;
    }
    return false;
  }
  if (tab->adminSession.isAuthenticating()) {
    if (tabId == m_tabs.activeTabId())
      setStatus("Administrator authentication is already in progress for this tab");
    return false;
  }
  if (!tab->adminSession.hasCustomTimeoutForTesting()) {
    const int timeoutSeconds = m_settings.adminInactivityTimeoutSeconds();
    tab->adminSession.setInactivityTimeoutMs(static_cast<std::uint32_t>(timeoutSeconds) * 1000U);
  }
  const std::weak_ptr<bool> alive = m_alive;
  const bool started = tab->adminSession.startSessionAsync(
      [this, alive, tabId,
       targetDirectory = std::move(targetDirectory)](bool, const filemanager::AdminSessionStatus& status) {
        const auto locked = alive.lock();
        if (!locked || !*locked)
          return;
        const filemanager::TabId completedTabId = status.tabId != filemanager::kInvalidTabId ? status.tabId : tabId;
        auto* currentTab = m_tabs.findTab(completedTabId);
        if (currentTab == nullptr)
          return;
        if (status.state == filemanager::AdminSessionState::Active) {
          currentTab->administratorBrowsing = true;
          if (m_renamePath && completedTabId == m_tabs.activeTabId())
            cancelRename();
          if (completedTabId == m_tabs.activeTabId()) {
            cancelFileGesture();
            m_menus.closeAll();
            m_menus.setContextMenuTarget(std::nullopt);
          }
          currentTab->cancelStatusFreeSpaceQuery();
          currentTab->cancelSelectionInfoQuery();
          if (targetDirectory && !targetDirectory->empty()) {
            currentTab->session.navigate(*targetDirectory, true);
          } else {
            currentTab->session.enumerate(currentTab->session.path());
          }
          m_tabBar.markDirty();
          if (completedTabId == m_tabs.activeTabId()) {
            rebuildBreadcrumbs();
            if (m_locationInput != nullptr)
              m_locationInput->setValue(filemanager::fileLocationText(currentTab->session.path()));
            updateNavigationControls();
            updateWindowTitle();
            updateAdminHeaderUi();
            updateStatusBar();
            setStatus("Administrator Mode active.");
          } else {
            currentTab->lastStatusMessage = "Administrator Mode active.";
          }
          if (m_surface)
            m_surface->requestLayout();
          return;
        }
        if (status.state == filemanager::AdminSessionState::Inactive) {
          // Cancelled by user or closed tab.
          if (completedTabId == m_tabs.activeTabId())
            setStatus("Administrator authentication cancelled.");
          else
            currentTab->lastStatusMessage = "Administrator authentication cancelled.";
          return;
        }
        if (status.state == filemanager::AdminSessionState::Failed) {
          const std::string msg = status.message.empty() ? "Administrator authentication failed." : status.message;
          if (completedTabId == m_tabs.activeTabId())
            setStatus(msg);
          else
            currentTab->lastStatusMessage = msg;
        }
      }
  );
  if (started && tabId == m_tabs.activeTabId())
    setStatus("Authenticating Administrator Mode…");
  return started;
}

void FileManager::finishAdministratorMode(
    filemanager::TabId tabId, const std::string& statusMessage, bool modeDisabled
) {
  auto* tab = m_tabs.findTab(tabId);
  if (tab == nullptr)
    return;
  m_protectedFiles.clearThumbnailsForTab(tabId);
  if (m_propertiesWindow && m_propertiesWindow->usesAdministratorTab(*tab))
    m_propertiesWindow->close(/*finishOperation=*/modeDisabled);
  if (tabId == m_tabs.activeTabId()) {
    if (m_quickLookOpen)
      m_modalDialog.closeDialog(0);
    m_pendingInlineRenamePath.reset();
    if (m_renamePath) {
      m_refreshAfterRename = false;
      cancelRename();
    }
    cancelFileGesture();
    m_menus.closeAll();
    m_menus.setContextMenuTarget(std::nullopt);
    if (m_grid)
      m_grid->resetTransientStateForDataSwap();
  }
  tab->leaveAdministratorMode(/*modeDisabled=*/modeDisabled);
  tab->needsRefresh = false;
  if (modeDisabled) {
    tab->operationResultAfterRefresh.reset();
    tab->session.enumerate(tab->session.path());
  }
  m_tabBar.markDirty();
  if (tabId == m_tabs.activeTabId()) {
    if (m_grid)
      m_grid->notifyDataChanged();
    rebuildBreadcrumbs();
    if (m_locationInput != nullptr)
      m_locationInput->setValue(filemanager::fileLocationText(tab->session.path()));
    updateNavigationControls();
    updateWindowTitle();
    updateAdminHeaderUi();
    updateStatusBar();
    if (!statusMessage.empty())
      setStatus(statusMessage);
  } else if (!statusMessage.empty()) {
    tab->lastStatusMessage = statusMessage;
  }
  if (m_surface)
    m_surface->requestLayout();
  if (modeDisabled)
    return;

  struct Recovery {
    FileManager* manager;
    std::weak_ptr<bool> alive;
    filemanager::TabId tabId;
    std::uint64_t enumerationGeneration;
    std::filesystem::path currentPath;
    decltype(m_unprivilegedDirectoryAccessibleHook) accessHook;
    std::string statusMessage;
  };
  GTask* task = g_task_new(
      nullptr, nullptr,
      [](GObject*, GAsyncResult* result, gpointer) {
        auto* completed = G_TASK(result);
        const auto& recovery = *static_cast<Recovery*>(g_task_get_task_data(completed));
        const std::unique_ptr<std::filesystem::path> path(
            static_cast<std::filesystem::path*>(g_task_propagate_pointer(completed, nullptr))
        );
        const auto alive = recovery.alive.lock();
        if (!alive || !*alive || !path)
          return;
        auto& manager = *recovery.manager;
        auto* origin = manager.m_tabs.findTab(recovery.tabId);
        if (!origin
            || origin->session.enumerationGeneration() != recovery.enumerationGeneration
            || origin->hasActiveAdminSession())
          return;
        if (*path == origin->session.path())
          origin->session.enumerate(*path);
        else
          origin->session.navigate(*path, false);
        if (origin->active && !recovery.statusMessage.empty())
          manager.setStatus(recovery.statusMessage);
        else
          origin->lastStatusMessage = recovery.statusMessage;
      },
      nullptr
  );
  g_task_set_task_data(
      task,
      new Recovery{
          this, m_alive, tabId, tab->session.enumerationGeneration(), tab->session.path(),
          m_unprivilegedDirectoryAccessibleHook, statusMessage
      },
      [](gpointer data) { delete static_cast<Recovery*>(data); }
  );
  g_task_run_in_thread(task, [](GTask* worker, gpointer, gpointer data, GCancellable*) {
    const auto& recovery = *static_cast<Recovery*>(data);
    const auto accessible = [&](const std::filesystem::path& path) {
      if (path.empty() || filemanager::isTrashTabPath(path))
        return false;
      if (recovery.accessHook) {
        if (const auto overridden = recovery.accessHook(path); overridden.has_value())
          return *overridden;
      }
      std::error_code ec;
      return std::filesystem::is_directory(path, ec) && ::access(path.c_str(), R_OK | X_OK) == 0;
    };
    auto path = recovery.currentPath;
    if (!accessible(path)) {
      path = defaultTabPath();
      if (!accessible(path)) {
        path = g_get_home_dir();
        if (!accessible(path))
          path = "/";
      }
    }
    g_task_return_pointer(worker, new std::filesystem::path(std::move(path)), [](gpointer value) {
      delete static_cast<std::filesystem::path*>(value);
    });
  });
  g_object_unref(task);
}

void FileManager::recordAdminTabUserActivity(filemanager::BrowserTab& tab) {
  if (tab.hasActiveAdminSession())
    tab.adminSession.renewActivityAsync();
}

void FileManager::updateNavigationControls() {
  syncSearchUi();
  const auto& session = activeSession();
  if (m_fileControlsReveal != nullptr) {
    const bool showFileControls = !session.browsingNetwork();
    m_fileControlsReveal->setRevealed(showFileControls);
    if (!showFileControls && isNodeDescendantOf(m_dispatcher.focusedArea(), m_fileControlsReveal)) {
      m_dispatcher.setFocus(m_refreshButton->inputArea());
    }
  }
  if (m_backButton != nullptr)
    m_backButton->setEnabled(!session.backHistory().empty());
  if (m_forwardButton != nullptr)
    m_forwardButton->setEnabled(!session.forwardHistory().empty());
  if (m_upButton != nullptr)
    m_upButton->setEnabled(
        session.path().has_parent_path()
        && session.path().parent_path() != session.path()
        && !session.browsingRecent()
        && (!session.browsingTrash() || session.path() != std::filesystem::path("trash:/"))
    );
  m_places.updateActiveHighlight(session.path(), session.browsingTrash());
  if (m_splitButton != nullptr)
    m_splitButton->setSelected(m_tabs.isSplit(activeTab().id));
  syncSortControls();
  syncViewSelector();
}

void FileManager::textPrompt(
    std::string title, std::string message, bool password, std::function<void(std::optional<std::string>)> response
) {
  m_modalDialog.textPrompt(std::move(title), std::move(message), password, std::move(response));
}

void FileManager::setGridMode(bool gridMode) {
  setViewMode(gridMode ? filemanager::BrowseViewMode::Grid : filemanager::BrowseViewMode::List);
}

void FileManager::setViewMode(filemanager::BrowseViewMode mode) {
  if (activeSession().search().active() && mode == filemanager::BrowseViewMode::Column)
    return;
  activeListHeader().setViewMode(mode);
  syncViewSelector();
}

void FileManager::syncViewSelector() {
  using filemanager::BrowseViewMode;
  constexpr std::array modes{BrowseViewMode::Grid, BrowseViewMode::List, BrowseViewMode::Column};
  for (std::size_t i = 0; i < modes.size(); ++i) {
    if (auto* button = m_viewButtons[i]) {
      button->setEnabled(modes[i] != BrowseViewMode::Column || !activeSession().search().active());
      button->setSelected(activeListHeader().mode() == modes[i]);
    }
  }
}

void FileManager::selectColumnEntryNow(
    std::size_t slot, const std::filesystem::path& directory, const std::filesystem::path& entry
) {
  auto* target = paneForSlot(slot);
  if (target == nullptr || !target->displayedViewState().columnMode)
    return;
  if (target->id != activeTab().id)
    (void)m_tabs.focusPane(target->id);
  m_preserveColumnModeTabId = activeTab().id;
  navigate(directory, true, entry.filename().native());
  m_preserveColumnModeTabId = filemanager::kInvalidTabId;
  activeTab().selectSingle(entry);
  activeTab().selectionPathToReveal = entry;
  restoreSelection(false);
  if (m_grid != nullptr)
    m_dispatcher.setFocus(m_grid->focusArea());
}

void FileManager::selectColumnEntry(
    std::size_t slot, const std::filesystem::path& directory, const std::filesystem::path& entry
) {
  const auto* pane = paneForSlot(slot);
  if (pane == nullptr)
    return;
  // A column can be removed as a result of this click. Leave pointer dispatch
  // before rebinding the active browsing session and its virtual views.
  DeferredCall::callLater([this, alive = std::weak_ptr<bool>(m_alive), slot, id = pane->id, directory, entry] {
    const auto locked = alive.lock();
    if (!locked || !*locked || !m_windowOpen)
      return;
    auto* target = paneForSlot(slot);
    if (target == nullptr || target->id != id || !target->displayedViewState().columnMode)
      return;
    selectColumnEntryNow(slot, directory, entry);
  });
}

void FileManager::adjustViewScale(float value) { activeListHeader().adjustViewScale(value); }

void FileManager::loadSearchView() {
  auto& tab = activeTab();
  tab.searchViewState = loadSearchViewState(m_settings);
  tab.searchScrollState = {};
}

void FileManager::applyActiveView() {
  auto& tab = activeTab();
  const auto& state = tab.displayedViewState();
  const bool search = tab.session.search().active();
  auto& header = activeListHeader();
  const bool geometryChanged =
      header.mode() != state.mode() || header.viewScale() != state.scale() || header.searchView() != search;
  if (search)
    tab.applySearchViewOptions();
  else
    tab.applyBrowsingViewOptions();
  header.applyTabViewState(state, search);
  syncPaneNetworkMode(activePaneSlotIndex());
  syncViewSelector();
  if (m_grid) {
    m_grid->bindScrollState(&tab.displayedScrollState());
    if (geometryChanged)
      applyViewScale();
  }
  if (tab.session.browsingNetwork() && m_surface)
    m_surface->requestLayout();
}

void FileManager::applyViewScale() {
  if (!m_grid)
    return;
  cancelFileGesture();
  auto& header = activeListHeader();
  const auto metrics = filemanager::view_zoom::metrics(header.viewScale());
  auto* adapter = m_paneSlots[activePaneSlotIndex()].adapter.get();
  m_grid->setAdapter(nullptr);
  m_grid->setAdapter(adapter != nullptr ? adapter : m_adapter.get());
  m_grid->setColumns(header.gridMode() ? 0 : 1);
  m_grid->setMinCellWidth(metrics.gridCellWidth);
  m_grid->setCellHeight(header.gridMode() ? metrics.gridHeight(header.searchView()) : metrics.listRowHeight);
  m_grid->setRowGap(header.gridMode() ? 3.0F : 1.0F);
  restoreSelection();
  if (m_surface)
    m_surface->requestLayout();
}

void FileManager::setLocationEditMode(bool editing, bool preserveOutsideClickFocus) {
  m_addressBarMenu.close();
  ++m_locationEditGeneration;
  m_editingLocation = editing;
  if (!editing)
    closeLocationAutocomplete();
  const bool showPath = editing || m_settings.addressBarMode() == filemanager::AddressBarMode::FullPath;
  m_wayland.stopKeyRepeat();
  m_selection.clearTypeahead();
  if (m_addressBar != nullptr)
    m_addressBar->showPath(showPath);
  if (m_locationInput != nullptr && !editing)
    m_locationInput->setValue(filemanager::fileLocationText(activeSession().path()));
  if (editing && m_locationInput != nullptr) {
    m_locationInput->setValue(filemanager::fileLocationText(activeSession().path()));
    m_dispatcher.setFocus(m_locationInput->inputArea());
    m_locationInput->selectAll();
  } else if (
      (m_grid != nullptr)
      && (!preserveOutsideClickFocus
          || m_dispatcher.focusedArea() == (m_locationInput ? m_locationInput->inputArea() : nullptr))
  )
    m_dispatcher.setFocus(m_grid->focusArea());

  if (m_surface != nullptr)
    m_surface->requestLayout();
}

void FileManager::deferCancelLocationEdit() {
  if (!m_editingLocation)
    return;
  const auto generation = m_locationEditGeneration;
  const std::weak_ptr<bool> alive = m_alive;
  DeferredCall::callLater([this, alive, generation] {
    const auto locked = alive.lock();
    if (locked
        && *locked
        && filemanager::locationEditCancelIsCurrent(m_editingLocation, m_locationEditGeneration, generation))
      setLocationEditMode(false, true);
  });
}

void FileManager::pasteLocationFromClipboard() {
  if (!m_windowOpen
      || !m_editingLocation
      || !m_locationInput
      || m_dispatcher.focusedArea() != m_locationInput->inputArea())
    return;

  const auto generation = m_locationEditGeneration;
  const auto original = m_locationInput->textInputState();
  auto onText = [this, alive = std::weak_ptr<bool>(m_alive), generation, original](std::optional<std::string> text) {
    const auto locked = alive.lock();
    if (!locked
        || !*locked
        || !m_windowOpen
        || !m_editingLocation
        || generation != m_locationEditGeneration
        || !m_locationInput
        || m_dispatcher.focusedArea() != m_locationInput->inputArea())
      return;
    if (!text
        || text->empty()
        || text->contains('\0')
        || !g_utf8_validate(text->data(), static_cast<gssize>(text->size()), nullptr))
      return;

    const auto current = m_locationInput->textInputState();
    if (current.surroundingText != original.surroundingText
        || current.cursor != original.cursor
        || current.anchor != original.anchor)
      return;
    m_locationInput->textInputApplyEdit({.commitText = std::move(*text), .hasCommitText = true});
  };
  if (m_readLocationClipboardForTesting)
    m_readLocationClipboardForTesting(std::move(onText));
  else
    m_transfer.readTextSelection(std::move(onText));
}

void FileManager::setSortField(FileDialogSortField field) { activeListHeader().setSortField(field); }

void FileManager::toggleSortOrder() { activeListHeader().toggleSortOrder(); }

void FileManager::syncSortControls() { activeListHeader().syncSortControls(); }

std::unique_ptr<Flex> FileManager::buildStatusRow(float fontSize) {
  auto statusRow = std::make_unique<Flex>();
  statusRow->setAlign(FlexAlign::Center);
  statusRow->setMirrorInRtl(false);
  statusRow->setGap(Style::spaceSm);
  statusRow->setFlexGrow(1.0F);

  auto summary = std::make_unique<Flex>();
  summary->setAlign(FlexAlign::Center);
  summary->setMirrorInRtl(false);
  summary->setFlexGrow(1.0F);
  summary->setClipChildren(true);
  auto primary = std::make_unique<Label>();
  primary->setFontSize(fontSize);
  primary->setMaxLines(1);
  primary->setEllipsize(TextEllipsize::Middle);
  primary->setColor(colorSpecFromRole(ColorRole::OnSurface));
  m_statusLabel = static_cast<Label*>(summary->addChild(std::move(primary)));
  auto detail = std::make_unique<Label>();
  detail->setFontSize(fontSize);
  detail->setMaxLines(1);
  detail->setEllipsize(TextEllipsize::Middle);
  detail->setFlexGrow(1.0F);
  detail->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
  m_statusDetailLabel = static_cast<Label*>(summary->addChild(std::move(detail)));
  m_statusSummary = static_cast<Flex*>(statusRow->addChild(std::move(summary)));

  auto transferRow = std::make_unique<Flex>();
  transferRow->setDirection(FlexDirection::Horizontal);
  transferRow->setAlign(FlexAlign::Center);
  transferRow->setMirrorInRtl(false);
  transferRow->setGap(Style::spaceSm);
  transferRow->setFlexGrow(1.0F);
  transferRow->setClipChildren(true);
  transferRow->setVisible(false);
  transferRow->setParticipatesInLayout(false);

  auto opIcon = std::make_unique<Glyph>();
  opIcon->setGlyph("copy");
  opIcon->setGlyphSize(fontSize);
  opIcon->setColor(colorSpecFromRole(ColorRole::Primary));
  m_transferStatusIcon = static_cast<Glyph*>(transferRow->addChild(std::move(opIcon)));

  auto opLabel = std::make_unique<Label>();
  opLabel->setFontSize(fontSize);
  opLabel->setMaxLines(1);
  opLabel->setColor(colorSpecFromRole(ColorRole::OnSurface));
  m_transferStatusOpLabel = static_cast<Label*>(transferRow->addChild(std::move(opLabel)));

  auto progress = std::make_unique<ProgressBar>();
  progress->setSize(108.0F, 5.0F);
  progress->setFillColor(colorSpecFromRole(ColorRole::Primary));
  progress->setTrackColor(colorSpecFromRole(ColorRole::SurfaceContainerHighest));
  m_transferStatusProgress = static_cast<ProgressBar*>(transferRow->addChild(std::move(progress)));

  auto percentLabel = std::make_unique<Label>();
  percentLabel->setFontSize(fontSize);
  percentLabel->setMaxLines(1);
  percentLabel->setColor(colorSpecFromRole(ColorRole::OnSurface));
  m_transferStatusPercentLabel = static_cast<Label*>(transferRow->addChild(std::move(percentLabel)));

  auto bytesLabel = std::make_unique<Label>();
  bytesLabel->setFontSize(fontSize);
  bytesLabel->setMaxLines(1);
  bytesLabel->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
  m_transferStatusBytesLabel = static_cast<Label*>(transferRow->addChild(std::move(bytesLabel)));

  auto speedLabel = std::make_unique<Label>();
  speedLabel->setFontSize(fontSize);
  speedLabel->setMaxLines(1);
  speedLabel->setEllipsize(TextEllipsize::End);
  speedLabel->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
  m_transferStatusSpeedLabel = static_cast<Label*>(transferRow->addChild(std::move(speedLabel)));

  m_transferStatusRow = static_cast<Flex*>(statusRow->addChild(std::move(transferRow)));

  m_searchBarController.attachStatusArea(*statusRow, fontSize);

  auto coverage = std::make_unique<Label>();
  coverage->setFontSize(fontSize);
  coverage->setMaxLines(1);
  coverage->setEllipsize(TextEllipsize::End);
  coverage->setColor(colorSpecFromRole(ColorRole::Error));
  coverage->setTooltip("See Settings → Integrations → Optional Dependencies for details.");
  coverage->setTooltipPlacement(TooltipPlacement::Above);
  coverage->setVisible(false);
  coverage->setParticipatesInLayout(false);
  m_networkCoverageLabel = static_cast<Label*>(statusRow->addChild(std::move(coverage)));

  return statusRow;
}

void FileManager::prepareFrame(bool needsUpdate, bool needsLayout) {
  (void)needsUpdate;
  if (!m_surface || m_surface->width() == 0 || m_surface->height() == 0)
    return;
  m_renderContext.makeCurrent(m_surface->renderTarget());
  if (m_places.isDirty()) {
    const bool focusInSidebar = isNodeDescendantOf(m_dispatcher.focusedArea(), m_sidebar);
    const auto snapshot = focusInSidebar ? m_dispatcher.captureTabFocus() : InputDispatcher::TabFocusSnapshot{};
    m_places.rebuild();
    if (focusInSidebar)
      m_dispatcher.restoreTabFocus(snapshot);
  }
  Renderer& renderer = m_surface->renderTarget().renderer();
  if (m_pickerThumbnails.uploadPending(renderer.textureManager())) {
    bool anyNotified = false;
    for (std::size_t i = 0; i < m_paneSlots.size(); ++i) {
      const auto* pane = paneForSlot(i);
      if (pane != nullptr && pane->hasActiveAdminSession() && m_paneSlots[i].grid != nullptr) {
        m_paneSlots[i].grid->notifyDataChanged();
        anyNotified = true;
      }
    }
    if (!anyNotified && m_grid != nullptr && activeTab().hasActiveAdminSession())
      m_grid->notifyDataChanged();
  }
  setPaneAdapterRenderers(&renderer);
  if (!m_root) {
    m_root = std::make_unique<Flex>();
    m_root->setDirection(FlexDirection::Vertical);
    m_root->setAlign(FlexAlign::Stretch);
    m_root->setGap(Style::spaceXs);
    m_root->setPadding(kWindowPadding);
    m_root->setFill(colorSpecFromRole(
        ColorRole::SurfaceContainerLow, detachedPanelBackgroundOpacityForTransparencyMode(m_settings.transparencyMode())
    ));
    m_root->setSurfaceBackground();
    m_root->setBorder(
        colorSpecFromRole(
            ColorRole::OutlineVariant, 0.72F /* palette-alpha-exception: This rim is part of the approved Files window
                                                glass and has no matching opaque role. */
        ),
        Style::borderWidth
    );
    m_root->setRadius(Style::scaledRadiusLg(1.0F));
    m_root->addChild(buildWindowDecorationStrip());

    auto contentRow = std::make_unique<Flex>();
    contentRow->setAlign(FlexAlign::Stretch);
    contentRow->setGap(kPaneGap);
    contentRow->setFlexGrow(1.0F);

    auto sidebar = std::make_unique<Flex>();
    filemanager::chrome::styleSidebar(*sidebar);
    m_sidebarWidth = m_runtimeState.loadSidebarWidth(m_sidebarWidth, kSidebarMinWidth, kSidebarMaxWidth);
    sidebar->setMinWidth(m_sidebarWidth);
    sidebar->setMaxWidth(m_sidebarWidth);
    auto placesScroll = std::make_unique<ScrollView>();
    placesScroll->setFlexGrow(1.0F);
    placesScroll->setScrollbarVisible(true);
    auto* placesScrollPtr = placesScroll.get();
    auto* placesContent = placesScroll->content();
    placesContent->setAlign(FlexAlign::Stretch);
    sidebar->addChild(std::move(placesScroll));
    m_places.attachUi(placesScrollPtr, placesContent);
    m_places.rebuild();
    m_sidebar = static_cast<Flex*>(contentRow->addChild(std::move(sidebar)));

    auto divider = std::make_unique<Flex>();
    divider->setMinWidth(kSidebarDividerWidth);
    divider->setMaxWidth(kSidebarDividerWidth);
    divider->setFill(clearColorSpec());
    divider->setHitTestVisible(true);
    m_sidebarDivider = static_cast<Flex*>(contentRow->addChild(std::move(divider)));

    auto mainColumn = std::make_unique<Flex>();
    mainColumn->setDirection(FlexDirection::Vertical);
    mainColumn->setAlign(FlexAlign::Stretch);
    constexpr float toolbarGap = Style::spaceSm;
    constexpr float paneGap = 2.0F;
    mainColumn->setGap(toolbarGap);
    mainColumn->setFlexGrow(1.0F);
    mainColumn->addChild(buildHeaderAppBar());

    auto mainPane = std::make_unique<Flex>();
    mainPane->setDirection(FlexDirection::Vertical);
    mainPane->setAlign(FlexAlign::Stretch);
    mainPane->setGap(paneGap);
    mainPane->setFlexGrow(1.0F);
    m_statusHeight = m_runtimeState.loadStatusHeight(m_statusHeight, kStatusMinHeight, kStatusMaxHeight);

    constexpr float locationGap = Style::spaceSm;
    auto navigation = std::make_unique<Flex>();
    navigation->setAlign(FlexAlign::Center);
    navigation->setGap(locationGap);
    auto navigationButtons = std::make_unique<Flex>();
    navigationButtons->setAlign(FlexAlign::Center);
    navigationButtons->setGap(12.0F);
    navigationButtons->addChild(makeNavigationGlyphButton("arrow-left", [this] { navigateBack(); }, &m_backButton));
    navigationButtons->addChild(
        makeNavigationGlyphButton("arrow-right", [this] { navigateForward(); }, &m_forwardButton)
    );
    navigationButtons->addChild(makeNavigationGlyphButton("arrow-up", [this] { navigateUp(); }, &m_upButton));
    navigation->addChild(std::move(navigationButtons));

    auto addressBar = std::make_unique<filemanager::AddressBar>(filemanager::AddressBar::Actions{
        .navigate = [this](const auto& target) { navigateLocation(target); },
        .edit = [this] { setLocationEditMode(true); },
        .openMenu =
            [this](auto parent, auto serial) {
              if (m_addressBar)
                m_addressBarMenu.open(*m_addressBar, parent, serial);
            },
    });
    m_addressBar = addressBar.get();
    m_addressBar->setStyle(m_settings.addressBarStyle());
    m_locationInput = &addressBar->editor();
    m_locationInput->setValue(filemanager::fileLocationText(activeSession().path()));
    m_locationInput->setPlaceholder("Enter a folder path");
    // This standalone file-manager process does not share the shell's global Input clipboard.
    // Route text copies through the same Wayland clipboard writer used by its other copy actions.
    m_locationInput->setOnCopyText([this](std::string text) {
      writeDesktopClipboard(std::move(text), "text/plain;charset=utf-8");
    });
    const bool fullPath = m_settings.addressBarMode() == filemanager::AddressBarMode::FullPath;
    m_addressBar->showPath(fullPath);
    m_locationInput->setOnFocusGain([this] { m_editingLocation = true; });
    m_locationInput->setOnSubmit([this](const std::string& value) { submitLocationInput(value); });
    m_locationInput->setOnFocusLoss([this] { deferCancelLocationEdit(); });
    navigation->addChild(std::move(addressBar));
    auto refreshButton = makeToolbarButton(
        "↻", [this] { activateContextMenuEntry({.id = filemanager::menu_id::kRefresh}); }, &m_refreshButton
    );
    filemanager::chrome::sizeSquareToolbarButton(*refreshButton, kFileToolbarButtonSize);
    // Refresh uses a text symbol. Give it the full label width to avoid ellipsising it.
    refreshButton->setPadding(0.0F);
    refreshButton->label()->setFontSize(21.0F);
    refreshButton->label()->setBaselineMode(LabelBaselineMode::InkCentered);
    navigation->addChild(std::move(refreshButton));

    constexpr float fileControlGap = 2.0F;
    constexpr float dividerInset = Style::spaceSm - fileControlGap;
    auto fileControls = std::make_unique<Flex>();
    fileControls->setAlign(FlexAlign::Center);
    fileControls->setGap(fileControlGap);
    // The reveal has no preceding gap, so the first divider supplies all of its leading clearance.
    const auto addDivider = [&](float leadingInset) {
      auto dividerContainer = std::make_unique<Flex>();
      dividerContainer->setAlign(FlexAlign::Center);
      dividerContainer->setPadding(0.0F, dividerInset, 0.0F, leadingInset);
      dividerContainer->setHitTestVisible(false);
      dividerContainer->addChild(filemanager::makeColumnMarker(colorSpecFromRole(ColorRole::OutlineVariant)));
      fileControls->addChild(std::move(dividerContainer));
    };
    addDivider(Style::spaceSm);
    auto viewSelector = filemanager::chrome::buildSegmentedViewSelector(
        m_viewButtons, [this](filemanager::BrowseViewMode mode) { setViewMode(mode); },
        {.glyphSizes = kFileViewGlyphSizes,
         .buttonSize = kFileToolbarButtonSize,
         .listGlyph = "list",
         .listFirst = true,
         .showTrailingDivider = false}
    );
    viewSelector->setGap(fileControlGap);
    viewSelector->setPadding(0.0F);
    fileControls->addChild(std::move(viewSelector));
    addDivider(dividerInset);
    Button* searchBtn = nullptr;
    auto searchButton = makeToolbarButton("", [this] { toggleSearch(); }, &searchBtn);
    searchButton->setSelectedForeground(filemanager::kFilledPrimarySelectionText);
    searchButton->setGlyph("search");
    searchButton->setGlyphSize(kToolbarGlyphSize);
    filemanager::chrome::sizeSquareToolbarButton(*searchButton, kFileToolbarButtonSize);
    searchButton->setTooltip("Search (Ctrl+F)");
    m_searchBarController.setSearchButton(searchBtn);
    fileControls->addChild(std::move(searchButton));
    auto splitButton = makeToolbarButton(
        "",
        [this] {
          if (m_splitButton == nullptr)
            return;
          float sx = 0.0F;
          float sy = 0.0F;
          Node::absolutePosition(m_splitButton, sx, sy);
          m_menus.openColumnHeaderMenu(m_menus.splitViewMenuEntries(), sx, sy + m_splitButton->height() + 4.0F, false);
        },
        &m_splitButton
    );
    splitButton->setGlyph("layout-columns");
    splitButton->setGlyphSize(19.5F);
    filemanager::chrome::sizeSquareToolbarButton(*splitButton, kFileToolbarButtonSize);
    splitButton->setTooltip("Split View");
    splitButton->setSelectedForeground(filemanager::kFilledPrimarySelectionText);
    splitButton->setSelected(m_tabs.isSplit(activeTab().id));
    fileControls->addChild(std::move(splitButton));
    auto fileControlsReveal =
        std::make_unique<ActionReveal>(std::move(fileControls), !activeSession().browsingNetwork());
    m_fileControlsReveal = fileControlsReveal.get();
    navigation->setChildGapExcluded(navigation->addChild(std::move(fileControlsReveal)), true);
    mainPane->addChild(std::move(navigation));

    mainPane->addChild(m_tabBar.buildUi());
    m_searchBarController.buildSearchBar(*mainPane, toolbarGap - paneGap);

    auto fileViewRow = std::make_unique<Flex>();
    fileViewRow->setAlign(FlexAlign::Stretch);
    fileViewRow->setGap(kPaneGap);
    fileViewRow->setFlexGrow(1.0F);
    buildSplitWorkspace(*fileViewRow);
    attachPreviewPane(
        *fileViewRow, kSidebarDividerWidth, colorSpecFromRole(ColorRole::Surface, filemanager::chrome::kPreviewOpacity)
    );
    mainPane->addChild(std::move(fileViewRow));
    m_selectionDependencyHint = static_cast<filemanager::InlineSettingsHint*>(
        mainPane->addChild(std::make_unique<filemanager::InlineSettingsHint>([this] { openOptionalDependencies(); }))
    );

    const float statusFontSize =
        12.0F + (m_statusHeight - kStatusMinHeight) * (10.0F / (kStatusMaxHeight - kStatusMinHeight));
    auto statusDivider = std::make_unique<Flex>();
    statusDivider->setMinHeight(4.0F);
    statusDivider->setMaxHeight(4.0F);
    statusDivider->setHitTestVisible(true);
    statusDivider->setFill(clearColorSpec());
    m_statusDivider = static_cast<Flex*>(mainPane->addChild(std::move(statusDivider)));
    auto statusBar = std::make_unique<Flex>();
    filemanager::chrome::styleStatusStrip(*statusBar);
    m_patternBar.attach(*statusBar);
    m_patternBar.sync(activeTab().patternSelection, false);
    auto statusStrip = std::make_unique<Flex>();
    statusStrip->setAlign(FlexAlign::Center);
    statusStrip->setPadding(2.0F, 10.0F);
    statusStrip->setMinHeight(m_statusHeight);
    statusStrip->setMaxHeight(m_statusHeight);
    statusStrip->setHitTestVisible(true);
    m_statusStrip = static_cast<Flex*>(statusBar->addChild(std::move(statusStrip)));
    mainPane->addChild(std::move(statusBar));
    m_statusStrip->addChild(buildStatusRow(statusFontSize));
    updateStatusBar();
    m_statusStrip->setPadding(std::clamp((m_statusHeight - statusFontSize) * 0.5F, 2.0F, 7.0F), 10.0F);
    mainColumn->addChild(std::move(mainPane));
    contentRow->addChild(std::move(mainColumn));
    m_root->addChild(std::move(contentRow));
    syncWindowDecorations(false);
    m_patternDropdown = std::make_unique<SelectDropdownPopup>(m_wayland, m_renderContext);
    m_patternDropdown->setParent(
        m_surface->xdgSurface(), m_surface->wlSurface(), m_wayland.outputForSurface(m_surface->wlSurface())
    );
    m_patternDropdown->setShadowConfig(m_configService.config().shell.shadow);
    m_root->setPopupContext(m_patternDropdown.get());
    addWindowResizeAreas(*m_root);
    m_dispatcher.setSceneRoot(m_root.get());
    m_dispatcher.setFocus(m_grid->focusArea());
    m_root->setAnimationManager(&m_menuAnimations);
    m_surface->setSceneRoot(m_root.get());
    rebuildBreadcrumbs();
    updateNavigationControls();
    setLocationEditMode(false);
    needsLayout = true;
  }
  setPaneAdapterRenderers(&renderer);
  if (m_tabBar.rebuildIfDirty())
    needsLayout = true;
  if (m_transfers.applyDragScroll())
    needsLayout = true;
  if (m_transfers.isDraggingFiles() || m_transfers.hasDragPreview()) {
    UiPhaseScope layoutPhase(UiPhase::Layout);
    m_transfers.updateDragPreview(renderer);
  }
  if (needsLayout) {
    UiPhaseScope layoutPhase(UiPhase::Layout);
    const float maxSidebar =
        std::min(kSidebarMaxWidth, std::max(kSidebarMinWidth, static_cast<float>(m_surface->width()) - 300.0F));
    const float effectiveSidebar = std::clamp(m_sidebarWidth, kSidebarMinWidth, maxSidebar);
    if (m_sidebar) {
      m_sidebar->setMinWidth(effectiveSidebar);
      m_sidebar->setMaxWidth(effectiveSidebar);
    }
    m_places.updateCapacityBarWidths(effectiveSidebar);
    const bool showSidebar = m_surface->width() >= 760;
    m_sidebar->setVisible(showSidebar);
    m_sidebar->setParticipatesInLayout(showSidebar);
    m_sidebarDivider->setVisible(showSidebar);
    m_sidebarDivider->setParticipatesInLayout(showSidebar);
    const float sidebarSpace = showSidebar ? effectiveSidebar + kSidebarDividerWidth + 2.0F * kPaneGap : 0.0F;
    const float available = static_cast<float>(m_surface->width()) - 2.0F * kWindowPadding - sidebarSpace;
    layoutPreviewPane(available, kSidebarDividerWidth + 2.0F * kPaneGap);
    const int headerWidth = static_cast<int>(available);
    m_menus.syncResponsiveMenuBar(headerWidth);
    updateAdminHeaderUi(headerWidth);
    const float statusWidth =
        std::max(1.0F, static_cast<float>(headerWidth) - m_statusStrip->paddingLeft() - m_statusStrip->paddingRight());
    float summaryWidth = statusWidth;
    m_searchBarController.layoutForFrame(
        static_cast<float>(headerWidth),
        static_cast<float>(m_surface->width()) - (showSidebar ? effectiveSidebar : 0.0F), statusWidth, renderer,
        summaryWidth
    );
    m_statusLabel->setMaxWidth(
        std::max(1.0F, m_statusDetailLabel->text().empty() ? summaryWidth : summaryWidth * 0.6F)
    );
    m_networkCoverageLabel->setMaxWidth(std::max(1.0F, summaryWidth * 0.6F));
    if (m_transferStatusProgress) {
      const float barWidth = std::clamp(summaryWidth * 0.18F, 64.0F, 120.0F);
      m_transferStatusProgress->setSize(barWidth, 5.0F);
    }
    // Keep the navigation buttons as wide as their original text-based controls.
    constexpr float padding = filemanager::chrome::kToolbarButtonPadding;
    for (const auto& [button, symbol] :
         {std::pair{m_backButton, "‹"}, std::pair{m_forwardButton, "›"}, std::pair{m_upButton, "↑"}}) {
      const float width = std::ceil(renderer.measureText(symbol, Style::fontSizeBody).width) + 2.0F * padding;
      button->setSize(width, kToolbarHeight);
    }
    syncWindowDecorations(false);
    m_root->setSize(static_cast<float>(m_surface->width()), static_cast<float>(m_surface->height()));
    m_root->layout(renderer);
    // The text advance can be asymmetric around the Refresh symbol's ink.
    auto& refreshLabel = *m_refreshButton->label();
    const auto ink = renderer.measureText(refreshLabel.text(), refreshLabel.fontSize(), refreshLabel.font());
    const float inkCenter = refreshLabel.x() + refreshLabel.textOriginX() + (ink.inkLeft + ink.inkRight) * 0.5F;
    refreshLabel.setTranslate(m_refreshButton->width() * 0.5F - inkCenter, 0.0F);
    layoutWindowDragAreas(renderer, m_root->width(), m_root->height());
    m_tabBar.syncLayout(renderer);
    syncSplitLayout(renderer);
    finishPendingTransferReveal(renderer);
    syncTooltipHover();
  }
  {
    UiPhaseScope layoutPhase(UiPhase::Layout);
    updateSearchThumbnails(renderer);
    updateSearchFolderCounts();
    const auto& header = activeListHeader();
    const std::span<const filemanager::ViewColumn> metadataColumns = (header.gridMode() || header.columnMode())
        ? std::span<const filemanager::ViewColumn>{}
        : std::span<const filemanager::ViewColumn>(header.visibleColumns());
    m_columnMetadata.update(m_grid, metadataColumns, header.sortOrder());
    renderPreviewPane(renderer);
  }
  if (m_transfers.refreshDropTargetAfterScroll() && (m_transfers.isDraggingFiles() || m_transfers.hasDragPreview())) {
    UiPhaseScope layoutPhase(UiPhase::Layout);
    m_transfers.updateDragPreview(renderer);
  }
  if (m_pendingInlineRenamePath && !activeSession().loading()) {
    const auto pending = *m_pendingInlineRenamePath;
    m_pendingInlineRenamePath.reset();
    beginRenamePath(pending);
  }
}

void FileManager::syncProgressWindow() {
  m_progressWindow.sync(m_surface.get(), m_modalDialog.backgroundConflictPending());
}

void FileManager::requestQuit(ToplevelSurface* parent) {
  if (!m_operations.active()) {
    m_quitting = true;
    if (m_surface && m_windowOpen)
      performWindowClose();
    if (m_clipboard.pendingClipboardReads() == 0)
      m_running = false;
    return;
  }
  const auto activeCount =
      std::ranges::count_if(m_operations.operations(), [](const auto& operation) { return !operation.finished; });
  showDialog(
      "Quit Nythera Files?",
      "Quitting will stop "
          + std::to_string(activeCount)
          + (activeCount == 1 ? " active file operation. Incomplete staged copies will be removed."
                              : " active file operations. Incomplete staged copies will be removed."),
      {{"Cancel", 0, filemanager::DialogChoiceStyle::Cancel}, {"Quit", 1, filemanager::DialogChoiceStyle::Destructive}},
      [this](int choice) {
        if (choice != 1)
          return;
        for (const auto& operation : m_operations.operations())
          if (!operation.finished)
            m_operations.cancel(operation.id);
        m_quitting = true;
        if (m_surface && m_windowOpen)
          performWindowClose();
        if (!m_operations.active() && m_clipboard.pendingClipboardReads() == 0)
          m_running = false;
      },
      parent
  );
}

std::optional<std::filesystem::path> FileManager::checksumTarget() const {
  const auto& tab = activeTab();
  if (!tab.capabilities().canChecksum
      || !tab.selectedPath()
      || !tab.isPathSelected(tab.selectedPath()->string())
      || tab.selectionCount() != 1
      || tab.session.loading()
      || tab.session.browsingTrash())
    return std::nullopt;
  if (tab.hasActiveAdminSession() && !filemanager::userCanReadPath(*tab.selectedPath())) {
    const auto entry = std::ranges::find(tab.session.entries(), *tab.selectedPath(), &FileEntry::absPath);
    if (entry != tab.session.entries().end()
        && !entry->isDir
        && !entry->isSymlink
        && !entry->type.starts_with("inode/"))
      return tab.selectedPath();
    return std::nullopt;
  }
  return filemanager::checksum::eligibleSelection(*tab.selectedPath(), 1, true) ? tab.selectedPath() : std::nullopt;
}

ContextMenuControlEntry FileManager::checksumMenuEntry() const {
  return filemanager::ChecksumDialogController::menuEntry(checksumTarget().has_value());
}

void FileManager::showChecksumDialog() {
  const auto target = checksumTarget();
  if (!target)
    return;
  auto& tab = activeTab();
  filemanager::ChecksumDialogController::ProtectedChecksum protectedChecksum;
  if (tab.hasActiveAdminSession() && !filemanager::userCanReadPath(*target)) {
    protectedChecksum = [this, id = tab.id, generation = tab.adminSession.sessionGeneration(), path = *target](
                            auto algorithm
                        ) -> std::optional<filemanager::AdminSessionClient::OperationTransport> {
      auto* origin = m_tabs.findTab(id);
      if (!origin || !origin->hasActiveAdminSession() || origin->adminSession.sessionGeneration() != generation)
        return std::nullopt;
      return origin->adminSession.runOperation(
          {.kind = filemanager::file_operation_engine::Kind::ProtectedChecksum,
           .destination = path.string(),
           .contentRevision = std::to_string(static_cast<unsigned>(algorithm))},
          generation
      );
    };
  }
  m_checksumDialog.show(*target, std::move(protectedChecksum));
}

void FileManager::showDialog(
    std::string title, std::string message, std::vector<filemanager::DialogChoice> choices,
    std::function<void(int)> response, ToplevelSurface* parent, filemanager::DialogStyle style
) {
  m_modalDialog.showDialog(
      std::move(title), std::move(message), std::move(choices), std::move(response), parent, std::nullopt, style
  );
}

void FileManager::closeDialog(int response) { m_modalDialog.closeDialog(response); }

void FileManager::syncTooltipHover() {
  m_dispatcher.syncPointerHover();
  const auto column = m_filePointerX ? activeListHeader().columnAt(*m_filePointerX) : std::nullopt;
  if (column != m_hoveredFileColumn) {
    m_hoveredFileColumn = column;
    if (m_dispatcher.hoveredArea())
      m_dispatcher.hoveredArea()->requestTooltipRefresh();
  }
  if (m_surface && !activeModalDialog().hoverTooltipsEnabled())
    TooltipManager::instance().onHoverChange(
        m_dispatcher.hoveredArea(), m_surface->xdgSurface(), m_wayland.outputForSurface(m_surface->wlSurface())
    );
}

void FileManager::handlePointer(const PointerEvent& event) {
  if (m_surface && event.surface == m_surface->wlSurface()) {
    if (event.type == PointerEvent::Type::Enter || event.type == PointerEvent::Type::Motion) {
      m_filePointerX = static_cast<float>(event.sx);
      TooltipManager::instance().setPointerPosition(*m_filePointerX, static_cast<float>(event.sy));
    }
    // Menu routing below can consume the leave before the main dispatcher sees it.
    if (event.type == PointerEvent::Type::Leave) {
      m_filePointerX.reset();
      m_dispatcher.pointerLeave();
    }
    if (event.type == PointerEvent::Type::Axis || (event.type == PointerEvent::Type::Button && event.pressed))
      TooltipManager::instance().forceDestroy();
  } else if (event.type == PointerEvent::Type::Enter) {
    m_filePointerX.reset();
    m_dispatcher.pointerLeave();
  }
  dispatchPointer(event);
  syncTooltipHover();
}

void FileManager::dispatchPointer(const PointerEvent& event) {
  if (m_patternDropdown && m_patternDropdown->isSelectDropdownOpen()) {
    if (m_patternDropdown->onPointerEvent(event))
      return;
    if (event.type == PointerEvent::Type::Button && event.pressed)
      m_patternDropdown->closeSelectDropdown();
  }
  if (m_editingLocation
      && m_locationInput != nullptr
      && m_surface
      && event.surface == m_surface->wlSurface()
      && event.type == PointerEvent::Type::Button
      && event.pressed
      && (event.button == BTN_LEFT || event.button == BTN_RIGHT)) {
    float inputX = 0.0F;
    float inputY = 0.0F;
    Node::absolutePosition(m_locationInput, inputX, inputY);
    if (filemanager::pointerOutsideRect(
            static_cast<float>(event.sx), static_cast<float>(event.sy), inputX, inputY, m_locationInput->width(),
            m_locationInput->height()
        ))
      deferCancelLocationEdit();
    else if (event.button == BTN_RIGHT && m_surface) {
      m_lastInputSerial = event.serial;
      openLocationContextMenu(static_cast<float>(event.sx), static_cast<float>(event.sy), false);
      return;
    }
  }
  if (event.type == PointerEvent::Type::Button && event.pressed && event.button == BTN_RIGHT)
    TooltipManager::instance().forceDestroy();
  if (m_menus.handlePointer(event))
    return;
  if (m_surface
      && event.surface == m_surface->wlSurface()
      && event.type == PointerEvent::Type::Button
      && event.button == BTN_RIGHT
      && event.pressed
      && !m_modalDialog.isOpen()) {
    for (Button* button : {m_backButton, m_forwardButton}) {
      if (!button)
        continue;
      float x = 0.0F, y = 0.0F;
      Node::absolutePosition(button, x, y);
      if (!filemanager::pointerOutsideRect(
              static_cast<float>(event.sx), static_cast<float>(event.sy), x, y, button->width(), button->height()
          )) {
        m_lastInputSerial = event.serial;
        openHistoryMenu(button == m_forwardButton, static_cast<float>(event.sx), static_cast<float>(event.sy));
        return;
      }
    }
  }
  if (event.type == PointerEvent::Type::Button && event.pressed)
    m_lastInputSerial = event.serial;
  if (m_modalDialog.isOpen()) {
    if (m_quickLookOpen
        && m_surface
        && event.surface == m_surface->wlSurface()
        && event.type == PointerEvent::Type::Button
        && event.pressed) {
      closeDialog(0);
      return;
    }
    activeModalDialog().handlePointer(event);
    return;
  }
  if (m_progressWindow.ownsSurface(event.surface)) {
    m_progressWindow.handlePointer(event);
    return;
  }
  if (!m_surface || event.surface != m_surface->wlSurface())
    return;
  if ((event.type == PointerEvent::Type::Button && event.pressed) || event.type == PointerEvent::Type::Axis)
    recordAdminTabUserActivity(activeTab());
  const auto x = static_cast<float>(event.sx), y = static_cast<float>(event.sy);
  if (m_renamePath
      && m_inlineEditArea
      && event.type == PointerEvent::Type::Button
      && event.pressed
      && (event.button == BTN_LEFT || event.button == BTN_RIGHT)) {
    float editorX = 0.0F;
    float editorY = 0.0F;
    Node::absolutePosition(m_inlineEditArea, editorX, editorY);
    if (filemanager::pointerOutsideRect(
            x, y, editorX, editorY, m_inlineEditArea->width(), m_inlineEditArea->height()
        )) {
      m_dispatcher.setFocus(m_inlineEditArea);
      m_dispatcher.keyEvent(XKB_KEY_Return, 0, 0, true, false);
      if (m_renamePath)
        cancelRename();
    }
  }
  if (m_transfers.isDraggingFiles() && !m_transfer.dragging() && m_transfers.handleFileDragPointer(event, x, y))
    return;
  if (m_tabBar.handlePointer(event, x, y))
    return;
  if (handleSplitPointer(event, x, y))
    return;
  const bool browsingNetwork = activeTab().session.browsingNetwork();
  for (const auto& slot : m_paneSlots) {
    auto* explorer = slot.networkExplorer;
    if (!explorer || !explorer->visible() || !slot.container || !slot.container->visible())
      continue;
    const bool overDivider = explorer->overListDivider(x, y);
    if (explorer->handlePointer(event, (m_keyboardModifiers & KeyMod::Ctrl) != 0, m_dispatcher)) {
      if (overDivider && m_pointerSerial)
        m_wayland.setCursorShape(m_pointerSerial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE);
      return;
    }
  }
  for (const auto& slot : m_paneSlots) {
    if (slot.paneId != filemanager::kInvalidTabId
        && slot.listHeaderNode != nullptr
        && slot.listHeaderNode->visible()
        && slot.listHeader != nullptr
        && slot.listHeader->handlePointer(event, x, y))
      return;
  }
  if (event.type == PointerEvent::Type::Axis
      && (event.axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL
          || (event.axis == WL_POINTER_AXIS_VERTICAL_SCROLL && (m_keyboardModifiers & KeyMod::Shift)))) {
    const InputArea::PointerData scroll{
        .axis = event.axis,
        .axisSource = event.axisSource,
        .axisValue = event.axisValue,
        .axisDiscrete = event.axisDiscrete,
        .axisValue120 = event.axisValue120,
        .axisLines = event.axisLines,
    };
    for (const auto& slot : m_paneSlots) {
      if (slot.paneId == filemanager::kInvalidTabId
          || slot.grid == nullptr
          || slot.listHeader == nullptr
          || slot.listingRow == nullptr
          || !slot.listingRow->visible())
        continue;
      if ((slot.grid->containsScenePoint(x, y) || slot.listHeader->headerAt(x, y))
          && slot.listHeader->scrollHorizontally(scroll.scrollDelta(32.0F)))
        return;
    }
  }
  if (m_statusDivider && m_statusStrip) {
    float dx = 0.0F, dy = 0.0F;
    Node::absolutePosition(m_statusDivider, dx, dy);
    const bool over =
        x >= dx && x <= dx + m_statusDivider->width() && y >= dy - 2.0F && y <= dy + m_statusDivider->height() + 2.0F;
    if ((over || m_resizingStatus) && m_pointerSerial)
      m_wayland.setCursorShape(m_pointerSerial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE);
    if (over && (event.type == PointerEvent::Type::Motion || event.type == PointerEvent::Type::Enter)) {
      m_dispatcher.pointerLeave();
      m_statusDivider->setFill(
          colorSpecFromRole(ColorRole::Primary, m_resizingStatus ? 1.0F : kResizeDividerHoverOpacity)
      );
      m_surface->requestRedraw();
    } else if (!m_resizingStatus) {
      m_statusDivider->setFill(clearColorSpec());
    }
    if (m_resizingStatus)
      m_statusDivider->setFill(colorSpecFromRole(ColorRole::Primary));
    if (over && event.type == PointerEvent::Type::Button && event.button == BTN_LEFT && event.pressed) {
      m_dispatcher.cancelPointerCapture();
      m_resizingStatus = true;
      m_statusDragY = y;
      m_statusDragHeight = m_statusHeight;
      return;
    }
    if (m_resizingStatus && event.type == PointerEvent::Type::Motion) {
      m_statusHeight = std::clamp(m_statusDragHeight + m_statusDragY - y, kStatusMinHeight, kStatusMaxHeight);
      const float fontSize =
          12.0F + (m_statusHeight - kStatusMinHeight) * (10.0F / (kStatusMaxHeight - kStatusMinHeight));
      m_statusStrip->setMinHeight(m_statusHeight);
      m_statusStrip->setMaxHeight(m_statusHeight);
      m_statusStrip->setPadding(std::clamp((m_statusHeight - fontSize) * 0.5F, 2.0F, 7.0F), 10.0F);
      m_statusLabel->setFontSize(fontSize);
      m_statusDetailLabel->setFontSize(fontSize);
      m_networkCoverageLabel->setFontSize(fontSize);
      if (m_transferStatusIcon)
        m_transferStatusIcon->setGlyphSize(fontSize);
      if (m_transferStatusOpLabel)
        m_transferStatusOpLabel->setFontSize(fontSize);
      if (m_transferStatusPercentLabel)
        m_transferStatusPercentLabel->setFontSize(fontSize);
      if (m_transferStatusBytesLabel)
        m_transferStatusBytesLabel->setFontSize(fontSize);
      if (m_transferStatusSpeedLabel)
        m_transferStatusSpeedLabel->setFontSize(fontSize);
      m_searchBarController.setStatusFontSize(fontSize);
      m_surface->requestLayout();
      return;
    }
    if (m_resizingStatus && event.type == PointerEvent::Type::Button && event.button == BTN_LEFT && !event.pressed) {
      m_resizingStatus = false;
      (void)m_runtimeState.saveStatusHeight(m_statusHeight);
      m_dispatcher.cancelPointerCapture();
      return;
    }
  }
  if (event.type == PointerEvent::Type::Leave && (m_transfers.isDraggingFiles() || m_transfers.isDragPending())) {
    m_transfers.handlePointerLeaveDuringDrag();
    return;
  }
  if (event.type == PointerEvent::Type::Enter && event.serial)
    m_pointerSerial = event.serial;
  if ((m_transfer.dragging() && !m_transfer.dragDropped()) || m_transfers.isProtocolDragInside()) {
    if (event.type == PointerEvent::Type::Axis)
      m_transfers.handleAxisDuringProtocolDrag(event);
    return;
  }
  if (m_transfer.dragDropped() && (m_transfers.isDragPending() || m_transfers.isDraggingFiles()))
    cancelFileGesture();
  if (event.type == PointerEvent::Type::Axis
      && (m_keyboardModifiers & KeyMod::Ctrl)
      && !browsingNetwork
      && !m_transfers.isDragPending()
      && !m_transfers.isDraggingFiles()
      && !m_places.isReordering()
      && m_grid
      && !m_renamePath) {
    float gx = 0, gy = 0;
    Node::absolutePosition(m_grid, gx, gy);
    if (x >= gx && x < gx + m_grid->width() && y >= gy && y < gy + m_grid->height()) {
      const double delta = event.axisValue120 != 0 ? event.axisValue120
          : event.axisDiscrete != 0                ? event.axisDiscrete
                                                   : event.axisValue;
      if (delta != 0 && event.axis == 0) {
        adjustViewScale(
            activeListHeader().viewScale()
            + (delta < 0 ? filemanager::view_zoom::kStep : -filemanager::view_zoom::kStep)
        );
      }
      return;
    }
  }
  if (m_places.handleActiveReorderPointer(event, x, y, m_pointerSerial))
    return;
  if ((!isPointOverSplitCloseButton(x, y) || m_transfers.isDraggingFiles() || m_transfers.isDragPending())
      && m_transfers.handleFileDragPointer(event, x, y))
    return;
  if (!m_resizingSidebar && handlePreviewDivider(event, x, y))
    return;
  if (m_sidebarDivider != nullptr && m_sidebar != nullptr && m_sidebarDivider->visible()) {
    float dividerX = 0, dividerY = 0;
    Node::absolutePosition(m_sidebarDivider, dividerX, dividerY);
    const bool overDivider = x >= dividerX - 2.0F
        && x <= dividerX + m_sidebarDivider->width() + 2.0F
        && y >= dividerY
        && y <= dividerY + m_sidebarDivider->height();
    const bool feedback = overDivider || m_resizingSidebar;
    if (overDivider
        && !m_resizingSidebar
        && (event.type == PointerEvent::Type::Motion || event.type == PointerEvent::Type::Enter)) {
      m_dispatcher.pointerLeave();
      m_sidebarDivider->setFill(colorSpecFromRole(ColorRole::Primary, kResizeDividerHoverOpacity));
      if (m_pointerSerial)
        m_wayland.setCursorShape(m_pointerSerial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE);
      m_surface->requestRedraw();
      return;
    }
    m_sidebarDivider->setFill(
        feedback ? colorSpecFromRole(ColorRole::Primary, m_resizingSidebar ? 1.0F : kResizeDividerHoverOpacity)
                 : clearColorSpec()
    );
    if (m_resizingSidebar || overDivider) {
      m_sidebarDivider->setFill(
          colorSpecFromRole(ColorRole::Primary, m_resizingSidebar ? 1.0F : kResizeDividerHoverOpacity)
      );
      if (m_pointerSerial)
        m_wayland.setCursorShape(m_pointerSerial, WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE);
    }
    if (event.type == PointerEvent::Type::Button && event.button == BTN_LEFT && event.pressed && overDivider) {
      m_dispatcher.cancelPointerCapture();
      m_resizingSidebar = true;
      m_sidebarDragOffset = x;
      m_sidebarDragWidth = m_sidebar->width();
      return;
    }
    if (m_resizingSidebar && event.type == PointerEvent::Type::Motion) {
      const float maxWidth =
          std::min(kSidebarMaxWidth, std::max(kSidebarMinWidth, static_cast<float>(m_surface->width()) - 300));
      // Both coordinates are surface-local logical pixels. Apply one delta from
      // the press, independent of layout origin, render scale and intermediate clamps.
      m_sidebarWidth = std::clamp(m_sidebarDragWidth + x - m_sidebarDragOffset, kSidebarMinWidth, maxWidth);
      m_sidebar->setMinWidth(m_sidebarWidth);
      m_sidebar->setMaxWidth(m_sidebarWidth);
      m_places.updateCapacityBarWidths(m_sidebarWidth);
      m_surface->requestLayout();
      return;
    }
    if (m_resizingSidebar && event.type == PointerEvent::Type::Button && event.button == BTN_LEFT && !event.pressed) {
      m_resizingSidebar = false;
      (void)m_runtimeState.saveSidebarWidth(m_sidebarWidth);
      m_dispatcher.cancelPointerCapture();
      return;
    }
  }
  if (m_selection.handleActiveRubberBandPointer(event, x, y))
    return;
  if ((event.type == PointerEvent::Type::Button && event.pressed) && m_selection.focusVisible()) {
    m_selection.setFocusVisible(false);
    if (m_grid)
      m_grid->notifyDataChanged();
  }

  if (m_places.tryBeginReorderPress(event, x, y))
    return;
  if (event.type == PointerEvent::Type::Button
      && event.button == BTN_LEFT
      && event.pressed
      && !isPointOverSplitCloseButton(x, y)
      && m_selection.handleDragPressSelection(x, y, event.serial))
    return;
  if (!browsingNetwork
      && event.type == PointerEvent::Type::Button
      && event.button == BTN_LEFT
      && event.pressed
      && !isPointOverSplitCloseButton(x, y)
      && m_selection.tryBeginRubberBand(x, y))
    return;
  switch (event.type) {
  case PointerEvent::Type::Enter:
    m_dispatcher.pointerEnter(x, y, event.serial);
    break;
  case PointerEvent::Type::Leave:
    m_dispatcher.pointerLeave();
    break;
  case PointerEvent::Type::Motion:
    m_dispatcher.pointerMotion(x, y, event.serial);
    break;
  case PointerEvent::Type::Button:
    if (event.button == BTN_LEFT || event.button == BTN_RIGHT || event.button == BTN_MIDDLE) {
      if (event.pressed && event.button == BTN_LEFT)
        m_selection.recordPointerClickTime(event.time);
      m_dispatcher.pointerButton(x, y, event.button, event.pressed, event.serial, event.time, false);
      // The virtual canvas only covers populated rows. The remainder of the
      // grid viewport still belongs to the directory background.
      if (!browsingNetwork && event.button == BTN_RIGHT && event.pressed && m_grid && !m_menus.isContextMenuOpen()) {
        float gridX = 0.0F;
        float gridY = 0.0F;
        Node::absolutePosition(m_grid, gridX, gridY);
        if (x >= gridX && x < gridX + m_grid->width() && y >= gridY && y < gridY + m_grid->height())
          m_menus.openEmptyContextMenu(x, y);
      }
    }
    break;
  case PointerEvent::Type::Axis:
    m_dispatcher.pointerAxis(
        x, y, event.axis, event.axisSource, event.axisValue, event.axisDiscrete, event.axisValue120, event.axisLines,
        event.axisGestureSerial
    );
    break;
  }
}

void FileManager::openLocationContextMenu(float x, float y, bool highlightOnOpen) {
  using namespace filemanager::menu_id;
  if (m_locationInput == nullptr)
    return;
  const bool selected = m_locationInput->hasTextSelection();
  const bool hasClipboardText = m_transfer.selectionOffersText();
  std::vector<ContextMenuControlEntry> entries{
      {.id = kLocationCut, .label = "Cut", .enabled = selected && !m_locationInput->readOnly()},
      {.id = kLocationCopy, .label = "Copy", .enabled = selected},
      {.id = kLocationPaste,
       .label = "Paste",
       .enabled = hasClipboardText && !m_locationInput->readOnly(),
       .actionIconNames = {"edit-paste-symbolic", "edit-paste"},
       .actionGlyph = "U+EA6F"},
      {.id = kLocationSelectAll, .label = "Select All", .enabled = !m_locationInput->value().empty()},
  };
  m_menus.openColumnHeaderMenu(std::move(entries), x, y, highlightOnOpen);
}

void FileManager::openFocusedContextMenu() {
  m_wayland.stopKeyRepeat();
  InputArea* focused = m_dispatcher.focusedArea();
  if (focused != nullptr && isNodeDescendantOf(focused, m_sidebar)) {
    for (const auto& [button, place] : m_places.placeRows()) {
      if (button != nullptr && button->inputArea() == focused) {
        float x = 0.0F;
        float y = 0.0F;
        Node::absolutePosition(button, x, y);
        m_menus.setNextPlacesHighlightOnOpen(true);
        m_places.openPlaceMenu(place, x + std::min(24.0F, button->width() * 0.5F), y + button->height() * 0.5F);
        m_menus.setNextPlacesHighlightOnOpen(false);
        return;
      }
    }
  }
  if (m_grid == nullptr)
    return;
  m_selection.setFocusVisible(true);
  m_dispatcher.setFocus(m_grid->focusArea());
  float gx = 0.0F;
  float gy = 0.0F;
  Node::absolutePosition(m_grid, gx, gy);
  const float defaultX = gx + m_grid->width() * 0.5F;
  const float defaultY = gy + m_grid->height() * 0.5F;
  const auto selected = m_grid->selectedIndex();
  if (selected.has_value() && *selected < activeSession().entries().size()) {
    float ax = defaultX;
    float ay = defaultY;
    (void)m_grid->absoluteAnchorForIndex(*selected, ax, ay);
    m_menus.openContextMenu(*selected, ax, ay, true);
  } else {
    m_menus.openEmptyContextMenu(defaultX, defaultY, true);
  }
}

bool FileManager::handleSidebarKeyboardNavigation(std::uint32_t sym, std::uint32_t mods) {
  if (mods != 0U || m_sidebar == nullptr || (!KeySymbol::isUp(sym) && !KeySymbol::isDown(sym)))
    return false;
  InputArea* focused = m_dispatcher.focusedArea();
  if (focused == nullptr || !isNodeDescendantOf(focused, m_sidebar))
    return false;
  std::vector<InputArea*> targets;
  collectFocusableDescendants(m_sidebar, targets);
  if (targets.empty())
    return false;
  const auto it = std::ranges::find(targets, focused);
  if (it == targets.end())
    return false;
  const auto idx = static_cast<std::size_t>(it - targets.begin());
  if (KeySymbol::isUp(sym) && idx > 0)
    m_dispatcher.setFocus(targets[idx - 1]);
  else if (KeySymbol::isDown(sym) && idx + 1 < targets.size())
    m_dispatcher.setFocus(targets[idx + 1]);
  if (m_surface)
    m_surface->requestRedraw();
  return true;
}

void FileManager::handleKeyboard(const KeyboardEvent& event) {
  if (!m_surface || m_wayland.lastKeyboardSurface() != m_surface->wlSurface())
    return;
  handleWindowKeyEvent(event);
}

void FileManager::handleWindowKeyEvent(const KeyboardEvent& event) {
  if (!event.pressed) {
    m_dispatcher.keyEvent(event.sym, event.utf32, event.modifiers, false, event.preedit, false);
    return;
  }
  if (event.preedit) {
    if (m_dispatcher.focusedArea() != nullptr && m_dispatcher.focusedArea()->textInputClient() != nullptr)
      m_dispatcher.keyEvent(event.sym, event.utf32, event.modifiers, true, true, false);
    return;
  }
  if (!event.repeat)
    recordAdminTabUserActivity(activeTab());

  const std::uint32_t mods = event.modifiers & (KeyMod::Ctrl | KeyMod::Shift | KeyMod::Alt | KeyMod::Super);
  InputArea* focused = m_dispatcher.focusedArea();
  const bool inLocationEdit =
      m_locationInput != nullptr && m_editingLocation && focused == m_locationInput->inputArea();
  const bool inInlineRename = m_inlineEditArea != nullptr && focused == m_inlineEditArea;

  using namespace filemanager::shortcuts;
  const KeyChord chord = normalize({event.sym, mods});
  const auto* shortcut = resolve(m_settings.shortcutActions(), m_settings.shortcutOverrides(), chord);
  const bool inSearch = m_searchBarController.ownsFocusedInput(focused);
  const bool inText = focused && focused->textInputClient();
  const bool gridIsFocused = focused == nullptr || (m_grid != nullptr && focused == m_grid->focusArea());

  if ((shortcut
       && shortcut->command == Cancel
       && (!inText || !isEditorKey(chord) || chord == KeyChord{XKB_KEY_Escape, 0}))
      || (event.sym == XKB_KEY_Escape
          && mods == 0U
          && (m_renamePath
              || m_inlineEditArea
              || m_editingLocation
              || activeTab().patternSelection.isOpen()
              || m_transfer.dragging()
              || hasActiveGesture()
              || m_menus.isContextMenuOpen()))) {
    if (event.repeat)
      return;
    m_quitConfirmation = false;
    m_selection.clearTypeahead();
    if (m_menus.isContextMenuOpen()) {
      m_menus.closeContextMenu();
      return;
    }
    if (inInlineRename) {
      m_dispatcher.keyEvent(XKB_KEY_Escape, 0, 0, true, false);
      return;
    }
    if (m_renamePath) {
      cancelRename();
      return;
    }
    if (m_inlineEditArea) {
      m_dispatcher.keyEvent(XKB_KEY_Escape, 0, 0, true, false);
      return;
    }
    if (m_editingLocation) {
      setLocationEditMode(false);
      return;
    }
    if (m_transfer.dragging() && !m_transfer.dragDropped()) {
      m_transfer.cancelDrag();
      return;
    }
    if (hasActiveGesture()) {
      m_selection.cancelRubberBand();
      if (activeListHeader().gestureActive()) {
        m_dispatcher.cancelPointerCapture();
        cancelAllListHeaderGestures();
      }
      if (m_tabBar.gestureActive()) {
        m_dispatcher.cancelPointerCapture();
        m_tabBar.cancelGesture();
      }
      m_resizingSidebar = m_resizingStatus = false;
      m_previewResize.reset();
      m_places.cancelGesture();
      m_transfers.cancelLocalDragState();
      return;
    }
    if (activeTab().patternSelection.isOpen()) {
      closePatternSelection();
      return;
    }
    if (activeSession().searchOpen()) {
      if (activeSession().search().status() == filemanager::FileSearchSession::Status::Searching)
        activeSession().stopSearch();
      else
        closeSearch();
      return;
    }
    if (activeTab().hasSelection())
      changeSelection(SelectionChange::None);
    m_clipboard.cancelCutSelection();
    return;
  }

  if (hasActiveGesture(false))
    return;

  if (shortcut
      && (shortcut->command == NextTab || shortcut->command == PreviousTab)
      && (!inText || allowedInText(shortcut->command, chord))) {
    if (m_renamePath)
      cancelRename();
    (void)activateRelativeTab(shortcut->command == NextTab ? 1 : -1);
    return;
  }

  if (shortcut && shortcut->command == Find && !inInlineRename && (!inText || allowedInText(Find, chord))) {
    if (!event.repeat)
      focusSearch();
    return;
  }

  if (shortcut
      && shortcut->command == filemanager::menu_id::kSelectByPattern
      && !inInlineRename
      && (!inText || allowedInText(shortcut->command, chord))) {
    if (!event.repeat)
      togglePatternSelection();
    return;
  }

  if (inSearch) {
    if (shortcut && shortcut->command == filemanager::menu_id::kRefresh && allowedInText(shortcut->command, chord)) {
      if (!event.repeat)
        activateContextMenuEntry({.id = filemanager::menu_id::kRefresh});
      return;
    }
    m_dispatcher.keyEvent(event.sym, event.utf32, event.modifiers, true, event.preedit, event.repeat);
    return;
  }

  if (inLocationEdit) {
    if (mods == 0U && KeySymbol::isTab(event.sym) && acceptLocationAutocompleteTab())
      return;
    if (shortcut && shortcut->command == Location && allowedInText(Location, chord)) {
      if (!event.repeat)
        m_locationInput->selectAll();
    } else if (mods == 0U && KeySymbol::isEnter(event.sym)) {
      if (!event.repeat)
        submitLocationInput(m_locationInput->value());
    } else if (chord == KeyChord{XKB_KEY_v, KeyMod::Ctrl} || (mods == KeyMod::Shift && event.sym == XKB_KEY_Insert)) {
      if (!event.repeat)
        pasteLocationFromClipboard();
    } else if ((mods == 0U && event.sym == XKB_KEY_Menu) || (mods == KeyMod::Shift && event.sym == XKB_KEY_F10)) {
      if (!event.repeat) {
        m_wayland.stopKeyRepeat();
        float x = 0.0F;
        float y = 0.0F;
        Node::absolutePosition(m_locationInput, x, y);
        openLocationContextMenu(x + 12.0F, y + m_locationInput->height(), true);
      }
    } else {
      m_dispatcher.keyEvent(event.sym, event.utf32, event.modifiers, event.pressed, event.preedit, event.repeat);
    }
    return;
  }

  if (inInlineRename) {
    if (KeySymbol::isTab(event.sym) && (mods == 0U || mods == KeyMod::Shift))
      return;
    if (event.sym == XKB_KEY_F2 || event.sym == XKB_KEY_Menu || event.sym == XKB_KEY_F10)
      return;
    m_dispatcher.keyEvent(event.sym, event.utf32, event.modifiers, event.pressed, event.preedit, event.repeat);
    return;
  }

  if (!shortcut && (mods == KeyMod::Shift || mods == KeyMod::Ctrl || mods == (KeyMod::Shift | KeyMod::Ctrl))) {
    // Shift extends the range and Ctrl moves the selection cursor for the
    // unmodified movement binding, unless that modified combination is assigned.
    const auto* movement = resolve(m_settings.shortcutActions(), m_settings.shortcutOverrides(), {chord.sym, 0});
    if (movement && isSelectionMovement(movement->command))
      shortcut = movement;
  }
  const bool controlNavigation = !gridIsFocused
      && mods == 0U
      && (KeySymbol::isEnter(chord.sym)
          || KeySymbol::isSpace(chord.sym)
          || KeySymbol::isUp(chord.sym)
          || KeySymbol::isDown(chord.sym)
          || KeySymbol::isLeft(chord.sym)
          || KeySymbol::isRight(chord.sym));
  if (shortcut && !inText && !controlNavigation && dispatchApplicationShortcut(*shortcut, event, gridIsFocused))
    return;

  if (KeybindMatcher::matches(KeybindAction::TabNext, event.sym, event.modifiers)
      || KeybindMatcher::matches(KeybindAction::TabPrevious, event.sym, event.modifiers)) {
    m_dispatcher.keyEvent(event.sym, event.utf32, event.modifiers, event.pressed, event.preedit, event.repeat);
    if (m_grid != nullptr && m_dispatcher.focusedArea() == m_grid->focusArea()) {
      m_selection.setFocusVisible(true);
      m_grid->notifyDataChanged();
      if (m_surface)
        m_surface->requestRedraw();
    }
    return;
  }

  if (!gridIsFocused) {
    if (handleSidebarKeyboardNavigation(event.sym, mods))
      return;
    m_dispatcher.keyEvent(event.sym, event.utf32, event.modifiers, event.pressed, event.preedit, event.repeat);
    return;
  }

  if (m_grid == nullptr)
    return;

  if ((mods & (KeyMod::Ctrl | KeyMod::Alt | KeyMod::Super)) == 0U && event.utf32 > 0x20U && event.utf32 != 0x7FU) {
    if (!event.repeat)
      (void)m_selection.handleTypeahead(event.utf32);
    return;
  }

  m_dispatcher.keyEvent(event.sym, event.utf32, event.modifiers, event.pressed, event.preedit, event.repeat);
}

bool FileManager::dispatchApplicationShortcut(
    const filemanager::shortcuts::Definition& shortcut, const KeyboardEvent& event, bool gridFocused
) {
  using namespace filemanager::shortcuts;
  using namespace filemanager::menu_id;
  const int command = shortcut.command;
  const bool gridAction = command == kFileOpen
      || command == kQuickLook
      || command == SelectSpace
      || command == AddSelectionRange
      || isSelectionMovement(command);
  if (gridAction && (!gridFocused || !m_grid))
    return false;
  if (event.repeat && !shortcut.repeat)
    return true;

  if (shortcut.route == Route::ExternalTool || shortcut.route == Route::Custom) {
    m_menus.activateShortcut(shortcut);
    return true;
  }

  if (shortcut.route == Route::Places) {
    const auto& rows = m_places.placeRows();
    const auto* focused = m_dispatcher.focusedArea();
    const auto found = std::ranges::find_if(rows, [focused](const auto& row) {
      return row.first && row.first->inputArea() == focused;
    });
    m_menus.activatePlaceShortcut(command, found == rows.end() ? nullptr : &found->second);
    return true;
  }

  if (isSelectionMovement(command)) {
    constexpr std::array keys{XKB_KEY_Up,   XKB_KEY_Down, XKB_KEY_Left,    XKB_KEY_Right,
                              XKB_KEY_Home, XKB_KEY_End,  XKB_KEY_Page_Up, XKB_KEY_Page_Down};
    const auto mods = event.modifiers & (KeyMod::Ctrl | KeyMod::Shift);
    const bool inherited =
        resolve(m_settings.shortcutActions(), m_settings.shortcutOverrides(), {event.sym, event.modifiers})
        != &shortcut;
    (void)m_selection.navigateByKeyboard(keys[static_cast<std::size_t>(command - SelectionUp)], inherited ? mods : 0);
    return true;
  }

  if (command >= Tab1 && command <= LastTab) {
    if (m_renamePath)
      cancelRename();
    const auto index = static_cast<std::size_t>(command - Tab1);
    if (command == LastTab && !m_tabs.tabs().empty())
      (void)activateTab(m_tabs.tabs().back()->id);
    else if (index < m_tabs.tabs().size())
      (void)activateTab(m_tabs.tabs()[index]->id);
    return true;
  }

  if (command >= MenuBar && command <= HelpMenu) {
    m_wayland.stopKeyRepeat();
    (void)m_menus.openApplicationMenuFromKeyboard(
        command == MenuBar ? 0 : static_cast<std::size_t>(command - FileMenu)
    );
    return true;
  }

  switch (command) {
  case Location:
    setLocationEditMode(true);
    return true;
  case ContextMenu:
    openFocusedContextMenu();
    return true;
  case Parent:
    navigateUp();
    return true;
  case Back:
    navigateBack();
    return true;
  case Forward:
    navigateForward();
    return true;
  case Home:
    navigate(std::filesystem::path(g_get_home_dir()));
    return true;
  case Preview:
    togglePreviewPane();
    return true;
  case DuplicateTab:
    (void)duplicateTab(activeTab().id);
    return true;
  case CloseOtherTabs:
    (void)closeOtherTabs(activeTab().id);
    return true;
  case CloseTabsRight:
    (void)closeTabsToRight(activeTab().id);
    return true;
  case CopyPath: {
    const auto paths = selectedPaths();
    if (paths.size() == 1)
      writeDesktopClipboard(paths.front(), "text/plain;charset=utf-8");
    else if (paths.empty())
      writeDesktopClipboard(activeSession().path().string(), "text/plain;charset=utf-8");
    return true;
  }
  case kQuickLook: {
    const auto chord = normalize({event.sym, event.modifiers});
    if (chord == KeyChord{XKB_KEY_space, 0} && m_selection.isTypeaheadActive(std::chrono::milliseconds(800)))
      (void)m_selection.handleTypeahead(' ');
    else if (!openQuickLook() && chord == KeyChord{XKB_KEY_space, 0})
      (void)m_selection.handleSpaceSelection(0);
    return true;
  }
  case SearchScopeMenu:
    m_searchBarController.openScopeMenu();
    return true;
  case SearchModeMenu:
    m_searchBarController.openModeMenu();
    return true;
  case SearchHistoryMenu:
    m_searchBarController.openHistoryMenu();
    return true;
  case AddSelectionRange:
    (void)m_selection.handleSpaceSelection(KeyMod::Ctrl | KeyMod::Shift);
    return true;
  case SelectSpace: {
    // The two legacy bindings have different selection semantics. Alternate
    // chords inherit the semantics of the slot they replace.
    const auto& keys = effective(shortcut, m_settings.shortcutOverrides());
    const auto chord = normalize({event.sym, event.modifiers});
    (void)m_selection.handleSpaceSelection(keys[0] == chord ? KeyMod::Ctrl : KeyMod::Shift);
    return true;
  }
  case kNewTab:
  case kReopenClosedTab:
  case kCloseTab:
    if (m_renamePath)
      cancelRename();
    break;
  case kFileNewWindow:
    if (m_places.hasActiveDeviceOperations()) {
      setStatus("Wait for the device operation to finish");
      return true;
    }
    break;
  case kTrash:
    if (activeTab().administratorBrowsing) {
      activateContextMenuEntry({.id = kDeletePermanently});
      return true;
    }
    break;
  default:
    break;
  }
  // Existing commands already validate eligibility in their dispatchers.
  // Keep their established keyboard feedback and archive behaviour.
  switch (command) {
  case kFileOpen:
  case kFileProperties:
  case kCopy:
  case kCut:
  case kPaste:
  case kRename:
  case kDeletePermanently:
  case kTrash:
  case kCreateFolder:
  case kRefresh:
  case kShowHidden:
  case kZoomIn:
  case kZoomOut:
  case kResetZoom:
  case kToggleViewMode:
    activateContextMenuEntry({.id = command});
    return true;
  default:
    break;
  }
  m_menus.activateShortcut(shortcut);
  return true;
}

std::filesystem::path FileManager::defaultTabPath() {
  try {
    return std::filesystem::path(filemanager::startupPath(""));
  } catch (const std::exception&) {
    std::error_code error;
    const auto cwd = std::filesystem::current_path(error);
    return error ? std::filesystem::path("/") : cwd;
  }
}

filemanager::TabId FileManager::openNewTab() {
  return openFolderInNewTab(resolveNewTabPath(), !m_openTabsInBackground);
}

filemanager::TabId FileManager::openFolderInNewTab(const std::filesystem::path& path, bool activate) {
  if (path.empty())
    return filemanager::kInvalidTabId;
  return m_tabs.openTab(path, directoryViewForPath(path), activate, newTabInsertIndex());
}

filemanager::TabId FileManager::duplicateTab(filemanager::TabId tabId) { return m_tabs.duplicateTab(tabId); }

bool FileManager::activateTab(filemanager::TabId tabId) { return m_tabs.activateTab(tabId); }

bool FileManager::activateRelativeTab(int delta) { return m_tabs.activateRelative(delta); }

bool FileManager::closeTab(filemanager::TabId tabId) {
  const auto* tab = m_tabs.findTab(tabId);
  const bool closesProperties = m_propertiesWindow && tab && m_propertiesWindow->usesAdministratorTab(*tab);
  if (!m_tabs.closeTab(tabId))
    return false;
  if (closesProperties)
    m_propertiesWindow->close();
  return true;
}

bool FileManager::closeOtherTabs(filemanager::TabId keepTabId) { return m_tabs.closeOtherTabs(keepTabId); }

bool FileManager::closeTabsToRight(filemanager::TabId pivotTabId) { return m_tabs.closeTabsToRight(pivotTabId); }

filemanager::TabId FileManager::reopenClosedTab() { return m_tabs.reopenClosedTab(); }

void FileManager::setAlwaysShowTabBar(bool show) {
  m_alwaysShowTabBar = show;
  if (!m_settings.setAlwaysShowTabBar(show))
    setStatus("Unable to save tab preferences");
  m_tabBar.markDirty();
  if (m_surface)
    m_surface->requestLayout();
}

void FileManager::setOpenTabsInBackground(bool background) {
  m_openTabsInBackground = background;
  if (!m_settings.setOpenTabsInBackground(background))
    setStatus("Unable to save tab preferences");
}

void FileManager::activatePointerMiddleItem(std::size_t index) {
  const auto& session = activeSession();
  const auto& entries = session.entries();
  if (index >= entries.size())
    return;
  if (m_renamePath || m_places.hasActiveDeviceOperations())
    return;
  const auto& entry = entries[index];
  if (!entry.isDir || session.browsingTrash() || session.browsingSmbServer())
    return;
  openFolderWithMiddleClick(
      session.browsingArchive() ? filemanager::BrowserLocation(session.path(), entry.absPath.native())
                                : filemanager::BrowserLocation(entry.absPath)
  );
}

void FileManager::syncNetworkExplorerViews() {
  const auto& snap = m_networkDiscovery.snapshot();
  for (const auto& slot : m_paneSlots) {
    if (slot.networkExplorer == nullptr)
      continue;
    const auto* pane = m_tabs.findTab(slot.paneId);
    if (pane != nullptr && pane->session.browsingNetwork()) {
      slot.networkExplorer->setZoomLevels(m_networkGridZoom, m_networkListZoom);
      slot.networkExplorer->setSnapshot(snap, m_networkDeviceLabels);
      slot.networkExplorer->setSelectedDeviceId(m_selectedNetworkDeviceId);
    }
  }
}

void FileManager::syncPreviewPaneMode() {
  const bool isNetwork = activeSession().browsingNetwork();
  if (m_filePreviewRoot != nullptr) {
    m_filePreviewRoot->setVisible(!isNetwork);
    m_filePreviewRoot->setParticipatesInLayout(!isNetwork);
  }
  if (m_networkPreviewRoot != nullptr) {
    m_networkPreviewRoot->setVisible(isNetwork);
    m_networkPreviewRoot->setParticipatesInLayout(isNetwork);
  }
}

void FileManager::openNetworkDeviceMenu(const std::string& deviceId, float x, float y) {
  using namespace filemanager::menu_id;
  const auto& devices = m_networkDiscovery.snapshot().devices;
  const auto device = std::ranges::find(devices, deviceId, &net::discovery::DiscoveredDevice::id);
  if (device == devices.end())
    return;
  const std::string key(filemanager::network::deviceLabelKey(*device));
  if (key.empty())
    return;

  std::vector<ContextMenuControlEntry> entries{{.id = kRenameNetworkDevice, .label = "Rename Device…"}};
  if (m_networkDeviceLabels.contains(key))
    entries.push_back({.id = kClearNetworkDeviceLabel, .label = "Clear Custom Label"});
  auto save = [this, key](std::string_view label) {
    if (!m_runtimeState.saveNetworkDeviceLabel(key, label)) {
      setStatus("Unable to save the network device label");
      return;
    }
    m_networkDeviceLabels = m_runtimeState.loadNetworkDeviceLabels();
    syncNetworkExplorerViews();
    if (m_surface) {
      m_surface->requestLayout();
      m_surface->requestRedraw();
    }
  };
  m_menus.openNetworkDeviceMenu(
      std::move(entries), x, y,
      [this, name = std::string(filemanager::network::presentedDeviceName(*device, m_networkDeviceLabels)),
       save](int id) {
        if (id == kClearNetworkDeviceLabel) {
          save({});
        } else if (id == kRenameNetworkDevice) {
          m_modalDialog.textPrompt(
              "Rename Network Device",
              "Enter a custom label for " + name + ". Leave it blank to use the discovered name.", false,
              [save](std::optional<std::string> response) {
                if (response)
                  save(StringUtils::trim(*response));
              }
          );
        }
      }
  );
}

void FileManager::handleNetworkDeviceSelected(const std::string& deviceId) {
  m_selectedNetworkDeviceId = deviceId;
  m_enumeratingNetworkSmb = false;
  m_networkPreviewStatus.clear();

  const auto& snap = m_networkDiscovery.snapshot();
  std::optional<net::discovery::DiscoveredDevice> selected;
  for (const auto& dev : snap.devices) {
    if (dev.id == deviceId) {
      selected = dev;
      break;
    }
  }
  m_networkDevicePreview.setDevice(std::move(selected), snap.adapters, false, {});
  for (const auto& slot : m_paneSlots) {
    if (slot.networkExplorer == nullptr)
      continue;
    const auto* pane = m_tabs.findTab(slot.paneId);
    if (pane != nullptr && pane->session.browsingNetwork()) {
      slot.networkExplorer->setSelectedDeviceId(deviceId);
    }
  }

  if (m_settings.previewMode() == filemanager::PreviewMode::Hidden) {
    setPreviewMode(m_lastVisiblePreviewMode);
  } else if (m_surface) {
    m_surface->requestLayout();
    m_surface->requestRedraw();
  }
}

void FileManager::handleNetworkDeviceActivated(const std::string& deviceId) {
  const auto& snap = m_networkDiscovery.snapshot();
  for (const auto& dev : snap.devices) {
    if (dev.id != deviceId)
      continue;
    switch (filemanager::network::decideDeviceActivation(dev)) {
    case filemanager::network::DeviceActivationAction::OpenSingleDestination:
      openNetworkDestination(dev.destinations.front());
      return;
    case filemanager::network::DeviceActivationAction::ShowMultipleDestinationsInPreview:
    case filemanager::network::DeviceActivationAction::ShowInfrastructureInPreview:
    case filemanager::network::DeviceActivationAction::ShowInfoInPreview:
      handleNetworkDeviceSelected(deviceId);
      return;
    }
  }
}

void FileManager::openNetworkDestination(const net::discovery::FilesystemDestination& dest) {
  if (!filemanager::smbServerHost(dest.uri).empty()) {
    navigate(dest.uri);
    return;
  }
  setStatus("Opening " + (dest.label.empty() ? dest.uri : dest.label) + "…");
  m_shareOpener.openDestination(
      dest, m_places.discoverPlaces(),
      [this](std::optional<std::filesystem::path> localPath, const std::string& error) {
        if (localPath.has_value() && !localPath->empty()) {
          navigateLocation(filemanager::BrowserLocation(*localPath));
        } else if (!error.empty()) {
          setStatus(error);
        } else {
          setStatus("Mount cancelled");
        }
      }
  );
}

void FileManager::browseNetworkDeviceSmbShares(const net::discovery::DiscoveredDevice& device) {
  std::string host;
  if (!device.ipv4Addresses.empty()) {
    host = device.ipv4Addresses.front();
  } else if (!device.hostnames.empty()) {
    host = device.hostnames.front();
  }
  if (host.empty())
    return;

  m_enumeratingNetworkSmb = true;
  m_networkPreviewStatus.clear();
  const auto& snap = m_networkDiscovery.snapshot();
  m_networkDevicePreview.setDevice(device, snap.adapters, true, {});

  m_shareOpener.enumerateSmbShares(
      "smb://" + host + "/",
      [this,
       deviceId = device.id](std::vector<net::discovery::FilesystemDestination> shares, const std::string& error) {
        m_enumeratingNetworkSmb = false;
        const auto& currentSnap = m_networkDiscovery.snapshot();
        std::optional<net::discovery::DiscoveredDevice> target;
        for (const auto& d : currentSnap.devices) {
          if (d.id == deviceId) {
            target = d;
            break;
          }
        }
        if (target.has_value() && error.empty() && !shares.empty()) {
          for (auto& s : shares) {
            const bool exists =
                std::ranges::any_of(target->destinations, [&s](const auto& existing) { return existing.uri == s.uri; });
            if (!exists) {
              target->destinations.push_back(std::move(s));
            }
          }
          m_networkPreviewStatus.clear();
        } else if (!error.empty()) {
          m_networkPreviewStatus = error;
        } else if (shares.empty()) {
          m_networkPreviewStatus = "No SMB shares advertised";
        }
        if (m_selectedNetworkDeviceId == deviceId) {
          m_networkDevicePreview.setDevice(std::move(target), currentSnap.adapters, false, m_networkPreviewStatus);
        }
        if (m_surface) {
          m_surface->requestLayout();
          m_surface->requestRedraw();
        }
      }
  );
}

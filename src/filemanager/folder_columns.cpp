// The ancestor-chain reconciliation and single-selection child column are
// adapted from Luciole's src/browser/miller_columns.cpp (aadff30).
// Copyright (c) 2026 noctalia-dev
// Luciole's MIT license is reproduced in src/filemanager/preview/LICENSE.luciole.
#include "filemanager/folder_columns.h"

#include "filemanager/tab_manager.h"
#include "ui/controls/flex.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/dialogs/file_entry_row.h"
#include "ui/dialogs/file_view_metrics.h"

#include <algorithm>
#include <ranges>
#include <utility>

namespace filemanager {
  namespace fs = std::filesystem;
  namespace {
    constexpr float kColumnWidth = 224.0F;
    constexpr std::size_t kMaxAncestors = 10;

    void setShown(Node& node, bool show) {
      node.setVisible(show);
      node.setParticipatesInLayout(show);
    }

    void setWidth(Flex& node, float width) {
      node.setMinWidth(width);
      node.setMaxWidth(width);
    }
  } // namespace

  void configureFolderColumnRow(FileEntryRow& row, float width) {
    constexpr std::array columns{FileColumn::Name};
    FileColumns widths;
    widths[FileColumn::Name] = std::max(0.0F, width - 2.0F * Style::spaceSm);
    row.setColumns(columns, widths);
  }

  struct FolderColumns::Column final : VirtualGridAdapter {
    Column(Flex& parent, const fs::path& directory, FolderColumns& owner)
        : host(parent), select(owner.m_select), filter(owner.m_filter),
          session(directory, callbacks(owner.m_requestLayout)) {
      auto container = std::make_unique<Flex>();
      container->setAlign(FlexAlign::Stretch);
      container->setFlexGrow(1.0F);
      frame = container.get();
      auto view = std::make_unique<VirtualGridView>();
      grid = view.get();
      grid->setColumns(1);
      grid->setFlexGrow(1.0F);
      grid->setSquareCells(false);
      grid->setRowGap(1.0F);
      grid->setFill(colorSpecFromRole(ColorRole::Surface, 0.72F));
      grid->setBorder(colorSpecFromRole(ColorRole::OutlineVariant, 0.26F), Style::borderWidth);
      grid->setRadius(Style::scaledRadiusMd(1.0F));
      grid->setAdapter(this);
      grid->setExcludeSubtreeFromTabOrder(true);
      container->addChild(std::move(view));
      host.addChild(std::move(container));
    }

    ~Column() override { host.removeChild(frame); }

    DirectorySession::Callbacks callbacks(const std::function<void()>& requestLayout) {
      const auto changed = [this, requestLayout] {
        refreshFilter();
        requestLayout();
      };
      return {
          .sortField = [this] { return sortField; },
          .sortOrder = [this] { return sortOrder; },
          .onEntriesLoaded = [changed](bool) { changed(); },
          .onEntriesChanged = changed,
          .onEntryChangedAt = [changed](std::size_t) { changed(); },
      };
    }

    void update(Renderer& currentRenderer, const TabViewState& view, fs::path pathEntry) {
      renderer = &currentRenderer;
      const bool enumerate = !started || session.showHidden() != view.showHidden;
      const bool resort = sortField != view.sortField
          || sortOrder != view.sortOrder
          || session.foldersFirst() != view.foldersFirst
          || session.hiddenLast() != view.hiddenLast;
      sortField = view.sortField;
      sortOrder = view.sortOrder;
      session.setShowHidden(view.showHidden);
      session.setFoldersFirst(view.foldersFirst);
      session.setHiddenLast(view.hiddenLast);
      if (scale != view.viewScale) {
        scale = view.viewScale;
        grid->setCellHeight(fileViewMetrics(scale).listRowHeight);
        grid->setAdapter(nullptr);
        grid->setAdapter(this);
      }
      if (highlighted != pathEntry) {
        highlighted = std::move(pathEntry);
        grid->notifyDataChanged();
        revealPath();
      }
      if (enumerate) {
        started = true;
        session.enumerate(session.path());
      } else if (resort) {
        session.sortEntries();
        refreshFilter();
      }
    }

    void refreshFilter() {
      if (filter) {
        visible.clear();
        const auto& entries = session.entries();
        for (std::size_t i = 0; i < entries.size(); ++i) {
          if (filter(entries[i]))
            visible.push_back(i);
        }
      }
      grid->notifyDataChanged();
      revealPath();
    }

    const FileEntry& entryAt(std::size_t index) const { return session.entries()[filter ? visible[index] : index]; }

    void revealPath() {
      if (highlighted.empty())
        return;
      for (std::size_t i = 0; i < itemCount(); ++i) {
        if (entryAt(i).absPath == highlighted) {
          grid->scrollToIndex(i);
          return;
        }
      }
    }

    std::size_t itemCount() const override { return filter ? visible.size() : session.entries().size(); }
    std::optional<bool> selectedState(std::size_t index) const override {
      return entryAt(index).absPath == highlighted;
    }
    std::unique_ptr<Node> createTile() override {
      auto row = std::make_unique<FileEntryRow>(1.0F, fileViewMetrics(scale).listIcon);
      row->setSelectionRoles(ColorRole::PrimaryContainer, ColorRole::OnPrimaryContainer);
      row->setAllowThumbnailsAndMetadata(false);
      return row;
    }
    void bindTile(Node& tile, std::size_t index, bool selected, bool hovered) override {
      if (renderer != nullptr) {
        auto& row = static_cast<FileEntryRow&>(tile);
        configureFolderColumnRow(row, tile.width());
        row.bind(*renderer, entryAt(index), index, tile.width(), selected, hovered, false);
      }
    }
    std::string itemTooltip(std::size_t index) const override {
      return sanitizeFilenameForDisplay(entryAt(index).name);
    }
    void onActivate(std::size_t index) override { select(session.path(), entryAt(index).absPath); }

    Flex& host;
    const SelectEntry& select;
    const EntryFilter& filter;
    std::vector<std::size_t> visible;
    DirectorySession session;
    Flex* frame = nullptr;
    VirtualGridView* grid = nullptr;
    Renderer* renderer = nullptr;
    fs::path highlighted;
    FileDialogSortField sortField = FileDialogSortField::Name;
    FileDialogSortOrder sortOrder = FileDialogSortOrder::Ascending;
    float scale = 0.0F;
    bool started = false;
  };

  FolderColumns::FolderColumns(Flex& row, SelectEntry select, std::function<void()> requestLayout, EntryFilter filter)
      : m_select(std::move(select)), m_filter(std::move(filter)), m_requestLayout(std::move(requestLayout)) {
    auto viewport = std::make_unique<Flex>();
    viewport->setAlign(FlexAlign::Stretch);
    auto scroll = std::make_unique<ScrollView>();
    scroll->setFlexGrow(1.0F);
    scroll->setOrientation(ScrollOrientation::Horizontal);
    scroll->setStickToBottom(true);
    scroll->setViewportPaddingH(0.0F);
    scroll->setViewportPaddingV(0.0F);
    scroll->content()->setDirection(FlexDirection::Horizontal);
    scroll->content()->setAlign(FlexAlign::Stretch);
    scroll->content()->setGap(2.0F);
    setShown(*viewport, false);
    m_ancestors = static_cast<ScrollView*>(viewport->addChild(std::move(scroll)));
    m_ancestorViewport = static_cast<Flex*>(row.addChild(std::move(viewport)));
  }

  FolderColumns::~FolderColumns() { clear(); }

  void FolderColumns::attachPreview(Flex& row) {
    auto preview = std::make_unique<Flex>();
    preview->setAlign(FlexAlign::Stretch);
    setShown(*preview, false);
    m_preview = static_cast<Flex*>(row.addChild(std::move(preview)));
  }

  void FolderColumns::appendAncestor(const fs::path& directory) {
    m_chain.push_back(std::make_unique<Column>(*m_ancestors->content(), directory, *this));
  }

  void FolderColumns::refreshFilter() {
    for (auto& column : m_chain)
      column->refreshFilter();
    if (m_child)
      m_child->refreshFilter();
  }

  void FolderColumns::clear() {
    m_child.reset();
    m_chain.clear();
    setShown(*m_ancestorViewport, false);
    if (m_preview != nullptr)
      setShown(*m_preview, false);
  }

  void FolderColumns::synchronize(Renderer& renderer, const BrowserTab& tab, float width, float height) {
    const auto& session = tab.session;
    if (!tab.viewState.columnMode
        || session.search().active()
        || session.browsingArchive()
        || session.browsingRecent()
        || session.browsingTrash()
        || tab.administratorBrowsing
        || tab.hasActiveAdminSession()
        || !session.path().is_absolute()) {
      clear();
      return;
    }

    // Reuse the common ancestor prefix when navigating across branches.
    std::vector<fs::path> ancestors;
    for (auto path = session.path(); path != path.root_path() && ancestors.size() < kMaxAncestors;) {
      path = path.parent_path();
      ancestors.push_back(path);
    }
    std::ranges::reverse(ancestors);
    std::size_t keep = 0;
    while (keep < m_chain.size() && keep < ancestors.size() && m_chain[keep]->session.path() == ancestors[keep])
      ++keep;
    const bool changed = keep != m_chain.size() || keep != ancestors.size();
    m_chain.resize(keep);
    for (std::size_t i = keep; i < ancestors.size(); ++i)
      appendAncestor(ancestors[i]);

    // Selecting a single directory exposes its contents while focus and file
    // commands stay in the current directory. Symlinks require activation.
    fs::path child;
    if (!session.loading() && tab.selectionCount() == 1 && tab.selectedPath()) {
      const auto& entries = session.entries();
      const auto selected = std::ranges::find(entries, *tab.selectedPath(), &FileEntry::absPath);
      if (selected != entries.end() && selected->isDir && !selected->isSymlink)
        child = selected->absPath;
    }
    if (m_child && m_child->session.path() != child)
      m_child.reset();
    if (!child.empty() && !m_child)
      m_child = std::make_unique<Column>(*m_preview, child, *this);

    const auto& view = tab.viewState;
    for (std::size_t i = 0; i < m_chain.size(); ++i)
      m_chain[i]->update(renderer, view, i + 1 < ancestors.size() ? ancestors[i + 1] : session.path());
    if (m_child)
      m_child->update(renderer, view, {});

    setShown(*m_ancestorViewport, !m_chain.empty());
    const float available = width * 0.44F;
    const float columnWidth = std::min(kColumnWidth, available);
    const float ancestorWidth = static_cast<float>(m_chain.size()) * (columnWidth + 2.0F) - 2.0F;
    const float left = std::min(ancestorWidth, available);
    setWidth(*m_ancestorViewport, std::max(0.0F, left));
    const float gutter = ancestorWidth > left + 0.5F ? m_ancestors->scrollbarGutter() : 0.0F;
    for (const auto& column : m_chain) {
      setWidth(*column->frame, columnWidth);
      const float columnHeight = std::max(1.0F, height - gutter);
      column->frame->setMinHeight(columnHeight);
      column->frame->setMaxHeight(columnHeight);
    }
    if (changed)
      m_ancestors->requestScrollToBottom();
    setShown(*m_preview, m_child != nullptr);
    setWidth(*m_preview, std::min(kColumnWidth, width * 0.30F));
  }
} // namespace filemanager

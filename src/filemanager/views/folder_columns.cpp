// The ancestor-chain reconciliation and single-selection child column are
// adapted from Luciole's src/browser/miller_columns.cpp (aadff30).
// Copyright (c) 2026 noctalia-dev
// Luciole's MIT license is reproduced in src/filemanager/preview/LICENSE.luciole.
#include "filemanager/views/folder_columns.h"

#include "cursor-shape-v1-client-protocol.h"
#include "filemanager/interaction/file_selection_colors.h"
#include "filemanager/views/file_view_zoom.h"
#include "filemanager/workspace/tab_manager.h"
#include "render/scene/input_area.h"
#include "ui/controls/box.h"
#include "ui/controls/flex.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/virtual_grid_view.h"
#include "ui/dialogs/file_entry_row.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <linux/input-event-codes.h>
#include <ranges>
#include <utility>

namespace filemanager {
  namespace fs = std::filesystem;
  namespace {
    constexpr float kDefaultColumnWidth = 224.0F;
    constexpr float kMinColumnWidth = 120.0F;
    constexpr float kMaxColumnWidth = 560.0F;
    constexpr float kMinActiveColumnWidth = 140.0F;
    constexpr float kAncestorDividerWidth = 6.0F;
    constexpr float kRowDividerWidth = 2.0F;
    constexpr float kDividerLineWidth = 2.0F;
    constexpr float kDividerVerticalInset = 4.0F;
    constexpr float kDividerHoverOpacity = 0.62F;
    constexpr std::uint32_t kDividerDoubleClickMs = 400U;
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

  struct FolderColumns::Divider {
    Divider(
        Flex& parent,
        float hitOutsetX,
        std::function<void()> onBeginDrag,
        std::function<void(float)> onDragDelta,
        std::function<void()> onResetWidth,
        std::function<void()> onRequestLayout
    )
        : host(parent),
          onBegin(std::move(onBeginDrag)),
          onDrag(std::move(onDragDelta)),
          onReset(std::move(onResetWidth)),
          requestLayout(std::move(onRequestLayout)) {
      auto container = std::make_unique<Flex>();
      container->setAlign(FlexAlign::Stretch);
      container->setClipChildren(false);
      slot = container.get();

      auto hit = std::make_unique<InputArea>();
      hit->setParticipatesInLayout(false);
      hit->setZIndex(10);
      hit->setAcceptedButtons(InputArea::buttonMask(BTN_LEFT));
      hit->setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_COL_RESIZE);
      if (hitOutsetX > 0.0F)
        hit->setHitTestOutset({.left = hitOutsetX, .right = hitOutsetX});
      area = hit.get();

      auto bar = std::make_unique<Box>();
      bar->setHitTestVisible(false);
      bar->setRadius(kDividerLineWidth * 0.5F);
      line = bar.get();
      hit->addChild(std::move(bar));

      area->setOnEnter([this](const InputArea::PointerData&) {
        updateLineFill();
        requestLayout();
      });
      area->setOnLeave([this] {
        updateLineFill();
        requestLayout();
      });
      area->setOnCancel([this] {
        dragging = false;
        updateLineFill();
        requestLayout();
      });
      area->setOnPress([this](const InputArea::PointerData& data) {
        if (data.button != BTN_LEFT)
          return;
        if (data.pressed) {
          const bool isDoubleClick = hasLastClick
              && (data.time - lastClickTime) <= kDividerDoubleClickMs
              && std::hypot(data.sceneX - lastClickX, data.sceneY - lastClickY)
                  < Style::dragStartThreshold;
          if (isDoubleClick) {
            hasLastClick = false;
            dragging = false;
            if (onReset)
              onReset();
            updateLineFill();
            requestLayout();
            return;
          }
          hasLastClick = true;
          lastClickTime = data.time;
          lastClickX = data.sceneX;
          lastClickY = data.sceneY;
          dragging = true;
          dragStartSceneX = data.sceneX;
          if (onBegin)
            onBegin();
          updateLineFill();
          requestLayout();
        } else {
          dragging = false;
          updateLineFill();
          requestLayout();
        }
      });
      area->setOnMotion([this](const InputArea::PointerData& data) {
        if (!dragging)
          return;
        float sceneX = 0.0F;
        float sceneY = 0.0F;
        Node::mapToScene(area, data.localX, data.localY, sceneX, sceneY);
        if (onDrag)
          onDrag(sceneX - dragStartSceneX);
        requestLayout();
      });

      container->addChild(std::move(hit));
      host.addChild(std::move(container));
      setShown(*slot, false);
    }

    ~Divider() {
      if (slot != nullptr)
        host.removeChild(slot);
    }

    void updateLineFill() const {
      if (line == nullptr || area == nullptr)
        return;
      if (dragging)
        line->setFill(colorSpecFromRole(ColorRole::Primary, 1.0F));
      else if (area->hovered())
        line->setFill(colorSpecFromRole(ColorRole::Primary, kDividerHoverOpacity));
      else
        line->setFill(clearColorSpec());
    }

    void cancelDrag() {
      if (!dragging)
        return;
      dragging = false;
      updateLineFill();
    }

    void layout(Renderer& renderer, float slotWidth, float height, bool shown) {
      setShown(*slot, shown);
      if (!shown) {
        cancelDrag();
        return;
      }
      setWidth(*slot, slotWidth);
      slot->setMinHeight(height);
      slot->setMaxHeight(height);
      area->setPosition(0.0F, 0.0F);
      area->setSize(slotWidth, height);
      const float lineX = (slotWidth - kDividerLineWidth) * 0.5F;
      const float lineH = std::max(0.0F, height - 2.0F * kDividerVerticalInset);
      line->setPosition(lineX, kDividerVerticalInset);
      line->setSize(kDividerLineWidth, lineH);
      updateLineFill();
      area->layout(renderer);
    }

    Flex& host;
    Flex* slot = nullptr;
    InputArea* area = nullptr;
    Box* line = nullptr;
    bool dragging = false;
    bool dragStartAtBottom = false;
    bool hasLastClick = false;
    std::uint32_t lastClickTime = 0;
    float lastClickX = 0.0F;
    float lastClickY = 0.0F;
    float dragStartSceneX = 0.0F;
    float dragStartWidth = 0.0F;
    float dragStartViewportWidth = 0.0F;
    std::function<void()> onBegin;
    std::function<void(float)> onDrag;
    std::function<void()> onReset;
    std::function<void()> requestLayout;
  };

  struct FolderColumns::Column final : VirtualGridAdapter {
    Column(Flex& parent, const fs::path& directory, FolderColumns& owner, bool withDivider)
        : host(parent),
          select(owner.m_select),
          filter(owner.m_filter),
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
      if (withDivider) {
        divider = std::make_unique<Divider>(
            parent,
            0.0F,
            [this] { divider->dragStartWidth = frame->width(); },
            [this, &owner](float delta) {
              const float newWidth =
                  std::clamp(divider->dragStartWidth + delta, kMinColumnWidth, kMaxColumnWidth);
              owner.m_columnWidths[session.path()] = newWidth;
              if (owner.m_ancestors != nullptr && owner.m_ancestorViewport != nullptr) {
                const float neededWidth = (frame->x() + newWidth + kAncestorDividerWidth)
                    - owner.m_ancestors->scrollOffset();
                if (neededWidth > owner.m_ancestorViewport->width()
                    && owner.m_ancestorViewport->width() < owner.m_lastHardMaxAncestors) {
                  const float minBudget = std::min(kMinColumnWidth, owner.m_lastHardMaxAncestors);
                  owner.m_ancestorViewportMaxWidth =
                      std::clamp(neededWidth, minBudget, owner.m_lastHardMaxAncestors);
                }
              }
            },
            [this, &owner] { owner.m_columnWidths.erase(session.path()); },
            owner.m_requestLayout
        );
      }
    }

    ~Column() override {
      divider.reset();
      host.removeChild(frame);
    }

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
        grid->setCellHeight(view_zoom::metrics(scale).listRowHeight);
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

    const FileEntry& entryAt(std::size_t index) const {
      return session.entries()[filter ? visible[index] : index];
    }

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

    std::size_t itemCount() const override {
      return filter ? visible.size() : session.entries().size();
    }
    std::optional<bool> selectedState(std::size_t index) const override {
      return entryAt(index).absPath == highlighted;
    }
    std::unique_ptr<Node> createTile() override {
      auto row = std::make_unique<FileEntryRow>(1.0F, view_zoom::metrics(scale).listIcon);
      row->setSelectionColors(
          colorSpecFromRole(ColorRole::PrimaryContainer),
          kFilledPrimarySelectionText
      );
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
    std::unique_ptr<Divider> divider;
    Renderer* renderer = nullptr;
    fs::path highlighted;
    FileDialogSortField sortField = FileDialogSortField::Name;
    FileDialogSortOrder sortOrder = FileDialogSortOrder::Ascending;
    float scale = 0.0F;
    bool started = false;
  };

  FolderColumns::FolderColumns(
      Flex& row,
      SelectEntry select,
      std::function<void()> requestLayout,
      EntryFilter filter
  )
      : m_select(std::move(select)),
        m_filter(std::move(filter)),
        m_requestLayout(std::move(requestLayout)) {
    auto viewport = std::make_unique<Flex>();
    viewport->setAlign(FlexAlign::Stretch);
    auto scroll = std::make_unique<ScrollView>();
    scroll->setFlexGrow(1.0F);
    scroll->setOrientation(ScrollOrientation::Horizontal);
    scroll->setViewportPaddingH(0.0F);
    scroll->setViewportPaddingV(0.0F);
    scroll->content()->setDirection(FlexDirection::Horizontal);
    scroll->content()->setAlign(FlexAlign::Stretch);
    scroll->content()->setGap(0.0F);
    setShown(*viewport, false);
    m_ancestors = static_cast<ScrollView*>(viewport->addChild(std::move(scroll)));
    m_ancestorViewport = static_cast<Flex*>(row.addChild(std::move(viewport)));

    m_ancestorDivider = std::make_unique<Divider>(
        row,
        2.0F,
        [this] {
          if (!m_chain.empty())
            m_ancestorDivider->dragStartWidth = m_chain.back()->frame->width();
          m_ancestorDivider->dragStartViewportWidth = m_ancestorViewport->width();
          m_ancestorDivider->dragStartAtBottom =
              m_ancestors->scrollOffset() >= m_ancestors->maxScrollOffset() - 1.0F;
        },
        [this](float delta) {
          if (m_chain.empty())
            return;
          const float effectiveDelta =
              std::min(delta, m_lastHardMaxAncestors - m_ancestorDivider->dragStartViewportWidth);
          const float newWidth = std::clamp(
              m_ancestorDivider->dragStartWidth + effectiveDelta,
              kMinColumnWidth,
              kMaxColumnWidth
          );
          m_columnWidths[m_chain.back()->session.path()] = newWidth;
          const float appliedDelta = newWidth - m_ancestorDivider->dragStartWidth;
          const float minBudget = std::min(kMinColumnWidth, m_lastHardMaxAncestors);
          m_ancestorViewportMaxWidth = std::clamp(
              m_ancestorDivider->dragStartViewportWidth + appliedDelta,
              minBudget,
              m_lastHardMaxAncestors
          );
          if (m_ancestorDivider->dragStartAtBottom && m_ancestors->scrollable())
            m_ancestors->requestScrollToBottom();
        },
        [this] {
          if (!m_chain.empty())
            m_columnWidths.erase(m_chain.back()->session.path());
          m_ancestorViewportMaxWidth.reset();
        },
        m_requestLayout
    );
  }

  FolderColumns::~FolderColumns() {
    clear();
    m_previewDivider.reset();
    m_ancestorDivider.reset();
  }

  void FolderColumns::attachPreview(Flex& row) {
    m_previewDivider = std::make_unique<Divider>(
        row,
        2.0F,
        [this] {
          m_previewDivider->dragStartWidth =
              m_preview != nullptr ? m_preview->width() : kDefaultColumnWidth;
        },
        [this](float delta) {
          if (!m_child)
            return;
          const float maxAllowed = std::clamp(m_lastMaxPreviewWidth, 0.0F, kMaxColumnWidth);
          const float minAllowed = std::min(kMinColumnWidth, maxAllowed);
          const float newWidth =
              std::clamp(m_previewDivider->dragStartWidth - delta, minAllowed, maxAllowed);
          m_columnWidths[m_child->session.path()] = newWidth;
          m_previewWidth = newWidth;
        },
        [this] {
          if (m_child)
            m_columnWidths.erase(m_child->session.path());
          m_previewWidth.reset();
        },
        m_requestLayout
    );
    auto preview = std::make_unique<Flex>();
    preview->setAlign(FlexAlign::Stretch);
    setShown(*preview, false);
    m_preview = static_cast<Flex*>(row.addChild(std::move(preview)));
  }

  void FolderColumns::appendAncestor(const fs::path& directory) {
    m_chain.push_back(std::make_unique<Column>(*m_ancestors->content(), directory, *this, true));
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
    if (m_ancestorDivider) {
      m_ancestorDivider->cancelDrag();
      setShown(*m_ancestorDivider->slot, false);
    }
    if (m_previewDivider) {
      m_previewDivider->cancelDrag();
      setShown(*m_previewDivider->slot, false);
    }
    setShown(*m_ancestorViewport, false);
    if (m_preview != nullptr)
      setShown(*m_preview, false);
  }

  void
  FolderColumns::synchronize(Renderer& renderer, const BrowserTab& tab, float width, float height) {
    const auto& session = tab.session;
    if (!tab.viewState.columnMode
        || session.search().active()
        || session.browsingArchive()
        || session.browsingRecent()
        || session.browsingNetwork()
        || session.browsingSmbServer()
        || session.browsingTrash()
        || tab.administratorBrowsing
        || tab.hasActiveAdminSession()
        || !session.path().is_absolute()) {
      clear();
      return;
    }

    // Reuse the common ancestor prefix when navigating across branches.
    std::vector<fs::path> ancestors;
    for (auto path = session.path();
         path != path.root_path() && ancestors.size() < kMaxAncestors;) {
      path = path.parent_path();
      ancestors.push_back(path);
    }
    std::ranges::reverse(ancestors);
    std::size_t keep = 0;
    while (keep < m_chain.size()
           && keep < ancestors.size()
           && m_chain[keep]->session.path() == ancestors[keep])
      ++keep;
    const bool changed = keep != m_chain.size() || keep != ancestors.size();
    m_chain.resize(keep);
    for (std::size_t i = keep; i < ancestors.size(); ++i)
      appendAncestor(ancestors[i]);

    // Selecting a single directory (including a symlink to a directory) exposes
    // its contents while focus and file commands stay in the current directory.
    fs::path child;
    if (!session.loading() && tab.selectionCount() == 1 && tab.selectedPath()) {
      const auto& entries = session.entries();
      const auto selected = std::ranges::find(entries, *tab.selectedPath(), &FileEntry::absPath);
      if (selected != entries.end() && selected->isDir)
        child = selected->absPath;
    }
    if (m_child && m_child->session.path() != child)
      m_child.reset();
    if (!child.empty() && !m_child)
      m_child = std::make_unique<Column>(*m_preview, child, *this, false);

    const auto& view = tab.viewState;
    for (std::size_t i = 0; i < m_chain.size(); ++i)
      m_chain[i]
          ->update(renderer, view, i + 1 < ancestors.size() ? ancestors[i + 1] : session.path());
    if (m_child)
      m_child->update(renderer, view, {});

    const bool hasAncestors = !m_chain.empty();
    const bool hasPreview = m_child != nullptr;
    const float rowChrome = (hasAncestors ? 6.0F : 0.0F) + (hasPreview ? 6.0F : 0.0F);
    const float usableWidth = std::max(0.0F, width - rowChrome);
    const float minActive = std::min(kMinActiveColumnWidth, usableWidth * 0.35F);

    const float maxPreview = std::min(
        kMaxColumnWidth,
        std::max(
            0.0F,
            usableWidth
                - minActive
                - (hasAncestors ? std::min(kMinColumnWidth, usableWidth * 0.25F) : 0.0F)
        )
    );
    m_lastMaxPreviewWidth = maxPreview;

    float previewWidth = 0.0F;
    if (hasPreview) {
      const auto it = m_columnWidths.find(m_child->session.path());
      if (it != m_columnWidths.end())
        previewWidth = std::clamp(it->second, std::min(kMinColumnWidth, maxPreview), maxPreview);
      else if (m_previewWidth.has_value())
        previewWidth =
            std::clamp(*m_previewWidth, std::min(kMinColumnWidth, maxPreview), maxPreview);
      else
        previewWidth = std::min({kDefaultColumnWidth, usableWidth * 0.30F, maxPreview});
    }

    const float hardMaxAncestors = std::max(0.0F, usableWidth - previewWidth - minActive);
    m_lastHardMaxAncestors = hardMaxAncestors;
    const float defaultBudget = std::min(usableWidth * 0.44F, hardMaxAncestors);
    const float minBudget = std::min(kMinColumnWidth, hardMaxAncestors);
    const float ancestorBudget = m_ancestorViewportMaxWidth.has_value()
        ? std::clamp(*m_ancestorViewportMaxWidth, minBudget, hardMaxAncestors)
        : defaultBudget;

    setShown(*m_ancestorViewport, hasAncestors);
    float ancestorContentWidth = 0.0F;
    std::vector<float> columnWidths;
    columnWidths.reserve(m_chain.size());
    for (const auto& i : m_chain) {
      float colWidth = kDefaultColumnWidth;
      if (const auto it = m_columnWidths.find(i->session.path()); it != m_columnWidths.end())
        colWidth =
            std::clamp(it->second, std::min(kMinColumnWidth, hardMaxAncestors), kMaxColumnWidth);
      else if (m_chain.size() == 1)
        colWidth = std::min(kDefaultColumnWidth, ancestorBudget);
      columnWidths.push_back(colWidth);
      ancestorContentWidth += colWidth;
    }
    if (m_chain.size() > 1)
      ancestorContentWidth += static_cast<float>(m_chain.size() - 1) * kAncestorDividerWidth;

    const float left = std::min(ancestorContentWidth, ancestorBudget);
    setWidth(*m_ancestorViewport, std::max(0.0F, left));
    const float gutter = ancestorContentWidth > left + 0.5F ? m_ancestors->scrollbarGutter() : 0.0F;
    const float columnHeight = std::max(1.0F, height - gutter);
    for (std::size_t i = 0; i < m_chain.size(); ++i) {
      setWidth(*m_chain[i]->frame, columnWidths[i]);
      m_chain[i]->frame->setMinHeight(columnHeight);
      m_chain[i]->frame->setMaxHeight(columnHeight);
      if (m_chain[i]->divider)
        m_chain[i]->divider->layout(
            renderer,
            kAncestorDividerWidth,
            columnHeight,
            i + 1 < m_chain.size()
        );
    }
    if (m_ancestorDivider)
      m_ancestorDivider->layout(renderer, kRowDividerWidth, height, hasAncestors);
    if (changed)
      m_ancestors->requestScrollToBottom();
    if (m_previewDivider)
      m_previewDivider->layout(renderer, kRowDividerWidth, height, hasPreview);
    if (m_preview != nullptr) {
      setShown(*m_preview, hasPreview);
      setWidth(*m_preview, std::max(0.0F, previewWidth));
    }
  }
} // namespace filemanager

#pragma once

#include "filemanager/views/view_columns.h"
#include "filemanager/workspace/tab_id.h"
#include "ui/controls/virtual_grid_view.h"

#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

struct FileEntry;
class InputArea;
class Node;
class Renderer;
class ThumbnailService;

namespace filemanager {

  class BrowserTab;
  class FileListHeaderController;
  class FileManagerSettings;
  class TabManager;

  class PaneViewAdapter final : public VirtualGridAdapter {
  public:
    struct Callbacks {
      std::function<bool(const std::filesystem::path&)> isPathCut;
      std::function<std::optional<std::string>(BrowserTab&, const FileEntry&, std::size_t)>
          protectedThumbnail;
      std::function<bool()> selectionFocusVisible;
      std::function<TabId()> dropTargetPaneId;
      std::function<std::optional<std::size_t>()> dropIndex;
      std::function<std::optional<ViewColumn>()> hoveredColumn;
      std::function<void(std::size_t)> activatePointerItem;
      std::function<void(std::size_t)> activatePointerMiddleItem;
      std::function<void(std::size_t, float, float)> openContextMenu;
      std::function<void(float, float)> openEmptyContextMenu;
    };

    PaneViewAdapter(
        TabManager& tabs,
        FileManagerSettings& settings,
        ThumbnailService& thumbnails,
        FileListHeaderController& header,
        VirtualGridView* const& grid,
        std::function<BrowserTab*()> pane,
        const Callbacks& callbacks
    );

    std::size_t itemCount() const override;
    std::optional<bool> selectedState(std::size_t index) const override;
    std::unique_ptr<Node> createTile() override;
    void bindTile(Node& tile, std::size_t index, bool selected, bool hovered) override;
    void onActivate(std::size_t index) override;
    void onMiddleActivate(std::size_t index) override;
    std::string itemTooltip(std::size_t index) const override;
    void onSecondaryActivate(std::size_t index, float anchorX, float anchorY) override;
    void onSecondaryEmptyActivate(float anchorX, float anchorY) override;
    InputArea* beginInlineEdit(
        Node& tile,
        const std::string& path,
        const std::string& name,
        std::function<void(const std::string&)> submit,
        std::function<void()> cancel
    ) override;
    void endInlineEdit(Node& tile, const std::string& path) override;
    void setRenderer(Renderer* renderer);

  private:
    TabManager& m_tabs;
    FileManagerSettings& m_settings;
    ThumbnailService& m_thumbnails;
    FileListHeaderController& m_header;
    VirtualGridView* const& m_grid;
    std::function<BrowserTab*()> m_pane;
    const Callbacks& m_callbacks;
    Renderer* m_renderer = nullptr;
  };

} // namespace filemanager

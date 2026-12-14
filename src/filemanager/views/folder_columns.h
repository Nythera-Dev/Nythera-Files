#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

struct FileEntry;
class FileEntryRow;
class Flex;
class Renderer;
class ScrollView;

namespace filemanager {

  class BrowserTab;
  void configureFolderColumnRow(FileEntryRow& row, float width);

  class FolderColumns {
  public:
    using SelectEntry =
        std::function<void(const std::filesystem::path&, const std::filesystem::path&)>;

    using EntryFilter = std::function<bool(const FileEntry&)>;
    FolderColumns(
        Flex& row,
        SelectEntry select,
        std::function<void()> requestLayout,
        EntryFilter filter = {}
    );
    void refreshFilter();
    ~FolderColumns();
    void attachPreview(Flex& row);
    void synchronize(Renderer& renderer, const BrowserTab& tab, float width, float height);
    void clear();

  private:
    struct Column;
    struct Divider;
    void appendAncestor(const std::filesystem::path& directory);

    Flex* m_ancestorViewport = nullptr;
    ScrollView* m_ancestors = nullptr;
    std::unique_ptr<Divider> m_ancestorDivider;
    std::unique_ptr<Divider> m_previewDivider;
    Flex* m_preview = nullptr;
    std::vector<std::unique_ptr<Column>> m_chain;
    std::unique_ptr<Column> m_child;
    std::map<std::filesystem::path, float> m_columnWidths;
    std::optional<float> m_ancestorViewportMaxWidth;
    std::optional<float> m_previewWidth;
    float m_lastHardMaxAncestors = 0.0F;
    float m_lastMaxPreviewWidth = 0.0F;
    SelectEntry m_select;
    EntryFilter m_filter;
    std::function<void()> m_requestLayout;
  };

} // namespace filemanager

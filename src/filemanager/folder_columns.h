#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <vector>

class FileEntryRow;
class Flex;
class Renderer;
class ScrollView;

namespace filemanager {

  struct BrowserTab;
  void configureFolderColumnRow(FileEntryRow& row, float width);

  class FolderColumns {
  public:
    using SelectEntry = std::function<void(const std::filesystem::path&, const std::filesystem::path&)>;

    FolderColumns(Flex& row, SelectEntry select, std::function<void()> requestLayout);
    ~FolderColumns();
    void attachPreview(Flex& row);
    void synchronize(Renderer& renderer, const BrowserTab& tab, float width, float height);
    void clear();

  private:
    struct Column;
    void appendAncestor(const std::filesystem::path& directory);

    Flex* m_ancestorViewport = nullptr;
    ScrollView* m_ancestors = nullptr;
    Flex* m_preview = nullptr;
    std::vector<std::unique_ptr<Column>> m_chain;
    std::unique_ptr<Column> m_child;
    SelectEntry m_select;
    std::function<void()> m_requestLayout;
  };

} // namespace filemanager

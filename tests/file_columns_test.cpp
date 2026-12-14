#include "filemanager/views/file_column_serialization.h"
#include "filemanager/views/file_list_columns.h"
#include "filemanager/window/files_window_chrome.h"
#include "render/core/renderer.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/virtual_grid_view.h"

#include <cmath>
#include <iostream>
#include <memory>

namespace {
  class StubRenderer final : public Renderer {
  public:
    TextMetrics measureText(
        std::string_view,
        float size,
        const TextFont&,
        float,
        int,
        TextAlign,
        TextEllipsize,
        bool
    ) override {
      return {.bottom = size};
    }
    TextMetrics measureFont(float size, const TextFont&) override { return {.bottom = size}; }
    void measureTextCursorStops(
        std::string_view,
        float,
        const std::vector<std::size_t>&,
        std::vector<float>&,
        const TextFont&
    ) override {}
    void measureTextCursorStopsWrapped(
        std::string_view,
        float,
        const std::vector<std::size_t>&,
        float,
        std::vector<TextCursorStop>&,
        const TextFont&
    ) override {}
    TextMetrics measureGlyph(char32_t, float) override { return {}; }
    TextureManager& textureManager() override { std::abort(); }
    float renderScale() const noexcept override { return 1.0F; }
  };

  class CountAdapter final : public VirtualGridAdapter {
  public:
    std::size_t count = 0;
    std::size_t itemCount() const override { return count; }
    std::unique_ptr<Node> createTile() override { return std::make_unique<Node>(); }
    void bindTile(Node&, std::size_t, bool, bool) override {}
  };

  bool expect(bool value, const char* message) {
    if (!value)
      std::cerr << message << '\n';
    return value;
  }
} // namespace

int main() {
  using namespace filemanager;
  bool ok = true;
  const auto defaults = fitFileColumns({}, 600.0F);
  ok &= expect(
      std::abs(defaults[FileColumn::Name] - 352.0F) < 0.01F,
      "default Name width does not fill remaining space"
  );
  const auto resized = resizeFileColumnBoundary(defaults, FileColumn::Name, 50.0F, 600.0F);
  ok &= expect(
      std::abs(resized[FileColumn::Name] - (defaults[FileColumn::Name] + 50.0F)) < 0.01F,
      "Name boundary did not resize Name"
  );
  ok &= expect(
      std::abs(resized[FileColumn::Size] - defaults[FileColumn::Size]) < 0.01F,
      "Name resize changed Size"
  );
  ok &= expect(
      std::abs(resized[FileColumn::Modified] - defaults[FileColumn::Modified]) < 0.01F,
      "Name resize changed Modified"
  );
  ok &= expect(
      resized[FileColumn::Name] + resized[FileColumn::Size] > resized[FileColumn::Name],
      "Name/Size boundary positions are not contiguous"
  );
  const auto secondBoundary = resizeFileColumnBoundary(defaults, FileColumn::Size, 50.0F, 600.0F);
  ok &= expect(
      std::abs(secondBoundary[FileColumn::Name] - defaults[FileColumn::Name]) < 0.01F,
      "Size/Modified boundary changed Name width"
  );
  ok &= expect(
      std::abs(secondBoundary[FileColumn::Size] - 146.0F) < 0.01F
          && std::abs(secondBoundary[FileColumn::Modified] - defaults[FileColumn::Modified])
              < 0.01F,
      "Size/Modified boundary changed the wrong column or failed to preserve Modified"
  );
  const auto modifiedBoundary =
      resizeFileColumnBoundary(defaults, FileColumn::Modified, 30.0F, 600.0F);
  ok &= expect(
      std::abs(modifiedBoundary[FileColumn::Name] - defaults[FileColumn::Name]) < 0.01F,
      "Modified resize changed Name"
  );
  ok &= expect(
      std::abs(modifiedBoundary[FileColumn::Size] - defaults[FileColumn::Size]) < 0.01F,
      "Modified resize changed Size"
  );
  ok &= expect(
      std::abs(modifiedBoundary[FileColumn::Modified] - (defaults[FileColumn::Modified] + 30.0F))
          < 0.01F,
      "Modified trailing boundary did not resize Modified"
  );
  const auto limited = resizeFileColumnBoundary(defaults, FileColumn::Size, -10000.0F, 600.0F);
  ok &= expect(
      limited[FileColumn::Size] >= kMinimumFileColumns[FileColumn::Size],
      "Size width fell below minimum"
  );
  ok &= expect(
      limited[FileColumn::Modified] == defaults[FileColumn::Modified],
      "Size resize changed Modified"
  );
  const auto nameLimited = resizeFileColumnBoundary(defaults, FileColumn::Name, -10000.0F, 600.0F);
  ok &= expect(
      nameLimited[FileColumn::Name] == kMinimumFileColumns[FileColumn::Name],
      "Name width fell below minimum"
  );
  const ViewColumns compactPreferred{{80.0F, 32.0F, 40.0F, 144.0F, 152.0F, 152.0F}};
  const auto compactList = listDisplayWidths(compactPreferred, 80.0F, kDefaultViewColumns, 6.0F);
  ok &= expect(
      compactList.widths == compactPreferred.widths,
      "compact list columns did not retain their saved widths"
  );
  for (const auto column : kDefaultViewColumns) {
    const float minimum = listColumnWidth(column, 0.0F);
    ok &= expect(
        minimum > 0.0F && minimum < kMinimumFileColumns[static_cast<FileColumn>(column)],
        "list has no smaller structural minimum"
    );
  }
  const auto narrow = fitFileColumns({}, 180.0F);
  ok &= expect(
      narrow[FileColumn::Name] >= 0.0F
          && narrow[FileColumn::Size] >= 0.0F
          && narrow[FileColumn::Modified] >= 0.0F,
      "narrow columns became negative"
  );
  ok &= expect(
      std::abs(
          narrow[FileColumn::Name]
          + narrow[FileColumn::Size]
          + narrow[FileColumn::Modified]
          - 180.0F
      ) < 0.01F,
      "narrow widths overlap or leave a gap"
  );
  const ViewColumns preferred{{303.25F, 101.5F, 177.75F, 144.0F, 152.0F, 152.0F}};
  const auto serialized = serializeFileColumns(preferred);
  ViewColumns parsed;
  ok &= expect(parseFileColumns(serialized, parsed), "serialized widths did not parse");
  ok &= expect(
      std::abs(parsed[ViewColumn::Name] - 303.25F) < 0.01F
          && std::abs(parsed[ViewColumn::Size] - 101.5F) < 0.01F
          && std::abs(parsed[ViewColumn::Modified] - 177.75F) < 0.01F,
      "parsed widths differ from serialized values"
  );
  FileColumns sharedWidths;
  std::ranges::copy_n(parsed.widths.begin(), kLegacyColumnCount, sharedWidths.widths.begin());
  const auto narrowPreferredFit = fitFileColumns(sharedWidths, 180.0F);
  const auto restoredFit = fitFileColumns(sharedWidths, 700.0F);
  ok &= expect(
      std::abs(
          narrowPreferredFit[FileColumn::Name]
          + narrowPreferredFit[FileColumn::Size]
          + narrowPreferredFit[FileColumn::Modified]
          - 180.0F
      ) < 0.01F,
      "narrow preferred widths do not fit the window"
  );
  ok &= expect(
      std::abs(restoredFit[FileColumn::Size] - preferred[ViewColumn::Size]) < 0.01F
          && std::abs(restoredFit[FileColumn::Modified] - preferred[ViewColumn::Modified]) < 0.01F,
      "fitting narrow widths overwrote the saved preference"
  );
  ok &= expect(!parseFileColumns("12,nan,14", parsed), "non-finite persisted width was accepted");
  ok &= expect(!parseFileColumns("12,inf,14", parsed), "infinite persisted width was accepted");
  ok &= expect(!parseFileColumns("12,14,16,18", parsed), "extra persisted width was accepted");
  ok &= expect(!parseFileColumns("12,14", parsed), "incomplete persisted widths were accepted");
  ok &= expect(!parseFileColumns("12,14,16,18", parsed), "extra persisted width was accepted");
  ok &=
      expect(!parseFileColumns("12,14,1000000", parsed), "unbounded persisted width was accepted");
  ok &= expect(parseFileColumns("303.25,101.5,177.75", parsed), "legacy widths did not parse");
  ok &= expect(
      parsed[ViewColumn::Created] == ViewColumns{}[ViewColumn::Created],
      "missing columns got invalid defaults"
  );

  ViewColumnLayout layout;
  ok &= expect(
      layout.displayed()
          == std::vector<ViewColumn>(kDefaultViewColumns.begin(), kDefaultViewColumns.end()),
      "default visibility differs from the existing list"
  );
  layout.visible[viewColumnIndex(ViewColumn::Size)] = false;
  layout.visible[viewColumnIndex(ViewColumn::Type)] = true;
  ok &= expect(layout.move(ViewColumn::Name, 2), "Name did not move");
  ok &= expect(
      layout.displayed() == std::vector{ViewColumn::Modified, ViewColumn::Type, ViewColumn::Name},
      "visible order did not move around the hidden slot"
  );
  ViewColumnLayout restored;
  ok &= expect(
      parseFileColumnLayout(serializeFileColumnLayout(layout), restored),
      "column layout did not round-trip"
  );
  ok &= expect(
      restored.visible == layout.visible && restored.order == layout.order,
      "saved layout order or visibility changed"
  );
  ok &= expect(
      !parseFileColumnLayout("-Name,Size,Modified,Type,Created,Accessed", restored),
      "Name could be hidden"
  );
  ok &= expect(
      !parseFileColumnLayout("Name,Size,Size,Type,Created,Accessed", restored),
      "duplicate column accepted"
  );
  ok &=
      expect(!parseFileColumnLayout("Name,Size,Modified", restored), "incomplete layout accepted");
  restored.visible[viewColumnIndex(ViewColumn::Size)] = true;
  const auto shown = restored.displayed();
  const auto wide = listDisplayWidths(preferred, 1000.0F, shown, 6.0F);
  ok &= expect(
      wide[ViewColumn::Size] == preferred[ViewColumn::Size],
      "reshown Size lost its saved width"
  );
  ok &= expect(
      wide[ViewColumn::Name] == preferred[ViewColumn::Name],
      "reordered Name lost its saved width"
  );
  restored.visible[viewColumnIndex(ViewColumn::Words)] = true;
  const auto extended = restored.displayed();
  const auto widths = listDisplayWidths(preferred, 1000.0F, extended, 6.0F);
  ok &= expect(widths[ViewColumn::Words] > 0.0F, "extended column has no default width");
  ok &= expect(
      parseFileColumnLayout(serializeFileColumnLayout(restored), layout)
          && layout.visible[viewColumnIndex(ViewColumn::Words)],
      "extended column visibility did not survive"
  );

  ViewColumnLayout searchLayout = kDefaultSearchViewColumnLayout;
  searchLayout.visible[viewColumnIndex(ViewColumn::Type)] = true;
  const auto searchSerialized = serializeSearchFileColumnLayout(searchLayout);
  ViewColumnLayout searchRestored;
  ok &= expect(
      parseSearchFileColumnLayout(searchSerialized, searchRestored),
      "search column layout did not round-trip"
  );
  ok &= expect(
      searchRestored.visible == searchLayout.visible && searchRestored.order == searchLayout.order,
      "search layout order or visibility changed"
  );
  ok &= expect(
      !parseSearchFileColumnLayout("Name,Size,Modified,Type,Created,-Accessed", searchRestored),
      "search layout accepted Created instead of Location"
  );
  ok &= expect(
      !parseSearchFileColumnLayout("Name,Size,Modified,Type,Location,Accessed", searchRestored),
      "search layout accepted visible Accessed"
  );
  ok &= expect(
      !parseSearchFileColumnLayout("Name,Size,Modified,Type,-Accessed", searchRestored),
      "search layout accepted missing Location"
  );

  ViewColumns wideSaved;
  wideSaved[ViewColumn::Name] = 727.0F;
  wideSaved[ViewColumn::Size] = 79.0F;
  wideSaved[ViewColumn::Modified] = 140.0F;
  wideSaved[ViewColumn::Type] = 68.0F;
  wideSaved[ViewColumn::Created] = 147.0F;
  const std::array fiveCols{
      ViewColumn::Name,
      ViewColumn::Size,
      ViewColumn::Modified,
      ViewColumn::Type,
      ViewColumn::Created
  };
  const auto unsplitWidths = listDisplayWidths(wideSaved, 1220.0F, fiveCols, 6.0F);
  ok &= expect(
      std::abs(unsplitWidths[ViewColumn::Name] - 727.0F) < 0.01F,
      "unsplit Name lost saved width"
  );
  const auto splitWidths = listDisplayWidths(wideSaved, 580.0F, fiveCols, 6.0F);
  ok &= expect(
      splitWidths[ViewColumn::Name] < 580.0F && splitWidths[ViewColumn::Name] <= 203.1F,
      "split Name did not compress to leave room for other columns"
  );
  ok &= expect(
      listColumnBounds(ViewColumn::Size, splitWidths, fiveCols, 6.0F).right <= 580.0F,
      "Size column pushed off-screen in split pane"
  );
  ok &= expect(
      listColumnBounds(ViewColumn::Modified, splitWidths, fiveCols, 6.0F).right <= 580.0F,
      "Modified column pushed off-screen in split pane"
  );
  const auto uncompressed =
      listDisplayWidths(wideSaved, 580.0F, fiveCols, 6.0F, Style::spaceSm, false);
  ok &= expect(
      std::abs(uncompressed[ViewColumn::Name] - 727.0F) < 0.01F,
      "compressName=false modified Name width"
  );

  StubRenderer renderer;
  CountAdapter adapter;
  VirtualGridView grid;
  chrome::styleFileGrid(grid);
  ok &= expect(
      grid.scrollView().reservesScrollbarGutter(),
      "styleFileGrid did not reserve scrollbar gutter"
  );
  grid.setColumns(1);
  grid.setSquareCells(false);
  grid.setCellHeight(28.0F);
  grid.setRowGap(1.0F);
  grid.setAdapter(&adapter);
  grid.setSize(640.0F, 200.0F);

  adapter.count = 2;
  grid.notifyDataChanged();
  grid.layout(renderer);
  ok &= expect(!grid.scrollView().scrollable(), "short list unexpectedly became scrollable");
  const float shortViewportWidth = grid.focusArea()->width();
  const auto shortWidths =
      listDisplayWidths(ViewColumns{}, shortViewportWidth, kDefaultViewColumns, Style::spaceSm);

  adapter.count = 50;
  grid.notifyDataChanged();
  grid.layout(renderer);
  ok &= expect(grid.scrollView().scrollable(), "long list did not become scrollable");
  ok &= expect(
      std::abs(grid.focusArea()->width() - shortViewportWidth) < 0.01F,
      "grid viewport width shifted when vertical scrollbar appeared"
  );
  const auto longWidths = listDisplayWidths(
      ViewColumns{},
      grid.focusArea()->width(),
      kDefaultViewColumns,
      Style::spaceSm
  );
  ok &= expect(
      longWidths.widths == shortWidths.widths,
      "list column widths shifted when vertical scrollbar appeared"
  );
  return ok ? 0 : 1;
}

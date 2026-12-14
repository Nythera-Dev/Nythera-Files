#include "config/config_service.h"
#include "filemanager/app/file_manager.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/search/search_history_store.h"
#include "filemanager/search/search_scope.h"
#include "filemanager/settings/settings_category.h"
#include "filemanager/settings/settings_window.h"
#include "filemanager/views/file_column_serialization.h"
#include "render/core/renderer.h"
#include "render/render_context.h"
#include "test_check.h"
#include "test_isolation.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

class FileManagerTestAccess {
public:
  static auto& settings(FileManager& manager) { return manager.m_settings; }
  static auto& searchHistory(FileManager& manager) { return manager.m_searchHistory; }
  static auto& tabs(FileManager& manager) { return manager.m_tabs; }
  static void focusSearch(FileManager& manager) { manager.m_search.focusSearch(); }
  static void closeSearch(FileManager& manager) { manager.m_search.closeSearch(); }
  static void applyPreferences(FileManager& manager, const toml::table& prev) {
    manager.applyFilesPreferences(prev);
  }

  static void buildSettingsScene(
      filemanager::SettingsWindow& win,
      Renderer& renderer,
      std::uint32_t w,
      std::uint32_t h
  ) {
    win.buildSceneForTesting(renderer, w, h);
  }
  static Flex* settingsRoot(const filemanager::SettingsWindow& win) { return win.m_root.get(); }
  static void setModifiedOnly(filemanager::SettingsWindow& win, bool modifiedOnly) {
    win.m_modifiedOnly = modifiedOnly;
  }
};

namespace {
  namespace fs = std::filesystem;
  using namespace filemanager;

  class StubRenderer final : public Renderer {
  public:
    TextMetrics measureText(
        std::string_view text,
        float fontSize,
        const TextFont&,
        float maxWidth,
        int maxLines,
        TextAlign,
        TextEllipsize,
        bool
    ) override {
      constexpr float kAdvance = 8.0F;
      const float natural = static_cast<float>(text.size()) * kAdvance;
      float width = natural;
      int lineCount = text.empty() ? 0 : 1;
      if (maxWidth > 0.0F && natural > maxWidth) {
        const float perLine = std::floor(maxWidth / kAdvance) * kAdvance;
        lineCount = perLine > 0.0F ? static_cast<int>(std::ceil(natural / perLine)) : 1;
        if (maxLines > 0)
          lineCount = std::min(lineCount, maxLines);
        width = maxWidth;
      }
      return TextMetrics{
          .width = width,
          .right = width,
          .bottom = fontSize * static_cast<float>(lineCount),
          .lineCount = lineCount,
      };
    }

    TextMetrics measureFont(float fontSize, const TextFont&) override {
      return TextMetrics{.bottom = fontSize};
    }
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
    TextMetrics measureGlyph(char32_t, float) override {
      return {.width = 16.0F, .right = 16.0F, .bottom = 16.0F};
    }
    TextureManager& textureManager() override { std::abort(); }
    [[nodiscard]] float renderScale() const noexcept override { return 1.0F; }
  };

  template <typename T> void collectNodes(const Node* node, std::vector<const T*>& out) {
    if (!node)
      return;
    if (const auto* typed = dynamic_cast<const T*>(node))
      out.push_back(typed);
    for (const auto& child : node->children())
      collectNodes(child.get(), out);
  }

  void writeFile(const fs::path& path, std::string_view content) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path);
    TEST_CHECK(out << content);
  }

  void testPreferencePersistenceValidationAndResets() {
    const nythera::test::ScopedTestEnv env({.prefix = "stage3c-prefs"});
    ConfigService shell(ConfigService::SettingsAccess::InheritanceOnly);
    FileManagerSettings settings(shell);

    TEST_CHECK(settings.searchDefaultScope() == SearchScope::Recursive);
    TEST_CHECK(settings.searchDefaultCustomScope().empty());
    TEST_CHECK(!settings.searchGlobalIncludeSystem());
    TEST_CHECK(settings.searchGlobalIncludeInternal());
    TEST_CHECK(settings.searchGlobalIncludeRemovable());
    TEST_CHECK(settings.searchGlobalIncludeNetwork());
    TEST_CHECK(settings.searchThumbnailPolicy() == ThumbnailPolicy::Local);
    TEST_CHECK(settings.searchHistoryEnabled());
    TEST_CHECK(settings.searchHistoryRetention() == RecentRetention::Days30);

    TEST_CHECK(settings.setSearchDefaultScope(SearchScope::All));
    TEST_CHECK(settings.setSearchDefaultCustomScope("Projects"));
    TEST_CHECK(settings.setSearchGlobalIncludeSystem(true));
    TEST_CHECK(settings.setSearchGlobalIncludeInternal(false));
    TEST_CHECK(settings.setSearchGlobalIncludeRemovable(false));
    TEST_CHECK(settings.setSearchGlobalIncludeNetwork(false));
    TEST_CHECK(settings.setSearchThumbnailPolicy(ThumbnailPolicy::All));
    TEST_CHECK(settings.setSearchHistoryEnabled(false));
    TEST_CHECK(settings.setSearchHistoryRetention(RecentRetention::Days90));

    FileManagerSettings reopened(shell);
    TEST_CHECK(reopened.searchDefaultScope() == SearchScope::All);
    TEST_CHECK(reopened.searchDefaultCustomScope() == "Projects");
    TEST_CHECK(reopened.searchGlobalIncludeSystem());
    TEST_CHECK(!reopened.searchGlobalIncludeInternal());
    TEST_CHECK(!reopened.searchGlobalIncludeRemovable());
    TEST_CHECK(!reopened.searchGlobalIncludeNetwork());
    TEST_CHECK(reopened.searchThumbnailPolicy() == ThumbnailPolicy::All);
    TEST_CHECK(!reopened.searchHistoryEnabled());
    TEST_CHECK(reopened.searchHistoryRetention() == RecentRetention::Days90);

    // Custom search profiles live in search/config.toml and must survive category/global resets.
    const CustomSearch custom{"Projects", {env.work()}, {}};
    TEST_CHECK(settings.editCustomSearch(std::nullopt, custom));

    // Invalid config edit must be rejected and preserve last valid state.
    const auto configPath = env.config() / "nythera/files/config.toml";
    const auto previousContent = [&] {
      std::ifstream in(configPath);
      std::ostringstream ss;
      ss << in.rdbuf();
      return ss.str();
    }();
    writeFile(configPath, "[files]\nsearch_default_scope = 'invalid_scope'\n");
    TEST_CHECK(!settings.reload());
    writeFile(configPath, previousContent);
    TEST_CHECK(settings.reload());

    TEST_CHECK(settings.resetKeys(categoryResettableKeys(SettingsCategory::Search)));
    TEST_CHECK(reopened.reload());
    TEST_CHECK(reopened.searchDefaultScope() == SearchScope::Recursive);
    TEST_CHECK(reopened.searchDefaultCustomScope().empty());
    TEST_CHECK(!reopened.searchGlobalIncludeSystem());
    TEST_CHECK(reopened.searchGlobalIncludeInternal());
    TEST_CHECK(reopened.searchGlobalIncludeRemovable());
    TEST_CHECK(reopened.searchGlobalIncludeNetwork());
    TEST_CHECK(reopened.searchThumbnailPolicy() == ThumbnailPolicy::Local);
    TEST_CHECK(reopened.searchHistoryEnabled());
    TEST_CHECK(reopened.searchHistoryRetention() == RecentRetention::Days30);
    TEST_CHECK(reopened.searchSettings().profiles.size() == 1);
    TEST_CHECK(reopened.searchSettings().profiles.front() == custom);
  }

  void testGlobalInclusionAndCustomScopePolicies() {
    std::istringstream fixture(
        "12 1 8:1 / / rw - ext4 /dev/sda1 rw\n"
        "13 12 8:2 / /home rw - ext4 /dev/sda2 rw\n"
        "14 12 8:3 / /mnt/data rw - ext4 /dev/sdb1 rw\n"
        "15 12 8:4 / /run/media/user/USB rw - exfat /dev/sdc1 rw\n"
        "16 12 0:21 / /net/nas rw - nfs4 nas:/export rw\n"
    );
    const auto mounts = readSearchMounts(fixture);
    const auto hasRoot = [](const SearchPlan& plan, const fs::path& p) {
      return std::ranges::find(plan.roots, p, &SearchRoot::path) != plan.roots.end();
    };

    constexpr auto home = "/home/user";
    constexpr auto current = "/home/user/docs";

    // Default global policy: internal=true, removable=true, network=true, system=false
    {
      const GlobalSearchPolicy policy{};
      const auto all = resolveSearchScope(
          {SearchScope::All, false},
          current,
          home,
          nullptr,
          {},
          mounts,
          false,
          policy
      );
      TEST_CHECK(hasRoot(all, home));
      TEST_CHECK(!hasRoot(all, "/"));
      TEST_CHECK(hasRoot(all, "/mnt/data"));
      TEST_CHECK(hasRoot(all, "/run/media/user/USB"));
      TEST_CHECK(hasRoot(all, "/net/nas"));
    }

    // Disable internal, removable, and network individually; enable system globally.
    {
      const GlobalSearchPolicy policy{
          .includeSystem = true,
          .includeInternal = false,
          .includeRemovable = true,
          .includeNetwork = false,
      };
      const auto all = resolveSearchScope(
          {SearchScope::All, false},
          current,
          home,
          nullptr,
          {},
          mounts,
          false,
          policy
      );
      TEST_CHECK(hasRoot(all, "/"));
      TEST_CHECK(!hasRoot(all, "/mnt/data"));
      TEST_CHECK(hasRoot(all, "/run/media/user/USB"));
      TEST_CHECK(!hasRoot(all, "/net/nas"));
    }

    // Explicit search-bar override of system inclusion takes precedence over global policy.
    {
      const GlobalSearchPolicy policy{.includeSystem = true};
      SearchSelection explicitOff{
          .scope = SearchScope::Local,
          .includeSystem = false,
          .includeSystemExplicit = true
      };
      const auto local =
          resolveSearchScope(explicitOff, current, home, nullptr, {}, mounts, false, policy);
      TEST_CHECK(!hasRoot(local, "/"));
      TEST_CHECK(hasRoot(local, "/mnt/data"));
      TEST_CHECK(hasRoot(local, "/run/media/user/USB"));
    }

    // Custom scopes: global exclusions still apply, contextual cross-mount on /, explicit mounts
    // still searchable.
    {
      const CustomSearch scope{"Focused", {"/", "/net/nas"}, {"/mnt/data/secret"}, false};
      const GlobalSearchPolicy restrictive{
          .includeSystem = false,
          .includeInternal = false,
          .includeRemovable = false,
          .includeNetwork = false,
      };
      const auto plan = resolveSearchScope(
          {SearchScope::Custom, false, "Focused"},
          current,
          home,
          &scope,
          {"/home/user/private"},
          mounts,
          false,
          restrictive
      );
      TEST_CHECK(hasRoot(plan, "/"));
      TEST_CHECK(hasRoot(plan, "/net/nas"));
      TEST_CHECK(!hasRoot(plan, "/mnt/data"));
      TEST_CHECK(searchPathExcluded(plan, "/home/user/private/file"));
      TEST_CHECK(searchPathExcluded(plan, "/mnt/data/secret/file"));
    }
  }

  void testIndependentSearchPresentation() {
    const nythera::test::ScopedTestEnv env({.prefix = "stage3c-search-view"});
    ConfigService shell(ConfigService::SettingsAccess::InheritanceOnly);
    FileManagerSettings settings(shell);

    const auto dirBefore = settings.loadDirectoryView();
    auto search = settings.loadSearchView();
    const auto searchInitial = search;

    // Location column is visible by default in search view and can be toggled off.
    TEST_CHECK(search.columns.visible[viewColumnIndex(kSearchViewLocationSlot)]);
    search.columns.visible[viewColumnIndex(kSearchViewLocationSlot)] = false;
    search.gridMode = true;
    search.sortField = FileDialogSortField::Location;
    search.sortOrder = FileDialogSortOrder::Descending;
    search.foldersFirst = false;
    search.hiddenLast = false;
    search.viewScale = 1.25F;
    search.gridScale = 1.55F;
    search.sidePadding = 16.0F;
    search.widths[ViewColumn::Size] = 140.0F;
    TEST_CHECK(settings.saveSearchView(search, searchInitial));

    const auto loadedSearch = settings.loadSearchView();
    TEST_CHECK(loadedSearch == search);
    TEST_CHECK(!loadedSearch.columns.visible[viewColumnIndex(kSearchViewLocationSlot)]);
    // Directory view must be completely unaffected.
    TEST_CHECK(settings.loadDirectoryView() == dirBefore);

    // Changing directory view must not affect search view.
    auto dirNext = dirBefore;
    dirNext.gridMode = true;
    dirNext.foldersFirst = false;
    dirNext.viewScale = 1.4F;
    TEST_CHECK(settings.saveDirectoryView({}, dirNext, dirBefore));
    TEST_CHECK(settings.loadSearchView() == search);

    // Verify FileManager applies search defaults and independent search presentation live.
    FileManager manager(env.work().string());
    auto& mgrSettings = FileManagerTestAccess::settings(manager);
    TEST_CHECK(mgrSettings.setSearchDefaultScope(SearchScope::Home));
    FileManagerTestAccess::focusSearch(manager);
    const auto& activeSession = FileManagerTestAccess::tabs(manager).activeTab().session;
    TEST_CHECK(activeSession.searchOpen());
    TEST_CHECK(activeSession.searchSelection().scope == SearchScope::Home);
  }

  void testSearchHistoryStoreAndCrossProcessConsistency() {
    const nythera::test::ScopedTestEnv env({.prefix = "stage3c-history"});
    const auto stateFile = env.state() / "nythera/files/search-history.json";

    SearchHistoryStore storeA(stateFile);
    SearchHistoryStore storeB(stateFile);

    const std::int64_t now = SearchHistoryStore::currentEpochSeconds();
    TEST_CHECK(storeA.update([&](SearchHistoryStore& s) {
      return s.recordQuery("invoice", now - 100)
          && s.recordQuery("budget", now - 50)
          && s.recordQuery("invoice", now - 10);
    }));
    TEST_CHECK(storeB.load());
    const auto queries = storeB.recentQueries(10, now);
    TEST_CHECK(queries == (std::vector<std::string>{"invoice", "budget"}));

    // Retention pruning: 7 days drops older entries.
    TEST_CHECK(storeA.update([&](SearchHistoryStore& s) {
      return s.recordQuery("ancient", now - (10LL * 86400LL));
    }));
    storeB.setRetention(RecentRetention::Days7);
    TEST_CHECK(storeB.load());
    const auto retained = storeB.recentQueries(10, now);
    TEST_CHECK(retained == (std::vector<std::string>{"invoice", "budget"}));

    // Indefinite retention keeps old entries.
    TEST_CHECK(storeA.update([&](SearchHistoryStore& s) {
      return s.recordQuery("archive", now - (200LL * 86400LL));
    }));
    storeB.setRetention(RecentRetention::Indefinite);
    TEST_CHECK(storeB.load());
    TEST_CHECK(std::ranges::contains(storeB.recentQueries(10, now), std::string("archive")));

    // Clear history across instances.
    TEST_CHECK(storeA.update([](SearchHistoryStore& s) { return s.clear(); }));
    TEST_CHECK(storeB.load());
    TEST_CHECK(storeB.recentQueries(10, now).empty());
  }

  void testFilesStateLayoutMigration() {
    const nythera::test::ScopedTestEnv env({.prefix = "stage3c-state-layout"});
    const auto root = env.state() / "nythera/files";
    std::filesystem::create_directories(root);
    for (const auto* name :
         {"checksums.sqlite3",
          "recent_activity.json",
          "search-history.json",
          "recent_activity.json.lock",
          "search-history.json.lock",
          "state.toml.lock",
          "wastebin.lock",
          "files-2026-12-03.log"}) {
      std::ofstream(root / name) << name;
    }
    TEST_CHECK(FilesRuntimeState::prepareStateLayout());
    TEST_CHECK(std::filesystem::exists(root / "databases/checksums.sqlite3"));
    TEST_CHECK(std::filesystem::exists(root / "history/recent_activity.json"));
    TEST_CHECK(std::filesystem::exists(root / "history/search-history.json"));
    TEST_CHECK(std::filesystem::exists(root / "locks/recent_activity.json.lock"));
    TEST_CHECK(std::filesystem::exists(root / "locks/search-history.json.lock"));
    TEST_CHECK(std::filesystem::exists(root / "locks/state.toml.lock"));
    TEST_CHECK(std::filesystem::exists(root / "locks/wastebin.lock"));
    TEST_CHECK(std::filesystem::exists(root / "logs/files-2026-12-03.log"));
    TEST_CHECK(!std::filesystem::exists(root / "checksums.sqlite3"));
    TEST_CHECK(!std::filesystem::exists(root / "recent_activity.json"));
    TEST_CHECK(FilesRuntimeState::prepareStateLayout());
  }

  void testSettingsWindowSearchPageAndModifiedFilter() {
    const nythera::test::ScopedTestEnv env({.prefix = "stage3c-settings-ui"});
    ConfigService shell(ConfigService::SettingsAccess::InheritanceOnly);
    FileManagerSettings settings(shell);
    FilesRuntimeState runtimeState;
    WaylandConnection wayland;
    RenderContext renderContext;
    StubRenderer renderer;

    bool clearedSearchHistory = false;
    SettingsWindow window(
        wayland,
        renderContext,
        shell,
        settings,
        runtimeState,
        {
            .onClearSearchHistory = [&] {
              clearedSearchHistory = true;
              return true;
            },
        }
    );
    window.selectCategory(SettingsCategory::Search);
    FileManagerTestAccess::buildSettingsScene(window, renderer, 860, 620);

    std::vector<const Label*> labels;
    collectNodes(FileManagerTestAccess::settingsRoot(window), labels);
    const auto hasLabel = [&](std::string_view text) {
      return std::ranges::any_of(labels, [&](const Label* l) { return l->text() == text; });
    };
    TEST_CHECK(hasLabel("Search Defaults"));
    TEST_CHECK(hasLabel("Global Search"));
    TEST_CHECK(hasLabel("Global Search Exclusions"));
    TEST_CHECK(hasLabel("Custom Search Scopes"));
    TEST_CHECK(hasLabel("Search Results Presentation"));
    TEST_CHECK(hasLabel("Search History"));
    // Search presentation must not expose "Show hidden items" (search-bar control only).
    TEST_CHECK(!hasLabel("Show hidden items"));
    TEST_CHECK(hasLabel("Generate thumbnails"));

    // Modified filter hides unmodified cards, shows modified preference cards.
    FileManagerTestAccess::setModifiedOnly(window, true);
    TEST_CHECK(settings.setSearchHistoryEnabled(false));
    FileManagerTestAccess::buildSettingsScene(window, renderer, 860, 620);
    labels.clear();
    collectNodes(FileManagerTestAccess::settingsRoot(window), labels);
    TEST_CHECK(hasLabel("Search History"));
    TEST_CHECK(!hasLabel("Search Defaults"));
    TEST_CHECK(!hasLabel("Global Search"));
    (void)clearedSearchHistory;
  }
} // namespace

int main() {
  return nythera::test::runTest([] {
    testPreferencePersistenceValidationAndResets();
    testGlobalInclusionAndCustomScopePolicies();
    testIndependentSearchPresentation();
    testSearchHistoryStoreAndCrossProcessConsistency();
    testFilesStateLayoutMigration();
    testSettingsWindowSearchPageAndModifiedFilter();
  });
}

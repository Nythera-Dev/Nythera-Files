#include "core/files/resource_paths.h"
#include "filemanager/app/file_manager.h"
#include "filemanager/app/files_identity.h"
#include "filemanager/config/inherited_preferences.h"
#include "filemanager/settings/settings_category.h"
#include "test_check.h"
#include "test_isolation.h"

#include <algorithm>
#include <chrono>
#include <fstream>

class FileManagerTestAccess {
public:
  static auto& settings(FileManager& manager) { return manager.m_settings; }
  static auto& tab(FileManager& manager) { return manager.activeTab(); }
  static void browse(FileManager& manager, const std::filesystem::path& path) {
    manager.m_navigation.navigate(path);
  }

  static auto itemMenu(FileManager& manager, const std::filesystem::path& path) {
    const auto& entries = manager.activeSession().entries();
    const auto entry = std::ranges::find(entries, path, &FileEntry::absPath);
    TEST_CHECK(entry != entries.end());
    return manager.m_menus.itemContextMenuEntries(
        static_cast<std::size_t>(entry - entries.begin())
    );
  }

  static auto emptyMenu(FileManager& manager) { return manager.m_menus.emptyContextMenuEntries(); }
  static void activate(
      FileManager& manager,
      const ContextMenuControlEntry& entry,
      std::optional<std::filesystem::path> target
  ) {
    manager.m_menus.setContextMenuTarget(std::move(target));
    manager.m_menus.activateEntry(entry);
  }

  static auto tabMenu(FileManager& manager) {
    return manager.m_tabBar.tabContextMenuEntries(tab(manager).id);
  }

  static auto placeMenu(FileManager& manager, const filemanager::Place& place) {
    std::vector<ContextMenuControlEntry> rows;
    auto& callback = manager.m_places.m_callbacks.onShowMenu;
    auto old =
        std::exchange(callback, [&](auto entries, float, float) { rows = std::move(entries); });
    const auto restore = nythera::test::makeScopeExit([&] { callback = std::move(old); });
    manager.m_places.openPlaceMenu(place, 0.F, 0.F);
    return rows;
  }
};

namespace {
  namespace fs = std::filesystem;
  using namespace filemanager;
  using namespace filemanager::menu_id;
  using context_menus::Layout;
  using context_menus::Menu;

  void write(const fs::path& path, std::string_view content) {
    fs::create_directories(path.parent_path());
    std::ofstream file(path);
    TEST_CHECK(file.write(content.data(), static_cast<std::streamsize>(content.size())));
  }

  std::string read(const fs::path& path) {
    std::ifstream file(path);
    return {std::istreambuf_iterator<char>(file), {}};
  }

  void waitFor(const auto& predicate) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (!predicate()) {
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      if (!g_main_context_iteration(nullptr, FALSE))
        g_usleep(1000);
    }
  }

  const ContextMenuControlEntry* row(const std::vector<ContextMenuControlEntry>& entries, int id) {
    const auto entry = std::ranges::find_if(entries, [id](const auto& item) {
      return !item.separator && item.id == id;
    });
    return entry == entries.end() ? nullptr : &*entry;
  }

  std::vector<int> order(const std::vector<ContextMenuControlEntry>& entries) {
    std::vector<int> ids;
    ids.reserve(entries.size());
    for (const auto& entry : entries)
      ids.push_back(entry.separator ? -1 : entry.id);
    return ids;
  }

  void testProjection() {
    const std::vector<ContextMenuControlEntry> native{
        {.id = kOpen, .label = "Open"},
        {.separator = true},
        {.id = kCopy, .label = "Copy"},
        {.id = kRename, .label = "Rename", .enabled = false},
        {.id = kOpenWithSubmenu,
         .label = "Open With",
         .hasSubmenu = true,
         .submenuEntries =
             {{.id = kOpenWithOther, .label = "Other Application…", .enabled = false}}},
        {.id = kFirstContextCustomAction + 12, .label = "Known Custom"},
        {.id = kFirstContextCustomAction + 3, .label = "New Custom"},
    };
    auto entries = native;
    context_menus::apply(entries, {});
    TEST_CHECK(order(entries) == order(native));

    const Layout layout{
        {},
        {"rename"},
        {},
        {"custom:removed"},
        {},
        {"custom:id"},
        {"copy", false},
        {"restore"},
        {"open_with"},
        {},
        {"open", false},
        {},
    };
    context_menus::apply(entries, layout, [](int id) -> std::string_view {
      if (id == kFirstContextCustomAction + 12)
        return "id";
      if (id == kFirstContextCustomAction + 3)
        return "new";
      return {};
    });
    TEST_CHECK(
        (order(entries)
         == std::vector{
             kRename,
             -1,
             kFirstContextCustomAction + 12,
             kOpenWithSubmenu,
             -1,
             kFirstContextCustomAction + 3
         })
    );
    TEST_CHECK(!entries.front().enabled && entries.front().label == "Rename");
    TEST_CHECK(entries[3].hasSubmenu && entries[3].submenuEntries.size() == 1);
    TEST_CHECK(
        !entries[3].submenuEntries.front().enabled
        && entries[3].submenuEntries.front().id == kOpenWithOther
    );
    TEST_CHECK(context_menus::decode(context_menus::encode(layout)) == layout);
    const auto duplicateTokens = std::vector<std::string>{"hide:open", "open", "", "|", "hide:|"};
    TEST_CHECK((context_menus::decode(duplicateTokens) == Layout{{"open", false}, {}}));
    TEST_CHECK(
        (context_menus::decode(
             std::vector<std::string>{"verify_checksum", "hide:calculate_checksum"}
         )
         == Layout{{"calculate_checksum", false}})
    );
    TEST_CHECK(
        (context_menus::decode(std::vector<std::string>{"hide:verify_checksum"})
         == Layout{{"calculate_checksum", false}})
    );

    entries = {{.id = kOpen}};
    context_menus::apply(entries, {{}, {"open", false}, {}});
    TEST_CHECK(entries.empty());
  }

  void testPersistence(const nythera::test::ScopedTestEnv& env) {
    const auto dir = env.config() / "menus";
    const auto main = dir / "config.toml";
    const auto included = dir / "included.toml";
    write(main, "[include]\nfiles = ['included.toml']\n");
    write(included, "[files]\ncontext_menu_file = ['open', 'copy']\n");
    filemanager::InheritedPreferences shell;
    FileManagerSettings settings(shell, dir);
    const Layout saved{{"custom:missing-id"}, {}, {"copy"}, {"open", false}};
    TEST_CHECK(settings.saveContextMenuLayout(Menu::File, saved));
    TEST_CHECK(
        read(included).contains("custom:missing-id") && !read(main).contains("context_menu_file")
    );

    FileManagerSettings other(shell, dir);
    TEST_CHECK(other.contextMenuLayout(Menu::File) == saved);
    // Use a stable custom identifier whose content contains the encoding prefix.
    const Layout otherLayout{{"custom:hide:namespaced-action"}, {}, {"open"}, {"copy", false}};
    TEST_CHECK(settings.saveContextMenuLayout(Menu::File, otherLayout));
    waitFor([&] {
      std::vector<pollfd> fds;
      const auto start = other.addPollFds(fds);
      if (::poll(fds.data(), fds.size(), 0) > 0)
        other.dispatch(fds, start);
      return other.contextMenuLayout(Menu::File) == otherLayout;
    });
    const auto valid = read(included);
    write(included, "[files]\ncontext_menu_file = ['open', 17]\n");
    TEST_CHECK(!other.reload() && other.contextMenuLayout(Menu::File) == otherLayout);
    TEST_CHECK(!other.resetContextMenuLayout(Menu::File) && read(included).contains("17"));
    write(included, valid);
    TEST_CHECK(other.reload());

    for (const auto menu : {Menu::Folder, Menu::Empty, Menu::Places, Menu::Tab})
      TEST_CHECK(other.saveContextMenuLayout(menu, {{"unknown_future_action", false}}));
    TEST_CHECK(other.resetContextMenuLayout(Menu::File));
    TEST_CHECK(
        other.contextMenuLayout(Menu::File).empty() && !read(included).contains("context_menu_file")
    );
    for (const auto menu : {Menu::Folder, Menu::Empty, Menu::Places, Menu::Tab})
      TEST_CHECK(other.hasPreferenceKey({"files", context_menus::info(menu).key}));

    TEST_CHECK(
        other.saveContextMenuLayout(Menu::Folder, context_menus::defaults(Menu::Folder, {}))
    );
    TEST_CHECK(!other.hasPreferenceKey({"files", context_menus::info(Menu::Folder).key}));
    TEST_CHECK(other.resetKeys(categoryResettableKeys(SettingsCategory::Customisation)));
    for (const auto& menu : context_menus::menuInfos)
      TEST_CHECK(other.contextMenuLayout(menu.menu).empty());
    TEST_CHECK(other.saveContextMenuLayout(Menu::Tab, {{"tab_new", false}}));
    TEST_CHECK(other.resetKeys(allResettablePreferenceKeys()));
    TEST_CHECK(other.contextMenuLayout(Menu::Tab).empty());
  }

  void testOwners(const nythera::test::ScopedTestEnv& env) {
    const auto file = env.work() / "note.txt";
    const auto otherFile = env.work() / "other.txt";
    const auto folder = env.work() / "folder";
    write(file, "first fixture");
    write(otherFile, "second fixture");
    fs::create_directory(folder);

    FileManager manager(env.work().string());
    FileManagerTestAccess::browse(manager, env.work());
    auto& tab = FileManagerTestAccess::tab(manager);
    waitFor([&] { return !tab.session.loading(); });
    auto& settings = FileManagerTestAccess::settings(manager);
    const Place place{
        .label = "Fixture volume",
        .identity = "drive:fixture",
        .path = folder,
        .mounted = false,
        .canMount = true
    };
    tab.selectSingle(file);
    const auto defaultFile = FileManagerTestAccess::itemMenu(manager, file);
    const auto* checksum = row(defaultFile, kChecksum);
    TEST_CHECK(checksum && checksum->enabled && checksum->label == "Checksum…");
    TEST_CHECK(std::ranges::count(defaultFile, kChecksum, &ContextMenuControlEntry::id) == 1);
    const auto defaultEmpty = FileManagerTestAccess::emptyMenu(manager);
    const auto defaultPlaces = FileManagerTestAccess::placeMenu(manager, place);
    const auto defaultTab = FileManagerTestAccess::tabMenu(manager);
    tab.selectSingle(folder);
    const auto defaultFolder = FileManagerTestAccess::itemMenu(manager, folder);
    TEST_CHECK(!row(defaultFolder, kChecksum));
    const auto terminal = env.work() / "fixture-terminal";
    const auto marker = env.work() / "terminal-directory";
    write(terminal, "#!/bin/sh\npwd -P > \"" + marker.native() + "\"\n");
    TEST_CHECK(::chmod(terminal.c_str(), 0700) == 0);
    using filemanager::external_tools::Preference;
    TEST_CHECK(settings.setToolPreference(
        filemanager::external_tools::Tool::Terminal,
        {Preference::Mode::Custom, terminal.native()}
    ));
    const auto checkTerminal = [&](const auto& menu, auto target, const fs::path& directory) {
      const auto* action = row(menu, kOpenTerminalHere);
      TEST_CHECK(action && action->enabled && action->label == "Open Terminal Here");
      FileManagerTestAccess::activate(manager, *action, std::move(target));
      waitFor([&] { return read(marker) == directory.native() + "\n"; });
      TEST_CHECK(fs::remove(marker));
    };
    checkTerminal(defaultEmpty, std::nullopt, env.work());
    checkTerminal(defaultFolder, folder, folder);
    checkTerminal(defaultFile, file, env.work());
    for (const auto& [menu, baseline] :
         {std::pair{Menu::File, defaultFile},
          std::pair{Menu::Folder, defaultFolder},
          std::pair{Menu::Empty, defaultEmpty},
          std::pair{Menu::Places, defaultPlaces},
          std::pair{Menu::Tab, defaultTab}}) {
      auto projected = baseline;
      context_menus::apply(projected, context_menus::defaults(menu, {}));
      TEST_CHECK(order(projected) == order(baseline));
    }

    CustomAction custom{
        .id = "run-note",
        .name = "Run on note",
        .command = "/bin/true %f",
        .pattern = "note.txt"
    };
    TEST_CHECK(settings.setCustomAction(custom));
    auto fileLayout = context_menus::defaults(Menu::File, settings.customActions());
    const auto customRow = std::ranges::find(
        fileLayout,
        context_menus::customKey(custom.id),
        &context_menus::Row::action
    );
    TEST_CHECK(customRow != fileLayout.end());
    std::rotate(fileLayout.begin(), customRow, customRow + 1);
    std::ranges::find(fileLayout, "rename", &context_menus::Row::action)->shown = false;
    TEST_CHECK(settings.saveContextMenuLayout(Menu::File, fileLayout));
    tab.selectSingle(file);
    const auto fileRows = FileManagerTestAccess::itemMenu(manager, file);
    TEST_CHECK(fileRows.front().label == custom.name && fileRows[1].id == kOpen);
    TEST_CHECK(
        !row(fileRows, kRename)
        && !row(fileRows, kOpenFolderAsAdministrator)
        && !row(fileRows, kGoToLinkTarget)
    );
    const auto& stored = settings.contextMenuLayout(Menu::File);
    const auto hasCustom = [&](const auto& rows) {
      return std::ranges::find(rows, custom.name, &ContextMenuControlEntry::label) != rows.end();
    };
    tab.setSelection({file.string(), otherFile.string()}, file, file);
    TEST_CHECK(!hasCustom(FileManagerTestAccess::itemMenu(manager, file)));
    TEST_CHECK(!row(FileManagerTestAccess::itemMenu(manager, file), kQuickLook));
    tab.selectSingle(otherFile);
    TEST_CHECK(!hasCustom(FileManagerTestAccess::itemMenu(manager, otherFile)));
    tab.selectSingle(file);
    custom.enabled = false;
    TEST_CHECK(settings.setCustomAction(custom));
    TEST_CHECK(!hasCustom(FileManagerTestAccess::itemMenu(manager, file)));
    TEST_CHECK(settings.removeCustomAction(custom.id));
    TEST_CHECK(settings.contextMenuLayout(Menu::File) == stored);
    TEST_CHECK(!hasCustom(FileManagerTestAccess::itemMenu(manager, file)));
    custom.enabled = true;
    TEST_CHECK(settings.setCustomAction(custom));
    TEST_CHECK(FileManagerTestAccess::itemMenu(manager, file).front().label == custom.name);

    tab.selectSingle(folder);
    TEST_CHECK(order(FileManagerTestAccess::itemMenu(manager, folder)) == order(defaultFolder));
    TEST_CHECK(settings.saveContextMenuLayout(
        Menu::Folder,
        {{"rename"}, {"move_to_wastebin"}, {"copy"}, {"create_new"}}
    ));
    tab.administratorBrowsing =
        true; // Read-only Administrator Mode capabilities without starting a helper.
    const auto admin = FileManagerTestAccess::itemMenu(manager, folder);
    TEST_CHECK(admin.front().id == kRename && !admin.front().enabled);
    const auto* trash = row(admin, kTrash);
    TEST_CHECK(trash && !trash->enabled);
    TEST_CHECK(!row(admin, kCreateNewSubmenu) && !hasCustom(admin));
    tab.administratorBrowsing = false;

    TEST_CHECK(order(FileManagerTestAccess::emptyMenu(manager)) == order(defaultEmpty));
    TEST_CHECK(settings.saveContextMenuLayout(Menu::Empty, {{"switch_view"}, {"paste", false}}));
    const auto empty = FileManagerTestAccess::emptyMenu(manager);
    TEST_CHECK(empty.front().id == kToggleViewMode && !row(empty, kPaste));

    TEST_CHECK(settings.saveContextMenuLayout(
        Menu::Places,
        {{"place_mount"}, {"place_open"}, {"place_hide", false}}
    ));
    const auto places = FileManagerTestAccess::placeMenu(manager, place);
    TEST_CHECK(
        places.front().id == kPlaceMount && !row(places, kPlaceOpen) && !row(places, kPlaceHide)
    );

    TEST_CHECK(
        settings.saveContextMenuLayout(Menu::Tab, {{"tab_close_right"}, {"tab_new", false}})
    );
    const auto tabs = FileManagerTestAccess::tabMenu(manager);
    TEST_CHECK(
        tabs.front().id == kTabContextCloseRight
        && !tabs.front().enabled
        && !row(tabs, kTabContextNew)
    );
    TEST_CHECK(settings.resetContextMenuLayout(Menu::Tab));
    TEST_CHECK(order(FileManagerTestAccess::tabMenu(manager)) == order(defaultTab));
    TEST_CHECK(order(FileManagerTestAccess::placeMenu(manager, place)) == order(places));
  }
} // namespace

int main() {
  return nythera::test::runTest([] {
    const nythera::test::ScopedTestEnv env({.prefix = "stage4c-context-menus", .setXdgDirs = true});
    setApplicationRuntimeIdentity(filesApplicationIdentity());
    testProjection();
    testPersistence(env);
    testOwners(env);
  });
}

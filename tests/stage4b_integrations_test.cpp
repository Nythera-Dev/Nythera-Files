#include "core/files/resource_paths.h"
#include "filemanager/app/file_manager.h"
#include "filemanager/app/files_identity.h"
#include "filemanager/config/inherited_preferences.h"
#include "filemanager/integrations/custom_actions.h"
#include "filemanager/integrations/document_templates.h"
#include "filemanager/settings/settings_category.h"
#include "test_check.h"
#include "test_isolation.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iterator>
#include <sys/prctl.h>
#include <unistd.h>

class FileManagerTestAccess {
public:
  static auto& settings(FileManager& manager) { return manager.m_settings; }
  static auto& tab(FileManager& manager) { return manager.activeTab(); }
  static const auto& status(const FileManager& manager) { return manager.m_status.m_statusMessage; }
  static bool creationPending(FileManager& manager) {
    return !manager.m_inlineEdit.m_createRequests.empty();
  }
  static auto& menus(FileManager& manager) { return manager.m_menus; }
  static void browse(FileManager& manager, const std::filesystem::path& path) {
    manager.m_navigation.navigate(path);
  }
  static auto contextActions(FileManager& manager) {
    std::vector<ContextMenuControlEntry> rows;
    manager.m_menus.appendCustomActions(rows, filemanager::custom_actions::Placement::Context);
    return rows;
  }
};

namespace {
  namespace fs = std::filesystem;
  using namespace filemanager;
  using custom_actions::Placement;
  using nythera::test::ScopedTestEnv;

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

  void testPersistence(const ScopedTestEnv& env) {
    const auto dir = env.config() / "action-config";
    const auto main = dir / "config.toml";
    const auto included = dir / "actions.toml";
    write(main, "[include]\nfiles = ['actions.toml']\n");
    write(included, "[files.custom_actions.keep-id]\nname = 'Before'\ncommand = '/bin/true %f'\n");
    filemanager::InheritedPreferences shell;
    FileManagerSettings settings(shell, dir);
    auto action = settings.customAction("keep-id").value();
    action.name = "After";
    action.description = "Run it";
    action.icon = "document-open";
    action.mimeTypes = "text/*";
    action.pattern = "*.txt";
    action.directories = true;
    action.toolsMenu = true;
    action.contextMenu = false;
    action.multiple = true;
    action.command = "/bin/true %F";
    action.enabled = false;
    TEST_CHECK(settings.setCustomAction(action));
    TEST_CHECK(read(included).contains("After") && read(included).contains("tools_menu"));
    TEST_CHECK(!read(included).contains("files =") && !read(main).contains("After"));

    FileManagerSettings shared(shell, dir);
    TEST_CHECK(shared.customAction(action.id) == action);
    action.enabled = true;
    TEST_CHECK(settings.setCustomAction(action));
    waitFor([&] {
      std::vector<pollfd> fds;
      const auto start = shared.addPollFds(fds);
      if (::poll(fds.data(), fds.size(), 0) > 0)
        shared.dispatch(fds, start);
      return shared.customAction(action.id) == action;
    });
    TEST_CHECK(!read(included).contains("enabled"));

    const auto saved = read(included);
    write(included, "[files.custom_actions.keep-id]\nname = 12\ncommand = '/bin/true'\n");
    TEST_CHECK(!shared.reload());
    TEST_CHECK(shared.customAction(action.id) == action);
    TEST_CHECK(!shared.removeCustomAction(action.id));
    TEST_CHECK(read(included).contains("name = 12"));
    write(included, saved);
    TEST_CHECK(shared.reload());
    TEST_CHECK(shared.removeCustomAction(action.id));
    TEST_CHECK(shared.customActions().empty() && !read(included).contains("After"));

    action.id = "a-new-id";
    TEST_CHECK(shared.setCustomAction(action));
    TEST_CHECK(shared.customAction(action.id) == action);
    TEST_CHECK(shared.resetKeys(categoryResettableKeys(SettingsCategory::Customisation)));
    TEST_CHECK(shared.customActions().empty());
    TEST_CHECK(!shared.hasPreferenceKey({"files", "custom_actions"}));
  }

  void
  testTemplateMenus(FileManager& manager, const ScopedTestEnv& env, const fs::path& templates) {
    auto& menus = FileManagerTestAccess::menus(manager);
    auto& tab = FileManagerTestAccess::tab(manager);
    std::error_code error;
    TEST_CHECK(document_templates::userDirectory() == templates);
    TEST_CHECK(document_templates::ensureUserDirectory(error) == templates && !error);
    const auto source = templates / "Letter With Spaces.txt";
    const auto existing = env.work() / source.filename();
    const auto created = env.work() / "Letter With Spaces 2.txt";
    write(source, "template bytes");
    write(templates / ".hidden", "hidden");
    fs::create_directory(templates / "subfolder");
    fs::create_symlink(source, templates / "linked.txt");
    write(existing, "existing bytes");
    const auto discovered = document_templates::user();
    TEST_CHECK(discovered.size() == 1 && discovered.front().source == source);
    TEST_CHECK(document_templates::bundled().size() == 3);
    const auto menu = menus.newItemMenu();
    const auto userRow = std::ranges::find(
        menu.submenuEntries,
        "Letter With Spaces.txt",
        &ContextMenuControlEntry::label
    );
    TEST_CHECK(
        userRow != menu.submenuEntries.end()
        && userRow->enabled
        && menu_id::isUserTemplate(userRow->id)
    );

    tab.administratorBrowsing = true;
    const auto admin = menus.newItemMenu();
    TEST_CHECK(std::ranges::none_of(admin.submenuEntries, [](const auto& row) {
      return menu_id::isUserTemplate(row.id);
    }));
    menus.activateEntry(*userRow);
    TEST_CHECK(FileManagerTestAccess::status(manager).contains("unavailable"));
    TEST_CHECK(!fs::exists(created));
    tab.administratorBrowsing = false;

    menus.activateEntry(*userRow);
    waitFor([&] {
      return !FileManagerTestAccess::creationPending(manager) && !tab.session.loading();
    });
    TEST_CHECK(read(created) == "template bytes");
    TEST_CHECK(read(existing) == "existing bytes");
    fs::remove(source);
    TEST_CHECK(!menus.documentTemplate(userRow->id));
    write(templates / "Replacement.md", "replacement bytes");
    const auto updated = menus.newItemMenu();
    TEST_CHECK(std::ranges::none_of(updated.submenuEntries, [id = userRow->id](const auto& row) {
      return row.id == id;
    }));
    TEST_CHECK(std::ranges::any_of(updated.submenuEntries, [](const auto& row) {
      return row.label == "Replacement.md";
    }));
    const auto office = menus.documentTemplate(menu_id::kCreateDocument).value();
    menus.activateEntry({.id = office.builtinMenuId});
    waitFor([&] {
      return !FileManagerTestAccess::creationPending(manager) && !tab.session.loading();
    });
    TEST_CHECK(read(env.work() / office.defaultName) == read(office.source));

    write(env.config() / "user-dirs.dirs", "XDG_TEMPLATES_DIR=\"$HOME/\"\n");
    g_reload_user_special_dirs_cache();
    TEST_CHECK(document_templates::userDirectory().empty());
    TEST_CHECK(document_templates::user().empty());
    TEST_CHECK(document_templates::ensureUserDirectory(error).empty() && !error);
  }

  void testActions(
      FileManager& manager,
      const ScopedTestEnv& env,
      const fs::path& first,
      const fs::path& second
  ) {
    auto& menus = FileManagerTestAccess::menus(manager);
    auto& tab = FileManagerTestAccess::tab(manager);
    auto& settings = FileManagerTestAccess::settings(manager);

    const auto recorder = env.state() / "record";
    const auto marker = env.state() / "launch";
    write(
        recorder,
        "#!/bin/sh\n"
        "{ /usr/bin/id -u; printf '%s\\n' \"$PWD\" \"$@\"; "
        "while read -r key value; do [ \"$key\" != NoNewPrivs: ] || printf '%s\\n' \"$value\"; "
        "done "
        "</proc/self/status; } > '"
            + marker.string()
            + ".pending'\nexec /usr/bin/mv '"
            + marker.string()
            + ".pending' '"
            + marker.string()
            + "'\n"
    );
    fs::permissions(recorder, fs::perms::owner_exec, fs::perm_options::add);
    const std::array selected{first.string(), second.string()};
    CustomAction action{
        .id = "test-stable-id",
        .name = "Record selection",
        .command = recorder.string() + " '100%% literal' %F",
        .mimeTypes = "text/*",
        .pattern = "*.md;*.txt",
        .multiple = true
    };
    TEST_CHECK(custom_actions::eligible(action, Placement::Context, selected));
    TEST_CHECK(!custom_actions::eligible(action, Placement::Tools, selected));
    const auto argv = custom_actions::arguments(action, selected).value();
    TEST_CHECK(
        (argv
         == std::vector{recorder.string(), std::string("100% literal"), selected[0], selected[1]})
    );
    const std::array mixed{first.string(), env.work().string()};
    TEST_CHECK(!custom_actions::eligible(action, Placement::Context, mixed));
    auto altered = action;
    altered.pattern = "*";
    altered.directories = true;
    TEST_CHECK(custom_actions::eligible(altered, Placement::Context, mixed));
    altered.mimeTypes = "image/*";
    TEST_CHECK(!custom_actions::eligible(altered, Placement::Context, mixed));
    altered.command = "/bin/true %f";
    TEST_CHECK(!custom_actions::arguments(altered, selected));
    altered.multiple = false;
    TEST_CHECK(!custom_actions::eligible(altered, Placement::Context, selected));
    altered.command = "/bin/true %u";
    TEST_CHECK(
        custom_actions::arguments(altered, std::span(selected).first(1))
            ->back()
            .starts_with("file:///")
    );
    altered.command = "/bin/true --file=%f";
    TEST_CHECK(!custom_actions::arguments(altered, std::span(selected).first(1)));
    altered.command = "/bin/true";
    TEST_CHECK(
        custom_actions::arguments(altered, std::span(selected).first(1))->back() == selected[0]
    );

    TEST_CHECK(settings.setCustomAction(action));
    tab.setSelection({selected[0], selected[1]}, first, first);
    const auto context = FileManagerTestAccess::contextActions(manager);
    TEST_CHECK(
        context.size() == 2 && context.front().separator && context.back().label == action.name
    );
    const auto contextId = context.back().id;
    const auto toolsBefore = menus.toolsMenuEntries();
    TEST_CHECK(std::ranges::none_of(toolsBefore, [&](const auto& row) {
      return row.label == action.name;
    }));

    action.toolsMenu = true;
    TEST_CHECK(settings.setCustomAction(action));
    menus.activateEntry(context.back()); // stale definition must not run
    TEST_CHECK(FileManagerTestAccess::status(manager).contains("no longer available"));
    TEST_CHECK(!fs::exists(marker));
    const auto contextAfter = FileManagerTestAccess::contextActions(manager);
    TEST_CHECK(contextAfter.back().id == contextId);
    const auto tools = menus.toolsMenuEntries();
    const auto row = std::ranges::find(tools, action.name, &ContextMenuControlEntry::label);
    TEST_CHECK(
        row != tools.end() && row->id != contextId && row->id >= menu_id::kFirstToolsCustomAction
    );
    const auto ordered = tab.selectedPathsOrdered();
    TEST_CHECK(ordered.size() == 2);
    const auto expected = std::to_string(getuid())
        + "\n"
        + env.work().string()
        + "\n100% literal\n"
        + ordered[0]
        + "\n"
        + ordered[1]
        + "\n1\n";
    TEST_CHECK(getuid() != 0);
    const auto parentNoNewPrivs = prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0);
    TEST_CHECK(parentNoNewPrivs == 0 || parentNoNewPrivs == 1);
    tab.administratorBrowsing = true; // GUI-side mode flag, with no privileged helper or session.
    menus.activateEntry(*row);
    waitFor([&] { return read(marker) == expected; });
    tab.administratorBrowsing = false;
    fs::remove(marker);

    TEST_CHECK(prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) == parentNoNewPrivs);
    g_autoptr(GError) launchError = nullptr;
    g_autoptr(GAppInfo) ordinaryApp = g_app_info_create_from_commandline(
        recorder.c_str(),
        "Recorder",
        G_APP_INFO_CREATE_NONE,
        &launchError
    );
    TEST_CHECK(ordinaryApp && !launchError);
    TEST_CHECK(
        FileLaunchController::launchApplicationForFile(ordinaryApp, first, &launchError)
        && !launchError
    );
    waitFor([&] { return !read(marker).empty(); });
    TEST_CHECK(
        read(marker).ends_with(first.string() + "\n" + std::to_string(parentNoNewPrivs) + "\n")
    );
    fs::remove(marker);

    tab.selectSingle(first);
    menus.activateEntry(*row); // stale selection must not run
    TEST_CHECK(FileManagerTestAccess::status(manager).contains("no longer available"));
    TEST_CHECK(!fs::exists(marker));
    action.enabled = false;
    TEST_CHECK(settings.setCustomAction(action));
    TEST_CHECK(FileManagerTestAccess::contextActions(manager).empty());
    const auto disabledTools = menus.toolsMenuEntries();
    TEST_CHECK(std::ranges::none_of(disabledTools, [&](const auto& entry) {
      return entry.label == action.name;
    }));
  }
} // namespace

int main() {
  return nythera::test::runTest([] {
    const ScopedTestEnv env({.prefix = "stage4b-integrations", .setXdgDirs = true});
    setApplicationRuntimeIdentity(filesApplicationIdentity());
    const auto templates = env.home() / "My Templates";
    write(env.config() / "user-dirs.dirs", "XDG_TEMPLATES_DIR=\"$HOME/My Templates\"\n");
    write(env.data() / "mime/globs2", "50:text/plain:*.txt\n");
    write(env.data() / "mime/types", "text/plain\n");
    const auto first = env.work() / "one 'quote'; dollar$.txt";
    const auto second = env.work() / "two with spaces.txt";
    write(first, "one");
    write(second, "two");
    testPersistence(env);
    FileManager manager(env.work().string());
    FileManagerTestAccess::browse(manager, env.work());
    waitFor([&] { return !FileManagerTestAccess::tab(manager).session.loading(); });
    testTemplateMenus(manager, env, templates);
    waitFor([&] { return !FileManagerTestAccess::tab(manager).session.loading(); });
    testActions(manager, env, first, second);
  });
}

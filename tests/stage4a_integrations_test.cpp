#include "archive_rar_fixtures.h"
#include "config/config_service.h"
#include "filemanager/app/file_manager.h"
#include "filemanager/archive/archive_backend.h"
#include "filemanager/archive/file_archive_actions.h"
#include "filemanager/integrations/application_associations.h"
#include "filemanager/integrations/external_tools.h"
#include "filemanager/properties/property_operations.h"
#include "filemanager/settings/settings_category.h"
#include "test_check.h"
#include "test_isolation.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>

class FileManagerTestAccess {
public:
  static auto& settings(FileManager& manager) { return manager.m_settings; }
  static auto& tab(FileManager& manager) { return manager.activeTab(); }
  static void activate(FileManager& manager, const std::filesystem::path& path) {
    manager.activatePath(path);
  }
  static void browse(FileManager& manager, const std::filesystem::path& path) {
    manager.m_navigation.navigate(path);
  }

  static bool launchTerminal(FileManager& manager) {
    auto& launcher = manager.m_launcher;
    const auto rows = launcher.externalToolMenuRows();
    TEST_CHECK(
        !rows.empty() && rows.front().activateMainSection && rows.front().submenuEntries.size() == 2
    );
    return launcher.launchExternalTool(
        static_cast<std::size_t>(rows.front().id - filemanager::menu_id::kFirstExternalToolApp)
    );
  }

  static void
  launch(FileManager& manager, const std::filesystem::path& path, std::function<void()> success) {
    g_autoptr(GFile) file = g_file_new_for_path(path.c_str());
    manager.m_launcher.launchFileUri(manager.activeTab().id, file, {}, std::move(success));
  }
};

namespace {
  namespace fs = std::filesystem;
  namespace tools = filemanager::external_tools;
  namespace associations = filemanager::application_associations;
  using namespace filemanager;

  void write(const fs::path& path, std::string_view content) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path);
    TEST_CHECK(out.write(content.data(), static_cast<std::streamsize>(content.size())));
  }

  std::string read(const fs::path& path) {
    std::ifstream file(path);
    return {std::istreambuf_iterator<char>(file), {}};
  }

  void waitFor(const auto& ready) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!ready()) {
      TEST_CHECK(std::chrono::steady_clock::now() < deadline);
      if (!g_main_context_iteration(nullptr, FALSE))
        g_usleep(1000);
    }
  }

  void addDesktop(
      const fs::path& dir,
      const std::string& id,
      const std::string& name,
      const std::string& command,
      const std::string& extra
  ) {
    write(
        dir / id,
        "[Desktop Entry]\nType=Application\nName=" + name + "\nExec=" + command + "\n" + extra
    );
  }

  void testPreferences(const nythera::test::ScopedTestEnv& env) {
    const auto dir = env.config() / "stage4a-preferences";
    const auto included = dir / "overrides.toml";
    const auto main = dir / "config.toml";
    write(main, "[include]\nfiles = ['overrides.toml']\n");
    write(
        included,
        "[files]\npreferred_terminal = 'desktop:original.desktop'\n"
        "[files.file_associations]\n'application/pdf' = 'placeholder.desktop'\n"
    );
    ConfigService shell(ConfigService::SettingsAccess::InheritanceOnly);
    FileManagerSettings settings(shell, dir);
    using Mode = tools::Preference::Mode;
    const tools::Preference installed{Mode::Application, "terminal.desktop"};
    const tools::Preference custom{Mode::Custom, "/usr/bin/printf 'a b %s'"};
    TEST_CHECK(settings.toolPreference(tools::Tool::DiskUsage) == tools::Preference{});
    TEST_CHECK(!settings.preferExternalArchives());
    TEST_CHECK(settings.avoidRedundantExtractionFolders());
    TEST_CHECK(settings.setToolPreference(tools::Tool::Terminal, installed));
    TEST_CHECK(settings.setToolPreference(tools::Tool::Compare, custom));
    TEST_CHECK(settings.setPreferExternalArchives(true));
    TEST_CHECK(settings.setFileAssociation("application/vnd.example.foo", "override.desktop"));
    TEST_CHECK(settings.setFileAssociation("text/plain", "override.desktop"));
    TEST_CHECK(read(included).contains("desktop:terminal.desktop"));
    TEST_CHECK(read(included).contains("application/vnd.example.foo"));
    TEST_CHECK(!read(main).contains("terminal.desktop"));

    FileManagerSettings reloaded(shell, dir);
    TEST_CHECK(reloaded.toolPreference(tools::Tool::Terminal) == installed);
    TEST_CHECK(reloaded.toolPreference(tools::Tool::Compare) == custom);
    TEST_CHECK(reloaded.preferExternalArchives());
    TEST_CHECK(reloaded.fileAssociation("application/vnd.example.foo") == "override.desktop");
    TEST_CHECK(reloaded.setFileAssociation("text/plain", {}));
    TEST_CHECK(reloaded.fileAssociation("text/plain").empty() && reloaded.hasFileAssociations());

    const auto previous = read(included);
    write(included, "[files]\nprefer_external_archives = 3\n");
    TEST_CHECK(!reloaded.reload());
    TEST_CHECK(
        reloaded.preferExternalArchives()
        && reloaded.fileAssociation("application/vnd.example.foo") == "override.desktop"
    );
    TEST_CHECK(!reloaded.setPreferExternalArchives(false));
    TEST_CHECK(read(included).contains("= 3"));
    write(included, previous);
    TEST_CHECK(reloaded.reload());

    TEST_CHECK(reloaded.resetKeys(categoryResettableKeys(SettingsCategory::Integrations)));
    TEST_CHECK(!reloaded.preferExternalArchives());
    TEST_CHECK(!reloaded.hasFileAssociations());
    TEST_CHECK(!reloaded.hasPreferenceKey({"files", "file_associations"}));
    TEST_CHECK(reloaded.toolPreference(tools::Tool::Compare) == tools::Preference{});
    TEST_CHECK(reloaded.toolPreference(tools::Tool::Terminal) == tools::Preference{});
    TEST_CHECK(
        !read(included).contains("override.desktop")
        && !read(included).contains("preferred_terminal")
    );
  }

  void testResolution(
      const nythera::test::ScopedTestEnv& env,
      const fs::path& recorder,
      const fs::path& marker
  ) {
    using Mode = tools::Preference::Mode;
    const auto apps = tools::discover();
    const auto& terminal = apps[static_cast<std::size_t>(tools::Tool::Terminal)];
    const auto id = [](const tools::Choice& choice) {
      return std::string(g_app_info_get_id(G_APP_INFO(choice.app.get())));
    };
    TEST_CHECK(
        id(tools::preferredChoice(terminal, tools::Tool::Terminal, {})) == "system-terminal.desktop"
    );
    TEST_CHECK(
        id(tools::preferredChoice(
            terminal,
            tools::Tool::Terminal,
            {Mode::Application, "preferred-terminal.desktop"}
        ))
        == "preferred-terminal.desktop"
    );
    TEST_CHECK(
        id(tools::preferredChoice(
            terminal,
            tools::Tool::Terminal,
            {Mode::Application, "missing.desktop"}
        ))
        == "system-terminal.desktop"
    );
    TEST_CHECK(
        id(tools::preferredChoice(
            terminal,
            tools::Tool::Terminal,
            {Mode::Application, "override.desktop"}
        ))
        == "system-terminal.desktop"
    );
    TEST_CHECK(
        id(tools::preferredChoice(
            terminal,
            tools::Tool::Terminal,
            {Mode::Custom, "/missing/no-terminal"}
        ))
        == "system-terminal.desktop"
    );

    const auto work = env.work() / "directory with spaces";
    fs::create_directory(work);
    const auto choice = tools::explicitChoice(
        tools::Tool::Terminal,
        {Mode::Custom, recorder.string() + " 'terminal 100% literal'"}
    );
    g_autoptr(GError) error = nullptr;
    TEST_CHECK(tools::launch(choice, tools::Tool::Terminal, std::array{work.string()}, &error));
    waitFor([&] { return read(marker) == "terminal 100% literal\n" + work.string() + "\n"; });
    fs::remove(marker);

    const auto first = work / "first 'file'";
    const auto second = work / "second file";
    write(first, "one");
    write(second, "two");
    const auto compare =
        tools::explicitChoice(tools::Tool::Compare, {Mode::Custom, recorder.string() + " compare"});
    TEST_CHECK(
        !tools::validTargets(tools::Tool::Compare, std::array{first.string(), first.string()})
    );
    TEST_CHECK(
        tools::launch(
            compare,
            tools::Tool::Compare,
            std::array{first.string(), second.string()},
            &error
        )
    );
    waitFor([&] {
      return read(marker)
          == "compare\n" + work.string() + "\n" + first.string() + "\n" + second.string() + "\n";
    });
    fs::remove(marker);
  }

  void testFileLaunchAndArchiveRouting(
      const nythera::test::ScopedTestEnv& env,
      const fs::path& recorder,
      const fs::path& marker
  ) {
    const auto source = env.work() / "source file.txt";
    write(source, "plain text\n");
    FileManager manager(env.work().string());
    auto& settings = FileManagerTestAccess::settings(manager);
    auto& tab = FileManagerTestAccess::tab(manager);
    const auto appId = [](const associations::App& app) {
      return app ? std::string(g_app_info_get_id(app.get())) : std::string{};
    };
    FileManagerTestAccess::browse(manager, env.work());
    waitFor([&] { return !tab.session.loading(); });
    using Mode = tools::Preference::Mode;
    TEST_CHECK(settings.setToolPreference(
        tools::Tool::Terminal,
        {Mode::Application, "preferred-terminal.desktop"}
    ));
    TEST_CHECK(FileManagerTestAccess::launchTerminal(manager));
    waitFor([&] { return read(marker) == "preferred-terminal\n" + env.work().string() + "\n"; });
    fs::remove(marker);
    TEST_CHECK(
        settings.setToolPreference(tools::Tool::Terminal, {Mode::Application, "missing.desktop"})
    );
    TEST_CHECK(FileManagerTestAccess::launchTerminal(manager));
    waitFor([&] { return read(marker) == "system-terminal\n" + env.work().string() + "\n"; });
    fs::remove(marker);
    TEST_CHECK(settings.toolPreference(tools::Tool::Terminal).value == "missing.desktop");

    const auto updatedSystem = associations::installedApplication("system-next.desktop");
    TEST_CHECK(updatedSystem);
    TEST_CHECK(settings.setFileAssociation("text/plain", "override.desktop"));
    TEST_CHECK(
        appId(associations::effectiveDefault("text/plain", settings.fileAssociation("text/plain")))
        == "override.desktop"
    );
    TEST_CHECK(!associations::installedApplication("override.desktop", true));
    const auto choices = associations::applicationChoices("text/plain");
    TEST_CHECK(std::ranges::any_of(choices, [&](const auto& choice) {
      return appId(choice.app) == "override.desktop" && !choice.compatible;
    }));
    TEST_CHECK(appId(associations::systemDefault("text/plain")) == "system.desktop");
    g_autoptr(GError) error = nullptr;
    TEST_CHECK(savePropertyDefaultApplication(updatedSystem.get(), "text/plain", &error));
    TEST_CHECK(settings.fileAssociation("text/plain") == "override.desktop");

    const auto launch = [&](const fs::path& target, const std::string& expected) {
      bool complete = false;
      FileManagerTestAccess::launch(manager, target, [&] { complete = true; });
      waitFor([&] { return complete && read(marker).starts_with(expected + "\n"); });
      TEST_CHECK(read(marker).ends_with(target.string() + "\n"));
      fs::remove(marker);
    };
    const auto empty = env.work() / "empty file.txt";
    write(empty, "");
    g_autoptr(GFile) emptyFile = g_file_new_for_path(empty.c_str());
    g_autoptr(GFileInfo) emptyInfo = g_file_query_info(
        emptyFile,
        G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE,
        G_FILE_QUERY_INFO_NONE,
        nullptr,
        nullptr
    );
    TEST_CHECK(emptyInfo);
    TEST_CHECK(g_str_equal(g_file_info_get_content_type(emptyInfo), "application/x-zerosize"));
    g_autofree gchar* emptyGuess =
        g_content_type_guess(empty.filename().c_str(), nullptr, 0, nullptr);
    TEST_CHECK(emptyGuess && g_str_equal(emptyGuess, "text/plain"));
    launch(empty, "files-override");
    launch(source, "files-override");
    TEST_CHECK(settings.setFileAssociation("text/plain", "not-installed.desktop"));
    launch(source, "system-next");
    TEST_CHECK(settings.fileAssociation("text/plain") == "not-installed.desktop");
    TEST_CHECK(settings.setFileAssociation("text/plain", {}));
    TEST_CHECK(!settings.hasFileAssociations());
    launch(empty, "system-next");
    launch(source, "system-next");
    TEST_CHECK(appId(associations::systemDefault("text/plain")) == "system-next.desktop");

    using Route = ArchiveOpenRoute;
    TEST_CHECK(archiveOpenRoute(true, false, true) == Route::Native);
    TEST_CHECK(archiveOpenRoute(true, true, true) == Route::External);
    TEST_CHECK(archiveOpenRoute(true, true, false) == Route::Native);
    TEST_CHECK(archiveOpenRoute(false, false, true) == Route::External);
    TEST_CHECK(archiveOpenRoute(false, true, false) == Route::File);

#ifdef NYTHERA_FILES_ARCHIVES
    const auto zip = env.work() / "supported archive.zip";
    const auto rar = env.work() / "multipart.rar";
    const auto bad = env.work() / "damaged.zip";
    TEST_CHECK(
        archive_backend::compress(
            std::array{source},
            zip,
            archive_backend::Format::Zip,
            archive_backend::Level::Balanced
        )
            .ok
    );
    const auto fixture =
        std::ranges::find(rar_fixtures::archives, "rar4-volume", &rar_fixtures::Fixture::name);
    TEST_CHECK(fixture != rar_fixtures::archives.end());
    gsize length = 0;
    g_autofree guchar* data = g_base64_decode(std::string(fixture->base64).c_str(), &length);
    write(rar, {reinterpret_cast<const char*>(data), length});
    write(bad, "not a valid zip file");

    FileManagerTestAccess::browse(manager, env.work());
    waitFor([&] { return !tab.session.loading(); });
    FileManagerTestAccess::activate(manager, zip);
    waitFor([&] { return tab.session.archiveCatalogue() != nullptr; });
    TEST_CHECK(tab.session.browsingArchive() && !fs::exists(marker));
    FileManagerTestAccess::browse(manager, env.work());
    waitFor([&] { return !tab.session.loading(); });

    TEST_CHECK(settings.setToolPreference(
        tools::Tool::Archive,
        {tools::Preference::Mode::Custom, recorder.string() + " archive"}
    ));
    TEST_CHECK(settings.setPreferExternalArchives(true));
    FileManagerTestAccess::activate(manager, zip);
    waitFor([&] { return read(marker).ends_with(zip.string() + "\n"); });
    TEST_CHECK(!tab.session.browsingArchive());
    fs::remove(marker);

    TEST_CHECK(settings.setPreferExternalArchives(false));
    const auto history = tab.session.backHistory().size();
    FileManagerTestAccess::activate(manager, rar);
    waitFor([&] {
      return !tab.session.loading()
          && !tab.session.browsingArchive()
          && read(marker).ends_with(rar.string() + "\n");
    });
    TEST_CHECK(tab.session.path() == env.work() && tab.session.backHistory().size() == history);
    fs::remove(marker);

    FileManagerTestAccess::activate(manager, bad);
    waitFor([&] { return !tab.session.loading(); });
    TEST_CHECK(tab.session.browsingArchive() && !fs::exists(marker));
#endif
  }

} // namespace

int main() {
  return nythera::test::runTest([] {
    const nythera::test::ScopedTestEnv env({.prefix = "stage4a-integrations", .setXdgDirs = true});
    // A private MIME database plus inert fixtures for real GIO resolution and execution.
    write(
        env.data() / "mime/globs2",
        "50:text/plain:*.txt\n50:application/zip:*.zip\n50:application/vnd.rar:*.rar\n"
    );
    write(env.data() / "mime/types", "text/plain\napplication/zip\napplication/vnd.rar\n");
    const auto marker = env.state() / "launch";
    const auto recorder = env.work() / "record-arguments";
    write(
        recorder,
        "#!/bin/sh\n{ printf '%s\\n' \"$1\" \"$PWD\"; shift; if [ $# -gt 0 ]; then printf '%s\\n' "
        "\"$@\"; fi; } > '"
            + marker.string()
            + ".pending'\nexec /usr/bin/mv '"
            + marker.string()
            + ".pending' '"
            + marker.string()
            + "'\n"
    );
    fs::permissions(recorder, fs::perms::owner_exec, fs::perm_options::add);
    const auto apps = env.data() / "applications";
    const auto command = recorder.string();
    addDesktop(
        apps,
        "system.desktop",
        "System App",
        command + " system %f",
        "MimeType=text/plain;\n"
    );
    addDesktop(
        apps,
        "system-next.desktop",
        "New System App",
        command + " system-next %f",
        "MimeType=text/plain;\n"
    );
    addDesktop(apps, "override.desktop", "Files App", command + " files-override %f", "");
    addDesktop(
        apps,
        "system-terminal.desktop",
        "System Terminal",
        command + " system-terminal",
        "Categories=System;TerminalEmulator;\n"
    );
    addDesktop(
        apps,
        "preferred-terminal.desktop",
        "Files Terminal",
        command + " preferred-terminal",
        "Categories=System;TerminalEmulator;\n"
    );
    addDesktop(
        apps,
        "archive.desktop",
        "Archive App",
        command + " archive-auto %f",
        "MimeType=application/zip;application/vnd.rar;\n"
    );
    write(
        apps / "mimeinfo.cache",
        "[MIME Cache]\ntext/plain=system.desktop;system-next.desktop;\n"
        "application/zip=archive.desktop;\napplication/vnd.rar=archive.desktop;\n"
    );
    write(
        env.config() / "mimeapps.list",
        "[Default Applications]\ntext/plain=system.desktop;\n"
        "application/zip=archive.desktop;\napplication/vnd.rar=archive.desktop;\n"
    );
    write(env.config() / "xdg-terminals.list", "system-terminal.desktop\n");
    testPreferences(env);
    testResolution(env, recorder, marker);
    testFileLaunchAndArchiveRouting(env, recorder, marker);
  });
}

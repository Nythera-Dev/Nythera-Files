#include "filemanager/config/file_manager_settings.h"
#include "filemanager/config/files_runtime_state.h"
#include "filemanager/config/inherited_preferences.h"
#include "filemanager/directory/folder_icon_store.h"
#include "filemanager/settings/settings_category.h"
#include "test_isolation.h"

#include <algorithm>
#include <fstream>
#include <iterator>

namespace {
  namespace fs = std::filesystem;
  using filemanager::FileManagerSettings;
  using filemanager::SettingsCategory;

  void write(const fs::path& path, std::string_view text) {
    std::ofstream file(path);
    TEST_CHECK(file << text);
  }

  std::string read(const fs::path& path) {
    std::ifstream file(path);
    TEST_CHECK(file);
    return {std::istreambuf_iterator<char>(file), {}};
  }

  void run() {
    const nythera::test::ScopedTestEnv env({.prefix = "files-folder-views"});
    const auto documents = env.home() / "Relocated Docs";
    const auto custom = env.work() / "a folder.with spaces";
    TEST_CHECK(fs::create_directory(documents));
    TEST_CHECK(fs::create_directory(custom));
    const auto pictures = env.work() / "Picture library";
    const auto videos = env.work() / "Video library";
    TEST_CHECK(fs::create_directory(pictures));
    TEST_CHECK(fs::create_directory(videos));
    fs::create_directory_symlink(pictures, env.home() / "Pictures");
    fs::create_directory_symlink(videos, env.home() / "Linked Videos");
    fs::create_directory_symlink(env.work() / "missing", env.home() / "Music");
    write(
        env.config() / "user-dirs.dirs",
        "XDG_DOCUMENTS_DIR=\"$HOME/Relocated Docs\"\nXDG_PICTURES_DIR=\"$HOME/\"\n"
        "XDG_VIDEOS_DIR=\"$HOME/Linked Videos\"\nXDG_MUSIC_DIR=\"$HOME/\"\n"
    );

    const auto dir = env.config() / "nythera/files";
    const auto primary = dir / "config.toml";
    const auto shared = env.work() / "shared-view-config";
    const auto link = dir / "shared-link";
    const auto state = env.state() / "nythera/files/state.toml";
    TEST_CHECK(fs::create_directories(dir));
    fs::create_symlink(shared, link);
    constexpr auto initialConfig =
        "[include]\nfiles = ['shared-link']\n[files]\nview_scale = 1.15\n";
    write(primary, initialConfig);
    write(
        shared,
        "# shared defaults\n[files.folder_views.documents]\nshow_hidden = true\nlist_view_scale = "
        "1.25\n"
    );

    filemanager::InheritedPreferences shell;
    FileManagerSettings settings(shell);
    using enum filemanager::folder_icons::StoragePreference;
    const nythera::config::ConfigKeyPath iconStorage{"files", "folder_icon_storage"};
    TEST_CHECK(settings.folderIconStorage() == Local);
    TEST_CHECK(settings.setFolderIconStorage(Directory));
    TEST_CHECK(settings.folderIconStorage() == Directory && settings.hasPreferenceKey(iconStorage));
    TEST_CHECK(settings.reset(iconStorage));
    TEST_CHECK(settings.folderIconStorage() == Local && !settings.hasPreferenceKey(iconStorage));
    filemanager::FilesRuntimeState runtime(state);
    const auto resolve = [&](const fs::path& path) {
      return FileManagerSettings::resolveDirectoryView(
          settings.preferences(),
          path,
          settings.autoSaveFolderView() ? runtime.loadFolderView(path) : toml::table{}
      );
    };

    TEST_CHECK(settings.autoSaveFolderView());
    const auto standard = filemanager::standardViewFolders();
    const auto standardPath = [&](std::string_view id) {
      const auto folder = std::ranges::find(standard, id, &filemanager::StandardViewFolder::id);
      TEST_CHECK(folder != standard.end());
      return folder->path;
    };
    TEST_CHECK(standardPath("pictures") == env.home() / "Pictures");
    TEST_CHECK(standardPath("videos") == env.home() / "Linked Videos");
    TEST_CHECK(standardPath("music").empty());
    for (const auto& [id, target] :
         {std::pair{"pictures", pictures}, std::pair{"videos", videos}}) {
      TEST_CHECK(settings.folderViewId(settings.preferences(), target) == id);
      auto view = resolve(target);
      view.widths[filemanager::ViewColumn::Size] = 175.F;
      TEST_CHECK(settings.saveDirectoryView(id, view, resolve(target)));
      TEST_CHECK(resolve(standardPath(id)) == view);
      TEST_CHECK(settings.loadDirectoryView(id) == view);
      TEST_CHECK(settings.resetFolderView(id));
      TEST_CHECK(resolve(target) == settings.loadDirectoryView());
    }
    TEST_CHECK(
        settings.loadDirectoryView().viewScale == 1.15F
        && settings.loadDirectoryView().gridScale == 1.15F
    );
    TEST_CHECK(settings.folderViewId(settings.preferences(), documents / ".") == "documents");
    TEST_CHECK(settings.folderViewId(settings.preferences(), env.home()) == "home");
    TEST_CHECK(resolve(documents).showHidden && resolve(documents).viewScale == 1.25F);
    TEST_CHECK(resolve(documents).gridScale == 1.15F && !resolve(documents / "child").showHidden);

    const auto global = settings.loadDirectoryView();
    auto updated = global;
    updated.gridScale = 1.0F; // Must override the non-default legacy fallback independently.
    updated.foldersFirst = false;
    updated.widths[filemanager::ViewColumn::Size] = 190.0F;
    updated.columns.move(filemanager::ViewColumn::Size, 0);
    updated.sidePadding = 16.0F;
    TEST_CHECK(settings.saveDirectoryView({}, updated, global));
    TEST_CHECK(settings.loadDirectoryView() == updated);
    TEST_CHECK(resolve(documents).gridScale == 1.0F && resolve(documents).viewScale == 1.25F);
    TEST_CHECK(resolve(documents).widths[filemanager::ViewColumn::Size] == 190.0F);
    TEST_CHECK(resolve(documents).columns.order.front() == filemanager::ViewColumn::Size);
    TEST_CHECK(!resolve(documents).foldersFirst && resolve(documents).sidePadding == 16.0F);

    auto before = resolve(custom);
    auto inPlace = before;
    inPlace.setMode(filemanager::BrowseViewMode::Column);
    inPlace.gridScale = 1.45F;
    TEST_CHECK(settings.setAutoSaveFolderView(false));
    {
      FileManagerSettings optedOut(shell);
      TEST_CHECK(!optedOut.autoSaveFolderView());
      TEST_CHECK(optedOut.hasPreferenceKey({"files", "auto_save_folder_view"}));
    }
    const auto beforeAutoSave = read(primary);
    TEST_CHECK(read(primary) == beforeAutoSave && resolve(custom) == before);
    TEST_CHECK(settings.reset({"files", "auto_save_folder_view"}));
    TEST_CHECK(settings.autoSaveFolderView());
    TEST_CHECK(!settings.preferences()["files"]["auto_save_folder_view"]);
    TEST_CHECK(runtime.saveFolderView(custom / ".", settings.directoryViewPatch(inPlace, before)));
    TEST_CHECK(resolve(custom) == inPlace && resolve(custom / "child") == before);
    filemanager::FilesRuntimeState reopenedState(state);
    const auto remembered = reopenedState.loadFolderView(custom);
    TEST_CHECK(remembered["view_mode"].value_or<std::string>("") == "column");
    const auto legacy =
        toml::parse("[files]\nview_mode = 'column'\n[files.folder_views.home]\ngrid_view = true");
    TEST_CHECK(
        FileManagerSettings::resolveDirectoryView(legacy, env.home()).mode()
        == filemanager::BrowseViewMode::Grid
    );
    TEST_CHECK(
        FileManagerSettings::resolveDirectoryView(legacy, custom).mode()
        == filemanager::BrowseViewMode::Column
    );
    TEST_CHECK(!settings.preferences()["files"]["folder_views"][custom.string()]);
    TEST_CHECK(!std::ranges::contains(settings.folderViewOverrides(), custom.string()));
    TEST_CHECK(fs::exists(state));

    TEST_CHECK(settings.setIncludeSubfolders("documents", true));
    const auto child = documents / "new child";
    TEST_CHECK(fs::create_directory(child));
    TEST_CHECK(resolve(child).showHidden && resolve(child).viewScale == 1.25F);
    auto childMemory = resolve(child);
    auto changedMemory = childMemory;
    changedMemory.showHidden = false;
    changedMemory.gridMode = true;
    TEST_CHECK(
        runtime.saveFolderView(child, settings.directoryViewPatch(changedMemory, childMemory))
    );
    TEST_CHECK(resolve(child).showHidden && resolve(child).gridMode);
    auto explicitChild = settings.loadDirectoryView(child.string());
    const auto inherited = explicitChild;
    explicitChild.showHidden = false;
    TEST_CHECK(settings.saveDirectoryView(child.string(), explicitChild, inherited));
    TEST_CHECK(!resolve(child).showHidden && resolve(child).gridMode);
    TEST_CHECK(!resolve(child / "deeper").gridMode && resolve(child / "deeper").showHidden);
    TEST_CHECK(settings.setIncludeSubfolders(child.string(), true));
    TEST_CHECK(!resolve(child / "deeper").showHidden);
    TEST_CHECK(settings.resetFolderView(child.string()));
    TEST_CHECK(settings.setIncludeSubfolders("documents", false));
    TEST_CHECK(
        !resolve(child).showHidden
        && resolve(child).viewScale == settings.loadDirectoryView().viewScale
    );
    TEST_CHECK(runtime.resetFolderView(child) && runtime.loadFolderView(child).empty());

    before = resolve(documents);
    auto edited = before;
    edited.showHidden =
        false; // Explicit folder override even though the global value is currently false.
    TEST_CHECK(settings.saveDirectoryView("documents", edited, before));
    TEST_CHECK(fs::is_symlink(link) && read(shared).contains("show_hidden = false"));
    TEST_CHECK(!toml::parse_file(primary.string())["files"]["folder_views"]["documents"]);

    FileManagerSettings reopened(shell);
    TEST_CHECK(reopened.loadDirectoryView("documents") == edited);
    TEST_CHECK(reopened.loadDirectoryView(custom.string()) == updated);
    TEST_CHECK(reopened.autoSaveFolderView());

    const auto validPrimary = read(primary);
    const auto validShared = read(shared);
    auto invalid = edited;
    invalid.sidePadding = 65.0F;
    TEST_CHECK(!settings.saveDirectoryView("documents", invalid, edited));
    TEST_CHECK(
        resolve(documents) == edited && read(shared) == validShared && read(primary) == validPrimary
    );
    write(shared, validShared + "search_grid_view = true\n");
    TEST_CHECK(!settings.reload() && resolve(documents) == edited);
    const auto loaded = nythera::config::mergeConfigWithSources(dir.string());
    const auto problem = filemanager::validateFilesConfig(loaded);
    TEST_CHECK(problem && fs::equivalent(problem->origin.file, shared));
    write(shared, validShared);
    TEST_CHECK(settings.reload());

    // A key-level reset removes lower-precedence definitions as well as the winner.
    write(primary, validPrimary + "\n[files.folder_views.documents]\nshow_hidden = true\n");
    TEST_CHECK(settings.reload() && resolve(documents).showHidden);
    TEST_CHECK(settings.reset(FileManagerSettings::directoryViewKey("documents", "show_hidden")));
    TEST_CHECK(!resolve(documents).showHidden && !read(shared).contains("show_hidden"));
    TEST_CHECK(resolve(documents).viewScale == 1.25F);
    TEST_CHECK(settings.resetFolderView("documents"));
    TEST_CHECK(resolve(documents) == settings.loadDirectoryView() && resolve(custom) == inPlace);

    TEST_CHECK(settings.setShowApplicationMenuBar(false));
    TEST_CHECK(settings.setAutoSaveFolderView(false));
    const auto pageKeys = filemanager::categoryResettableKeys(SettingsCategory::FilesAndFolders);
    TEST_CHECK(settings.resetKeys(pageKeys));
    TEST_CHECK(settings.folderViewOverrides().empty() && settings.autoSaveFolderView());
    TEST_CHECK(settings.loadDirectoryView() == filemanager::TabViewState{});
    TEST_CHECK(!settings.showApplicationMenuBar() && fs::is_symlink(link));
    TEST_CHECK(read(shared).contains("# shared defaults"));
    TEST_CHECK(fs::exists(state));

    TEST_CHECK(settings.saveDirectoryView(custom.string(), inPlace, filemanager::TabViewState{}));
    TEST_CHECK(settings.setAutoSaveFolderView(false));
    TEST_CHECK(resolve(custom).mode() == filemanager::BrowseViewMode::Column);
    TEST_CHECK(resolve(custom / "child").mode() == filemanager::BrowseViewMode::List);
    const auto globalKeys = filemanager::allResettablePreferenceKeys();
    TEST_CHECK(settings.resetKeys(globalKeys));
    TEST_CHECK(settings.folderViewOverrides().empty() && settings.showApplicationMenuBar());
    TEST_CHECK(settings.autoSaveFolderView());
    TEST_CHECK(settings.loadDirectoryView() == filemanager::TabViewState{});

    const auto globalOnly = toml::parse("[files]\nview_mode = 'list'\n");
    TEST_CHECK(!FileManagerSettings::hasSavedDirectoryViewMode(globalOnly, custom));
    TEST_CHECK(
        FileManagerSettings::hasSavedDirectoryViewMode(
            globalOnly,
            custom,
            toml::parse("view_mode = 'grid'")
        )
    );
    TEST_CHECK(
        FileManagerSettings::hasSavedDirectoryViewMode(
            globalOnly,
            custom,
            toml::parse("grid_view = true")
        )
    );
    const auto withFolderView = toml::parse(
        "[files]\nview_mode = 'list'\n[files.folder_views.\""
        + custom.string()
        + "\"]\nview_mode = 'grid'\n"
    );
    TEST_CHECK(FileManagerSettings::hasSavedDirectoryViewMode(withFolderView, custom));
    TEST_CHECK(!FileManagerSettings::hasSavedDirectoryViewMode(withFolderView, custom / "child"));
    const auto withSubfolders = toml::parse(
        "[files]\nview_mode = 'list'\n[files.folder_views.\""
        + custom.string()
        + "\"]\nview_mode = 'grid'\ninclude_subfolders = true\n"
    );
    TEST_CHECK(FileManagerSettings::hasSavedDirectoryViewMode(withSubfolders, custom / "child"));
  }
} // namespace

int main() { return nythera::test::runTest(run); }

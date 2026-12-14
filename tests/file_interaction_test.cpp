#include "filemanager/integrations/external_tools.h"
#include "filemanager/interaction/file_interaction.h"
#include "filemanager/menus/file_view_menu.h"
#include "filemanager/menus/menu_ids.h"
#include "filemanager/navigation/file_breadcrumbs.h"
#include "filemanager/operations/file_creation.h"
#include "filemanager/places/place_metadata.h"
#include "filemanager/views/view_columns.h"
#include "test_isolation.h"
#include "ui/dialogs/file_artwork.h"
#include "ui/dialogs/file_entry_appearance.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gio/gio.h>

int main() {
  return nythera::test::runTest([] {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-file-interaction"});
    constexpr auto testHome = "/home/example";
    TEST_CHECK(filemanager::isSmbLocationInput("smb://kangylabs.local/Broly"));
    TEST_CHECK(filemanager::isSmbLocationInput("SMB://kangylabs.local/Broly/subfolder"));
    TEST_CHECK(!filemanager::isSmbLocationInput("/mnt/Broly"));
    TEST_CHECK(!filemanager::isSmbLocationInput("~/Documents"));
    TEST_CHECK(!filemanager::isSmbLocationInput("smb:notes"));
    TEST_CHECK(filemanager::expandHomePath("~", testHome) == testHome);
    TEST_CHECK(filemanager::expandHomePath("~/", testHome) == testHome);
    TEST_CHECK(filemanager::expandHomePath("~/.config", testHome) == "/home/example/.config");
    TEST_CHECK(filemanager::expandHomePath("~/Documents", testHome) == "/home/example/Documents");
    TEST_CHECK(filemanager::expandHomePath("~/Documents", "/") == "/Documents");
    for (const auto* unchanged :
         {"/mnt/Media",
          "../folder/./item",
          "folder/~",
          "~other/.config",
          "$HOME",
          "file:///tmp/~/file",
          "trash:/",
          ""})
      TEST_CHECK(filemanager::expandHomePath(unchanged, testHome) == unchanged);

    nythera::test::ScopedTempDir creationTempDir("nythera-file-creation-test");
    const auto& creationRoot = creationTempDir.path();
    std::error_code creationError;
    const auto emptyFile =
        filemanager::creationDestination(creationRoot, "notes", false, creationError);
    TEST_CHECK(emptyFile && *emptyFile == creationRoot / "notes" && !creationError);
    std::ofstream(*emptyFile).put('x');
    const auto collision =
        filemanager::creationDestination(creationRoot, "notes", false, creationError);
    TEST_CHECK(collision && *collision == creationRoot / "notes 2" && !creationError);
    const auto textFile =
        filemanager::creationDestination(creationRoot, "readme.TXT", true, creationError);
    TEST_CHECK(textFile && *textFile == creationRoot / "readme.TXT" && !creationError);
    const auto textFileWithExtension =
        filemanager::creationDestination(creationRoot, "readme", true, creationError);
    TEST_CHECK(
        textFileWithExtension
        && *textFileWithExtension == creationRoot / "readme.txt"
        && !creationError
    );
    TEST_CHECK(
        !filemanager::creationDestination(creationRoot, "../escape", false, creationError)
        && creationError
    );

    const auto targetDirectory = creationRoot / "folder";
    const auto directoryLink = creationRoot / "folder-link";
    const auto fileLink = creationRoot / "notes-link";
    const auto chainedLink = creationRoot / "chained";
    const auto brokenLink = creationRoot / "missing-link";
    const auto loopingLink = creationRoot / "loop";
    std::filesystem::create_directory(targetDirectory);
    std::filesystem::create_directory_symlink("folder", directoryLink);
    std::filesystem::create_symlink("notes", fileLink);
    std::filesystem::create_symlink("notes-link", chainedLink);
    std::filesystem::create_symlink("missing", brokenLink);
    std::filesystem::create_symlink("loop", loopingLink);
    const auto resolvedFile = filemanager::resolveLinkTarget(chainedLink);
    TEST_CHECK(resolvedFile && resolvedFile->path == *emptyFile && !resolvedFile->directory);
    const auto resolvedDirectory = filemanager::resolveLinkTarget(directoryLink);
    TEST_CHECK(
        resolvedDirectory
        && resolvedDirectory->path == targetDirectory
        && resolvedDirectory->directory
    );
    TEST_CHECK(!filemanager::resolveLinkTarget(brokenLink));
    TEST_CHECK(!filemanager::resolveLinkTarget(loopingLink));
    TEST_CHECK(!filemanager::resolveLinkTarget(*emptyFile));

    const auto verifyMenuGroups = [](std::vector<ContextMenuControlEntry> entries,
                                     filemanager::FileMenuContext context,
                                     const std::vector<int>& expectedIds) {
      filemanager::groupFileMenuEntries(entries, context);
      std::vector<int> actualIds;
      bool previousSeparator = true;
      for (const auto& entry : entries) {
        TEST_CHECK(!entry.header);
        if (entry.separator) {
          TEST_CHECK(!previousSeparator);
          previousSeparator = true;
        } else {
          actualIds.push_back(entry.id);
          previousSeparator = false;
        }
      }
      TEST_CHECK(!previousSeparator);
      TEST_CHECK(actualIds == expectedIds);
    };
    verifyMenuGroups(
        {{.id = 22},
         {.separator = true},
         {.separator = true},
         {.id = 100},
         {.id = 6},
         {.id = 20},
         {.id = 3},
         {.id = 110},
         {.id = 10},
         {.id = 80},
         {.id = filemanager::kQuickLookMenuId},
         {.id = filemanager::kGoToLinkTargetMenuId},
         {.id = 4},
         {.id = 1},
         {.id = 5},
         {.id = 2},
         {.id = 59},
         {.id = 60},
         {.id = 31},
         {.id = 39000}},
        filemanager::FileMenuContext::File,
        {10,
         80,
         filemanager::kQuickLookMenuId,
         filemanager::kGoToLinkTargetMenuId,
         60,
         2,
         1,
         3,
         59,
         110,
         4,
         5,
         6,
         20,
         31,
         100,
         39000,
         22}
    );
    verifyMenuGroups(
        {{.id = 22}, {.id = 39000}, {.id = filemanager::kQuickLookMenuId}, {.id = 119}, {.id = 10}},
        filemanager::FileMenuContext::Folder,
        {10, filemanager::kQuickLookMenuId, 119, 39000, 22}
    );
    verifyMenuGroups(
        {{.id = 22}, {.id = 30152}, {.id = 100}, {.id = 30104}, {.id = 30105}},
        filemanager::FileMenuContext::File,
        {100, 30152, 30104, 30105, 22}
    );
    verifyMenuGroups(
        {{.id = 21}, {.id = 100}, {.id = 50}, {.id = 110}, {.id = 14}, {.id = 3}},
        filemanager::FileMenuContext::Empty,
        {3, 110, 14, 50, 100, 21}
    );
    verifyMenuGroups(
        {{.id = 39},
         {.id = 38},
         {.id = 34},
         {.id = 30},
         {.id = 37},
         {.id = 33},
         {.id = 32},
         {.id = 40},
         {.id = 31},
         {.id = 35},
         {.id = 36}},
        filemanager::FileMenuContext::Places,
        {30, 40, 33, 34, 35, 31, 32, 36, 37, 38, 39}
    );
    std::vector<ContextMenuControlEntry> optionalEntries{{.id = 21}};
    filemanager::groupFileMenuEntries(optionalEntries, filemanager::FileMenuContext::Empty);
    TEST_CHECK(
        optionalEntries.size() == 1 && optionalEntries.front().id == 21
    ); // Empty optional groups leave no rules.
    std::vector<ContextMenuControlEntry> disabledEntries{{.id = 4, .enabled = false}, {.id = 10}};
    filemanager::groupFileMenuEntries(disabledEntries, filemanager::FileMenuContext::File);
    TEST_CHECK(
        disabledEntries.size() == 3
        && disabledEntries.front().id == 10
        && !disabledEntries.back().enabled
    );

    TEST_CHECK(filemanager::locationEditCancelIsCurrent(true, 3, 3));
    TEST_CHECK(!filemanager::locationEditCancelIsCurrent(false, 3, 3));
    TEST_CHECK(!filemanager::locationEditCancelIsCurrent(true, 4, 3));
    TEST_CHECK(filemanager::pointerOutsideRect(9, 20, 10, 10, 40, 20));
    TEST_CHECK(!filemanager::pointerOutsideRect(10, 10, 10, 10, 40, 20));
    TEST_CHECK(!filemanager::pointerOutsideRect(49, 29, 10, 10, 40, 20));

    const auto verifySortMenu =
        [](const ContextMenuControlEntry& menu, bool search, int selectedField) {
          using namespace filemanager;
          using namespace menu_id;
          TEST_CHECK(menu.id == kSortBySubmenu && menu.label == "Sort By" && menu.hasSubmenu);
          const auto& entries = menu.submenuEntries;
          const auto metadataId = [](ViewColumn column) {
            return kFirstMetadataSort + static_cast<int>(column);
          };

          std::vector expected{kSortName};
          if (search)
            expected.push_back(kSortLocation);
          expected.insert(expected.end(), {kSortSize, kSortType, kSortModified});
          if (!search)
            expected.insert(expected.end(), {kSortCreated, kSortAccessed});
          expected.push_back(metadataId(ViewColumn::MimeType));
          for (std::size_t index = 0; index < kMetadataColumnGroups.size(); ++index)
            expected.push_back(kFirstMetadataSortGroup + static_cast<int>(index));
          expected.insert(
              expected.end(),
              {kSortAscending, kSortDescending, kFoldersFirst, kHiddenLast}
          );
          TEST_CHECK(std::ranges::equal(entries, expected, {}, &ContextMenuControlEntry::id));

          const auto checkField = [selectedField](const ContextMenuControlEntry& entry) {
            TEST_CHECK(entry.radio && !entry.checkmark && !entry.hasSubmenu);
            TEST_CHECK(entry.toggleState == (entry.id == selectedField ? 1 : 0));
          };
          const std::size_t mimeIndex = search ? 5 : 6;
          for (std::size_t index = 0; index <= mimeIndex; ++index)
            checkField(entries[index]);
          TEST_CHECK(entries[mimeIndex].label == "MIME Type");
          for (std::size_t index = 0; index < kMetadataColumnGroups.size(); ++index) {
            const auto& group = kMetadataColumnGroups[index];
            const auto& submenu = entries[mimeIndex + 1 + index];
            TEST_CHECK(
                submenu.label == group.label
                && submenu.hasSubmenu
                && !submenu.radio
                && !submenu.checkmark
            );
            const auto first = viewColumnIndex(group.first);
            TEST_CHECK(submenu.submenuEntries.size() == viewColumnIndex(group.last) - first + 1);
            for (std::size_t member = 0; member < submenu.submenuEntries.size(); ++member) {
              const auto column = kViewColumns[first + member];
              const auto& field = submenu.submenuEntries[member];
              TEST_CHECK(
                  field.id == metadataId(column) && field.label == kViewColumnLabels[first + member]
              );
              checkField(field);
            }
          }
          const auto order = entries.size() - 4;
          TEST_CHECK(entries[order].radio && entries[order].toggleState == 0);
          TEST_CHECK(entries[order + 1].radio && entries[order + 1].toggleState == 1);
          TEST_CHECK(entries[order + 2].checkmark && entries[order + 2].toggleState == 0);
          TEST_CHECK(entries[order + 3].checkmark && entries[order + 3].toggleState == 1);
        };
    const auto verifyContextSortEntry = [&](std::vector<ContextMenuControlEntry> entries,
                                            filemanager::FileMenuContext context) {
      using namespace filemanager::menu_id;
      filemanager::appendFileMenuEntries(
          entries,
          context,
          true,
          false,
          FileDialogSortField::Name,
          FileDialogSortOrder::Descending,
          false,
          true
      );
      TEST_CHECK(std::ranges::count(entries, kSortBySubmenu, &ContextMenuControlEntry::id) == 1);
      const bool hasViewActions = context == filemanager::FileMenuContext::Empty;
      TEST_CHECK(
          std::ranges::contains(entries, kToggleViewMode, &ContextMenuControlEntry::id)
          == hasViewActions
      );
      TEST_CHECK(
          std::ranges::contains(entries, kShowHidden, &ContextMenuControlEntry::id)
          == hasViewActions
      );
      verifySortMenu(entries.back(), false, kSortName);
    };
    verifyContextSortEntry({{.id = 10, .label = "Open"}}, filemanager::FileMenuContext::File);
    verifyContextSortEntry(
        {{.id = 10, .label = "Open folder"}},
        filemanager::FileMenuContext::Folder
    );
    verifyContextSortEntry({}, filemanager::FileMenuContext::Empty);
    verifyContextSortEntry({}, filemanager::FileMenuContext::Trash);
    const auto sortMenuEntry = filemanager::fileSortByMenuEntry(
        FileDialogSortField::Name,
        FileDialogSortOrder::Ascending,
        false,
        false
    );
    TEST_CHECK(sortMenuEntry.actionGlyph == "arrows-sort");
    constexpr auto title = filemanager::ViewColumn::Title;
    verifySortMenu(
        filemanager::fileSortByMenuEntry(
            filemanager::viewSortField(title),
            FileDialogSortOrder::Descending,
            false,
            true,
            true
        ),
        true,
        filemanager::menu_id::kFirstMetadataSort + static_cast<int>(title)
    );
    std::vector<ContextMenuControlEntry> toolbarEntries;
    filemanager::appendFileMenuEntries(
        toolbarEntries,
        filemanager::FileMenuContext::Toolbar,
        true,
        false,
        FileDialogSortField::Name,
        FileDialogSortOrder::Descending,
        false,
        true
    );
    TEST_CHECK(toolbarEntries.size() == 3);
    TEST_CHECK(
        toolbarEntries[0].id == 14 && toolbarEntries[1].id == 50 && toolbarEntries[2].id == 100
    );

    TEST_CHECK(filemanager::isHiddenFileName(".config"));
    TEST_CHECK(!filemanager::isHiddenFileName("config"));
    TEST_CHECK(!filemanager::isHiddenFileName(""));
    TEST_CHECK(filemanager::fileEntryIconNameAlpha(true, false, false, false) == 0.78F);
    TEST_CHECK(filemanager::fileEntryIconNameAlpha(true, true, false, false) == 1.0F);
    TEST_CHECK(filemanager::fileEntryIconNameAlpha(true, false, true, false) == 1.0F);
    TEST_CHECK(filemanager::fileEntryIconNameAlpha(false, false, false, true) == 0.55F);
    for (const auto* name : {"", ".", "..", "a/b"})
      TEST_CHECK(!filemanager::validFileName(name));
    TEST_CHECK(filemanager::invalidFileNameReason("") == "A filename cannot be empty.");
    TEST_CHECK(filemanager::invalidFileNameReason(".") == "A filename cannot be . or ..");
    TEST_CHECK(
        filemanager::invalidFileNameReason("a/b") == "File and folder names cannot contain /."
    );
    TEST_CHECK(!filemanager::validFileName(std::string("a\0b", 3)));
    TEST_CHECK(
        filemanager::invalidFileNameReason(std::string("a\0b", 3))
        == "A filename cannot contain a NUL character."
    );
    TEST_CHECK(filemanager::validFileName("gamecontrollerdb.txt-backup"));

    nythera::test::ScopedTempDir dropTempDir("nythera-drop-test");
    const auto& root = dropTempDir.path();
    std::filesystem::create_directories(root / "source/child");
    std::filesystem::create_directories(root / "destination");
    std::filesystem::create_directory_symlink(root / "source/child", root / "alias");
    std::ofstream(root / "file") << "fixture";
    const std::vector<std::string> sources{(root / "source").string(), (root / "file").string()};
    TEST_CHECK(filemanager::checkedDropTarget(sources, root / "destination"));
    TEST_CHECK(!filemanager::checkedDropTarget(sources, root));
    TEST_CHECK(!filemanager::checkedDropTarget(sources, root / "source"));
    TEST_CHECK(!filemanager::checkedDropTarget(sources, root / "source/child"));
    TEST_CHECK(!filemanager::checkedDropTarget(sources, root / "alias"));
    TEST_CHECK(!filemanager::checkedDropTarget(sources, root / "missing"));
    TEST_CHECK(!filemanager::checkedDropTarget(sources, root / "file"));
    TEST_CHECK(!filemanager::checkedDropTarget({}, root / "destination"));
    TEST_CHECK(!filemanager::copyDropByDefault(sources, root / "destination"));
    std::filesystem::create_symlink(root / "file", root / "file-link");
    std::filesystem::create_symlink(root / "missing", root / "broken-link");
    std::filesystem::create_directory_symlink(root / "destination", root / "outside-link");
    for (const auto* name : {"alias", "file-link", "outside-link"}) {
      const auto artwork = queryFileArtwork(root / name, false);
      TEST_CHECK(artwork.symlink && !artwork.broken && !artwork.names.empty());
      TEST_CHECK(
          artwork.names.back() == (std::string(name) == "file-link" ? "text-x-generic" : "folder")
      );
    }
    TEST_CHECK(
        filemanager::checkedDropTarget({(root / "broken-link").string()}, root / "destination")
    );
    TEST_CHECK(
        filemanager::checkedDropTarget({(root / "file-link").string()}, root / "destination")
    );
    TEST_CHECK(!filemanager::checkedDropTarget({(root / "broken-link").string()}, root));
    const auto broken = queryFileArtwork(root / "broken-link", true);
    TEST_CHECK(broken.symlink && broken.broken && broken.names.back() != "folder");
    TEST_CHECK(!queryFileArtwork(root / "file", false).symlink);
    const auto normalFolder = queryFileArtwork(root / "source/child", true);
    TEST_CHECK(queryFileArtwork(root / "alias", false).names == normalFolder.names);

    for (const auto* path :
         {"/",
          "/home/test",
          "/home/test/nested/",
          "trash:",
          "trash:/",
          "trash:///",
          "trash:///folder/"}) {
      const auto crumbs = filemanager::fileBreadcrumbs(path);
      TEST_CHECK(!crumbs.empty());
      for (const auto& crumb : crumbs)
        TEST_CHECK(!crumb.label.empty() && !crumb.path.empty());
      const bool trash = std::string(path).starts_with("trash:");
      TEST_CHECK(crumbs.front().label == (trash ? "Wastebin" : "/"));
      if (trash && !std::string(path).contains("folder"))
        TEST_CHECK(crumbs.size() == 1);
    }
    const auto nested = filemanager::fileBreadcrumbs("trash:///folder/child/");
    TEST_CHECK(nested.size() == 3 && nested.back().path == "trash:/folder/child");
    TEST_CHECK(filemanager::fileBreadcrumbs(nested[1].path).size() == 2);

    const auto smbRoot =
        std::filesystem::path(g_get_user_runtime_dir()) / "gvfs" / "smb-share:mount";
    const auto smbPath = smbRoot / "Folder with spaces" / "Child";
    TEST_CHECK(filemanager::smbGvfsMountRoot(smbPath) == smbRoot);
    TEST_CHECK(filemanager::smbGvfsMountRoot("/mnt/smb-share:local").empty());
    TEST_CHECK(filemanager::fileLocationText("/mnt/smb-share:local") == "/mnt/smb-share:local");
    const auto smb =
        filemanager::smbBreadcrumbs(smbPath, smbRoot, "smb://kangy@kangylabs.local/Broly%20Share/");
    TEST_CHECK(smb.size() == 4 && smb[0].label == "kangylabs");
    TEST_CHECK(smb[0].path.native() == "smb://kangy@kangylabs.local/");
    TEST_CHECK(smb[1].label == "Broly Share" && smb[1].path == smbRoot);
    TEST_CHECK(smb[2].label == "Folder with spaces" && smb[2].path == smbPath.parent_path());
    TEST_CHECK(smb[3].label == "Child" && smb[3].path == smbPath);
    const auto numericSmb =
        filemanager::smbBreadcrumbs(smbRoot, smbRoot, "smb://192.168.50.45/media/");
    TEST_CHECK(numericSmb.size() == 2 && numericSmb[0].path.native() == "smb://192.168.50.45/");
    const auto ipv6Smb = filemanager::smbBreadcrumbs(
        smbRoot,
        smbRoot,
        "smb://user:fixture-password@[fd9a::20]:4445/share/"
    );
    TEST_CHECK(ipv6Smb.size() == 2 && ipv6Smb[0].path.native() == "smb://user@[fd9a::20]:4445/");

    std::filesystem::create_directory(root / "labels");
    std::filesystem::create_symlink(root / "file", root / "labels/Test\\x20Volume");
    TEST_CHECK(filemanager::filesystemLabel(root / "file", root / "labels") == "Test Volume");
    TEST_CHECK(filemanager::filesystemLabel(root / "missing", root / "labels").empty());
    // F-09: External tool .desktop Exec parsing, terminal flag ordering, quoting, and error
    // handling.
    {
      nythera::test::ScopedTempDir extTempDir("nythera-exttools");
      const auto& extRoot = extTempDir.path();

      // Terminal with "--" separator and stray "%u" + directory containing spaces and '%'.
      const auto termDesktop = extRoot / "custom-term.desktop";
      {
        std::ofstream out(termDesktop);
        out
            << "[Desktop Entry]\n"
            << "Type=Application\n"
            << "Name=CustomTerm\n"
            << "Categories=System;TerminalEmulator;\n"
            << "Exec=/usr/bin/true --title \"My Term\" %u -- /bin/sh\n"
            << "X-TerminalArgDir=--working-directory\n";
      }
      auto termApp = filemanager::external_tools::takeApp(
          g_desktop_app_info_new_from_filename(termDesktop.c_str())
      );
      TEST_CHECK(termApp != nullptr);
      GError* err = nullptr;
      const std::string spacedDir = "/tmp/dir with spaces 100% ok";
      auto prepared = filemanager::external_tools::launchEntry(
          {termApp, {}},
          filemanager::external_tools::Tool::Terminal,
          spacedDir,
          &err
      );
      TEST_CHECK(prepared != nullptr && err == nullptr);
      const char* cmd = g_app_info_get_commandline(G_APP_INFO(prepared.get()));
      TEST_CHECK(cmd != nullptr);
      const std::string cmdStr(cmd);
      const auto dirFlagPos = cmdStr.find("--working-directory");
      const auto sepPos = cmdStr.find("'--'");
      TEST_CHECK(dirFlagPos != std::string::npos);
      TEST_CHECK(sepPos != std::string::npos && dirFlagPos < sepPos);
      TEST_CHECK(cmdStr.contains("100%%"));
      TEST_CHECK(!cmdStr.contains("%u"));

      // Malformed Exec in a Desktop Action with unclosed quote must fail cleanly with GError.
      const auto badDesktop = extRoot / "bad-exec.desktop";
      {
        std::ofstream out(badDesktop);
        out
            << "[Desktop Entry]\n"
            << "Type=Application\n"
            << "Name=BadTerm\n"
            << "Categories=System;TerminalEmulator;\n"
            << "Actions=Broken;\n"
            << "Exec=/usr/bin/true\n\n"
            << "[Desktop Action Broken]\n"
            << "Name=Broken\n"
            << "Exec=/usr/bin/true \"unclosed quote\n";
      }
      auto badApp = filemanager::external_tools::takeApp(
          g_desktop_app_info_new_from_filename(badDesktop.c_str())
      );
      TEST_CHECK(badApp != nullptr);
      GError* badErr = nullptr;
      auto badPrepared = filemanager::external_tools::launchEntry(
          {badApp, "Broken"},
          filemanager::external_tools::Tool::Terminal,
          "/tmp",
          &badErr
      );
      TEST_CHECK(badPrepared == nullptr && badErr != nullptr);
      g_clear_error(&badErr);

      // In-memory GDesktopAppInfo (null filename) must fail cleanly without crashing.
      GKeyFile* memKf = g_key_file_new();
      g_key_file_set_string(memKf, "Desktop Entry", "Type", "Application");
      g_key_file_set_string(memKf, "Desktop Entry", "Name", "MemTerm");
      g_key_file_set_string(memKf, "Desktop Entry", "Exec", "/usr/bin/true");
      auto memApp =
          filemanager::external_tools::takeApp(g_desktop_app_info_new_from_keyfile(memKf));
      g_key_file_unref(memKf);
      TEST_CHECK(memApp != nullptr);
      GError* memErr = nullptr;
      auto memPrepared = filemanager::external_tools::launchEntry(
          {memApp, {}},
          filemanager::external_tools::Tool::Terminal,
          "/tmp",
          &memErr
      );
      TEST_CHECK(memPrepared == nullptr && memErr != nullptr);
      g_clear_error(&memErr);

      // Compare tool without field code appends %F cleanly.
      const auto cmpDesktop = extRoot / "meld.desktop";
      {
        std::ofstream out(cmpDesktop);
        out
            << "[Desktop Entry]\n"
            << "Type=Application\n"
            << "Name=Meld\n"
            << "Exec=/usr/bin/true --diff\n";
      }
      auto cmpApp = filemanager::external_tools::takeApp(
          g_desktop_app_info_new_from_filename(cmpDesktop.c_str())
      );
      TEST_CHECK(cmpApp != nullptr);
      GError* cmpErr = nullptr;
      auto cmpPrepared = filemanager::external_tools::launchEntry(
          {cmpApp, {}},
          filemanager::external_tools::Tool::Compare,
          "/tmp",
          &cmpErr
      );
      TEST_CHECK(cmpPrepared != nullptr && cmpErr == nullptr);
      const std::string cmpCmd(g_app_info_get_commandline(G_APP_INFO(cmpPrepared.get())));
      TEST_CHECK(cmpCmd.ends_with(" %F"));
    }
  });
}

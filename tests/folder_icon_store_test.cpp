#include "filemanager/directory/folder_icon_store.h"
#include "test_isolation.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace {
  namespace fs = std::filesystem;

  void write(const fs::path& path, std::string_view contents) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    stream.close();
    TEST_CHECK(stream.good());
  }
} // namespace

int main() {
  return nythera::test::runTest([] {
    using namespace filemanager::folder_icons;
    nythera::test::ScopedTestEnv env({.prefix = "nythera-folder-icons"});
    const auto& root = env.work();
    const auto db = root / "folder-icons.sqlite3";
    const auto folder = root / "folder";
    fs::create_directory(folder);
    FolderIconStore store(db);

    TEST_CHECK(store.resolve(folder).empty());
    TEST_CHECK(store.set(folder, {"folder-blue", true}, StoragePreference::Local));
    TEST_CHECK((store.resolve(folder) == std::vector<IconAssociation>{{"folder-blue", true}}));

    // A sidecar without KDE's optional Type field is valid and wins over Local.
    write(
        folder / ".directory",
        "[Desktop Entry]\nName=Keep me\nName[fr]=Garder\nIcon=folder-green\nX-Keep=yes\n"
    );
    store.invalidate(folder);
    TEST_CHECK((store.resolve(folder).front() == IconAssociation{"folder-green", true}));
    TEST_CHECK(store.set(folder, {"folder-red", true}, StoragePreference::Local));
    std::ifstream metadata(folder / ".directory");
    const std::string metadataText((std::istreambuf_iterator<char>(metadata)), {});
    TEST_CHECK(metadataText.contains("Name=Keep me"));
    TEST_CHECK(metadataText.contains("Name[fr]=Garder"));
    TEST_CHECK(metadataText.contains("X-Keep=yes"));
    TEST_CHECK((store.resolve(folder).front() == IconAssociation{"folder-red", true}));

    // Directory preference writes the sidecar and leaves no intentional Local row.
    TEST_CHECK(store.set(folder, {"folder-yellow", true}, StoragePreference::Directory));
    TEST_CHECK((store.resolve(folder).front() == IconAssociation{"folder-yellow", true}));
    fs::remove(folder / ".directory");
    store.invalidate(folder);
    TEST_CHECK((store.resolve(folder).front() == IconAssociation{"folder-red", true}));

    // EmptyIcon applies only to an empty folder and is cleared by Restore Default.
    write(folder / ".directory", "[Desktop Entry]\nIcon=folder-default\nEmptyIcon=folder-empty\n");
    store.invalidate(folder);
    TEST_CHECK((store.resolve(folder).front() == IconAssociation{"folder-empty", true}));
    write(folder / "content", "x");
    store.invalidate(folder);
    TEST_CHECK((store.resolve(folder).front() == IconAssociation{"folder-default", true}));
    TEST_CHECK(store.restoreDefault(folder));
    TEST_CHECK(store.resolve(folder).empty());
    std::ifstream restored(folder / ".directory");
    const std::string restoredText((std::istreambuf_iterator<char>(restored)), {});
    TEST_CHECK(!restoredText.contains("Icon="));
    TEST_CHECK(!restoredText.contains("EmptyIcon="));

    const auto imageFolder = root / "image-folder";
    fs::create_directory(imageFolder);
    write(imageFolder / ".directory", "[Desktop Entry]\nIcon=./images/missing.png\n");
    TEST_CHECK(
        (store.resolve(imageFolder).front()
         == IconAssociation{(imageFolder / "images/missing.png").string(), false})
    );
    TEST_CHECK(store.set(
        imageFolder,
        {(imageFolder / "images/missing.png").string(), false},
        StoragePreference::Directory
    ));
    std::ifstream relativeMetadata(imageFolder / ".directory");
    const std::string relativeText((std::istreambuf_iterator<char>(relativeMetadata)), {});
    TEST_CHECK(relativeText.contains("Icon=./images/missing.png"));
    TEST_CHECK(
        (store.resolve(imageFolder).front()
         == IconAssociation{(imageFolder / "images/missing.png").string(), false})
    );

    const auto emptyFolder = root / "empty-folder";
    fs::create_directory(emptyFolder);
    write(
        emptyFolder / ".directory",
        "[Desktop Entry]\nIcon=folder-full\nEmptyIcon=folder-empty\n"
    );
    write(emptyFolder / ".hidden", "hidden items are excluded by KDE empty-folder semantics");
    TEST_CHECK((store.resolve(emptyFolder).front() == IconAssociation{"folder-empty", true}));

    const auto blankFolder = root / "blank-folder";
    fs::create_directory(blankFolder);
    write(blankFolder / ".directory", "[Desktop Entry]\nIcon=\nX-Keep=yes\n");
    TEST_CHECK(store.set(blankFolder, {"folder-local", true}, StoragePreference::Local));
    std::ifstream blankMetadata(blankFolder / ".directory");
    const std::string blankText((std::istreambuf_iterator<char>(blankMetadata)), {});
    TEST_CHECK(blankText.contains("Icon=\n"));

    const auto target = root / "target";
    const auto link = root / "link";
    fs::create_directory(target);
    write(target / ".directory", "[Desktop Entry]\nIcon=folder-target\n");
    fs::create_directory_symlink(target, link);
    TEST_CHECK((store.resolve(link).front() == IconAssociation{"folder-target", true}));
    TEST_CHECK(store.set(target, {"folder-target-local", true}, StoragePreference::Local));
    auto inherited = store.resolve(link);
    TEST_CHECK(inherited.size() == 2);
    TEST_CHECK((inherited[0] == IconAssociation{"folder-target-local", true}));
    TEST_CHECK((inherited[1] == IconAssociation{"folder-target-local", true}));
    TEST_CHECK(store.set(link, {"folder-link", true}, StoragePreference::Directory));
    auto independent = store.resolve(link);
    TEST_CHECK(independent.size() == 3);
    TEST_CHECK((independent[0] == IconAssociation{"folder-link", true}));
    TEST_CHECK(store.restoreDefault(link));
    TEST_CHECK(store.resolve(link) == inherited);

    const auto moved = root / "moved";
    TEST_CHECK(store.set(target, {"folder-target-local", true}, StoragePreference::Local));
    fs::rename(target, moved);
    TEST_CHECK(store.remapMovedPath(target, moved));
    TEST_CHECK(store.resolve(moved).size() == 2);

    // Moving a referenced image updates associations owned by other folders.
    const auto imageOwner = root / "image-owner";
    fs::create_directory(imageOwner);
    const auto oldImage = root / "old-image.png";
    const auto newImage = root / "new-image.png";
    write(oldImage, "image");
    TEST_CHECK(store.set(imageOwner, {oldImage.string(), false}, StoragePreference::Local));
    fs::rename(oldImage, newImage);
    TEST_CHECK(store.remapMovedPath(oldImage, newImage));
    const auto movedImageAssociation = store.resolve(imageOwner).front();
    TEST_CHECK((movedImageAssociation == IconAssociation{newImage.string(), false}));

    // A rename event with no source association leaves an existing destination row intact.
    const auto emptySource = root / "empty-source";
    const auto retainedDestination = root / "retained-destination";
    fs::create_directory(emptySource);
    fs::create_directory(retainedDestination);
    TEST_CHECK(store.set(retainedDestination, {"folder-retained", true}, StoragePreference::Local));
    TEST_CHECK(store.remapMovedPath(emptySource, retainedDestination));
    TEST_CHECK(
        (store.resolve(retainedDestination).front() == IconAssociation{"folder-retained", true})
    );
  });
}

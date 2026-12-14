#include "filemanager/picker/chooser_policy.h"
#include "test_isolation.h"

#include <array>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace filemanager::picker;

int main() {
  return nythera::test::runTest([] {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-picker-policy"});
    const auto folder = env.root() / "destination";
    fs::create_directory(folder);
    std::ofstream(folder / "photo.jpg").put('x');
    std::ofstream(folder / "photo(1).jpg").put('y');

    const std::array<std::string, 5>
        names{"photo.jpg", "photo.jpg", "photo(2).jpg", "photo.jpg", "clip.tar.gz"};
    const auto targets = prepareSave(folder, names);
    const std::vector<fs::path> expected{
        folder / "photo.jpg",
        folder / "photo(3).jpg",
        folder / "photo(2).jpg",
        folder / "photo(4).jpg",
        folder / "clip.tar.gz"
    };
    TEST_CHECK(targets.paths == expected);
    TEST_CHECK(targets.existing == std::vector{folder / "photo.jpg"});
    TEST_CHECK(!fs::exists(folder / "photo(3).jpg"));

    const auto rejects = [&](const std::string& name) {
      try {
        static_cast<void>(prepareSave(folder, std::span(&name, 1)));
      } catch (const std::runtime_error&) {
        return true;
      }
      return false;
    };
    fs::create_directory(folder / "sub");
    fs::create_symlink(folder / "missing", folder / "dangling");
    TEST_CHECK(
        rejects("../other")
        && rejects(std::string("a\0b", 3))
        && rejects("sub")
        && rejects("dangling")
    );
    TEST_CHECK(prepareOpen(folder, {}, true, false) == std::vector{folder});
    const std::array child{folder / "sub"};
    TEST_CHECK(prepareOpen(folder, child, true, false) == std::vector{folder / "sub"});
    TEST_CHECK(fileUri(folder / "a b#").ends_with("/a%20b%23"));
    const FileFilter filter(
        {{FilePattern::Kind::Glob, "*.txt"}, {FilePattern::Kind::MimeType, "image/*"}}
    );
    TEST_CHECK(filter.matches("a.txt", nullptr));
    TEST_CHECK(!filter.matches("a.TXT", "application/octet-stream"));
    TEST_CHECK(filter.matches("photo", "image/jpeg"));
    const FileFilter png({{FilePattern::Kind::Glob, "*.png"}});
    TEST_CHECK(completeChooserSaveName("screenshot", png) == "screenshot.png");
  });
}

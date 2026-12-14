#include "filemanager/checksum/checksum.h"
#include "test_isolation.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace {
  constexpr auto md5 = "900150983cd24fb0d6963f7d28e17f72";
  constexpr auto sha256 = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

  void write(const std::filesystem::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(bytes.data(), bytes.size());
    out.close();
    TEST_CHECK(out.good());
  }
} // namespace

int main() {
  return nythera::test::runTest([] {
    using namespace filemanager::checksum;
    nythera::test::ScopedTestEnv env({.prefix = "nythera-checksum"});
    const auto& dir = env.work();
    const auto file = dir / "file with spaces.txt";
    write(file, "abc");
    for (const auto& [algorithm, expected] :
         {std::pair{Algorithm::Sha256, sha256},
          std::pair{
              Algorithm::Sha512,
              "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
              "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"
          },
          std::pair{
              Algorithm::Sha384,
              "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded163"
              "1a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7"
          },
          std::pair{Algorithm::Sha1, "a9993e364706816aba3e25717850c26c9cd0d89d"},
          std::pair{
              Algorithm::Blake3,
              "6437b3ac38465133ffb63b75273a8db548c558465d79db03fd359c6cd5bd9d85"
          },
          std::pair{Algorithm::Xxh3_128, "06b05ab6733a618578af5f94892f3950"},
          std::pair{Algorithm::Md5, md5}}) {
      nythera::util::checksum::Hasher incremental(algorithm);
      incremental.update("a");
      incremental.update("bc");
      TEST_CHECK(incremental.finish() == expected);
      Result result;
      GError* error = nullptr;
      TEST_CHECK(calculate(file, algorithm, nullptr, result, &error));
      TEST_CHECK(error == nullptr && result.hash == expected && result.bytes == 3);
      TEST_CHECK(compare(result.hash, expected) == Comparison::Match);
      TEST_CHECK(
          compare(result.hash, std::string(result.hash.size(), '0')) == Comparison::Mismatch
      );
    }
    TEST_CHECK(compare(md5, " 900150983CD24FB0D6963F7D28E17F72\r\n") == Comparison::Match);
    TEST_CHECK(!fromHash(std::string(32, 'a')));
    TEST_CHECK(!fromHash(std::string(64, 'a')));
    TEST_CHECK(fromHash(std::string(40, 'a')) == Algorithm::Sha1);
    TEST_CHECK(fromHash(std::string(96, 'a')) == Algorithm::Sha384);
    TEST_CHECK(fromHash(std::string(128, 'a')) == Algorithm::Sha512);
    TEST_CHECK(!fromHash("abc"));
    TEST_CHECK(fromManifestName("FILE.SHA256") == Algorithm::Sha256);
    TEST_CHECK(fromManifestName("FILE.sha512") == Algorithm::Sha512);
    TEST_CHECK(fromManifestName("FILE.md5") == Algorithm::Md5);
    TEST_CHECK(fromManifestName("FILE.sha384") == Algorithm::Sha384);
    TEST_CHECK(fromManifestName("FILE.SHA1") == Algorithm::Sha1);
    TEST_CHECK(fromManifestName("FILE.blake3") == Algorithm::Blake3);
    TEST_CHECK(fromManifestName("FILE.XXH128") == Algorithm::Xxh3_128);
    TEST_CHECK(!fromManifestName("SUMS"));
    TEST_CHECK(!automaticAlgorithm(Algorithm::Md5) && !automaticAlgorithm(Algorithm::Sha1));
    TEST_CHECK(validHash(md5, Algorithm::Md5));
    TEST_CHECK(!validHash(std::string(32, 'z'), Algorithm::Md5));
    TEST_CHECK(!validHash(md5, Algorithm::Sha256));

    const auto manifest = dir / "test.md5";
    std::string expected;
    GError* error = nullptr;
    const auto load = [&](const std::filesystem::path& target) {
      return loadExpected(manifest, target, Algorithm::Md5, nullptr, expected, &error);
    };
    const auto expectError = [&](GIOErrorEnum code) {
      TEST_CHECK(g_error_matches(error, G_IO_ERROR, static_cast<int>(code)));
      g_clear_error(&error);
    };
    write(manifest, "# comment\r\n\r\n" + std::string(md5) + " *file with spaces.txt\r\n");
    TEST_CHECK(load(file) && expected == md5);
    write(manifest, std::string(md5) + "\n");
    TEST_CHECK(load(file) && expected == md5);
    const auto special = dir / " *quotes'\\slash\nline\r.txt";
    write(manifest, "\\" + std::string(md5) + "   *quotes'\\\\slash\\nline\\r.txt\n");
    TEST_CHECK(load(special) && expected == md5);
    write(manifest, std::string(md5) + "  sub/file with spaces.txt\n");
    TEST_CHECK(load(dir / "sub" / file.filename()) && expected == md5);
    TEST_CHECK(!load(file));
    expectError(G_IO_ERROR_INVALID_DATA);

    const auto named = std::string(md5) + "  file with spaces.txt\n";
    for (const auto& malformed :
         {std::string("bad file with spaces.txt"),
          "\\" + std::string(md5) + "  invalid\\x",
          std::string(md5) + "  ../file with spaces.txt",
          std::string(md5) + "  /file with spaces.txt",
          named + std::string(32, '0') + "  file with spaces.txt\n",
          std::string(md5) + "\n" + named,
          std::string(4 * 1024 * 1024 + 1, 'a')}) {
      write(manifest, malformed);
      TEST_CHECK(!load(file));
      expectError(G_IO_ERROR_INVALID_DATA);
    }

    const auto read = [](const auto& path) {
      std::ifstream in(path, std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const auto manifests = dir / "manifests";
    TEST_CHECK(std::filesystem::create_directory(manifests));
    const auto newManifest = manifests / "checksums.md5";
    TEST_CHECK(saveManifest(
        newManifest,
        special,
        Algorithm::Md5,
        md5,
        ManifestWrite::Create,
        nullptr,
        &error
    ));
    TEST_CHECK(
        loadExpected(newManifest, special, Algorithm::Md5, nullptr, expected, &error)
        && expected == md5
    );
    const auto original = read(newManifest);
    TEST_CHECK(!saveManifest(
        newManifest,
        file,
        Algorithm::Md5,
        md5,
        ManifestWrite::Create,
        nullptr,
        &error
    ));
    expectError(G_IO_ERROR_EXISTS);
    TEST_CHECK(read(newManifest) == original);

    const auto sums = manifests / "MD5SUMS";
    const std::string otherEntries =
        "# Keep this comment\r\n" + std::string(md5) + " *file with spaces.txt\r\n";
    const auto relativeEntry = std::string(md5) + "  ../file with spaces.txt";
    const auto duplicate = std::string(md5) + "  .././file with spaces.txt";
    write(sums, otherEntries + relativeEntry + "\r\n" + duplicate + "\r\n");
    const std::string changed(32, '0');
    TEST_CHECK(
        saveManifest(sums, file, Algorithm::Md5, changed, ManifestWrite::Update, nullptr, &error)
    );
    TEST_CHECK(read(sums) == otherEntries + changed + "  ../file with spaces.txt\r\n");
    TEST_CHECK(
        loadExpected(sums, file, Algorithm::Md5, nullptr, expected, &error) && expected == changed
    );

    const auto incompatible = manifests / "SHA256SUMS";
    const std::string foreign = std::string(sha256) + "  file with spaces.txt\n";
    write(incompatible, foreign);
    TEST_CHECK(!saveManifest(
        incompatible,
        file,
        Algorithm::Blake3,
        sha256,
        ManifestWrite::Update,
        nullptr,
        &error
    ));
    expectError(G_IO_ERROR_INVALID_DATA);
    TEST_CHECK(read(incompatible) == foreign);

    const std::string malformed = otherEntries + "unexpected trailing line\n";
    write(sums, malformed);
    TEST_CHECK(
        !saveManifest(sums, file, Algorithm::Md5, md5, ManifestWrite::Update, nullptr, &error)
    );
    expectError(G_IO_ERROR_INVALID_DATA);
    TEST_CHECK(read(sums) == malformed);

    TEST_CHECK(
        !saveManifest(file, file, Algorithm::Md5, md5, ManifestWrite::Sidecar, nullptr, &error)
    );
    expectError(G_IO_ERROR_INVALID_DATA);
    TEST_CHECK(read(file) == "abc");

    const auto link = dir / "link";
    const auto fifo = dir / "fifo";
    std::filesystem::create_symlink(file, link);
    TEST_CHECK(mkfifo(fifo.c_str(), 0600) == 0);
    TEST_CHECK(eligibleSelection(file, 1, true));
    TEST_CHECK(!eligibleSelection(file, 0, true));
    TEST_CHECK(!eligibleSelection(file, 2, true));
    TEST_CHECK(!eligibleSelection(file, 1, false));
    TEST_CHECK(!eligibleSelection(file.filename(), 1, true));
    Result result;
    for (const auto& unsupported : {link, dir, fifo}) {
      TEST_CHECK(!eligibleSelection(unsupported, 1, true));
      TEST_CHECK(!calculate(unsupported, Algorithm::Sha256, nullptr, result, &error));
      expectError(G_IO_ERROR_NOT_REGULAR_FILE);
    }
    TEST_CHECK(!calculate(dir / "missing", Algorithm::Sha256, nullptr, result, &error));
    expectError(G_IO_ERROR_NOT_FOUND);
    TEST_CHECK(chmod(file.c_str(), 0000) == 0);
    if (geteuid() != 0) {
      TEST_CHECK(!calculate(file, Algorithm::Sha256, nullptr, result, &error));
      expectError(G_IO_ERROR_PERMISSION_DENIED);
    }
    TEST_CHECK(chmod(file.c_str(), 0600) == 0);
    // This regular procfs entry fails read(2) at offset zero with EIO.
    TEST_CHECK(!calculate("/proc/self/mem", Algorithm::Sha256, nullptr, result, &error));
    expectError(G_IO_ERROR_FAILED);

    GCancellable* cancel = g_cancellable_new();
    TEST_CHECK(
        !calculate(file, Algorithm::Sha256, cancel, result, &error, [&](auto done, auto total) {
          TEST_CHECK(total == 3);
          if (done > 0)
            g_cancellable_cancel(cancel);
        })
    );
    expectError(G_IO_ERROR_CANCELLED);
    TEST_CHECK(!calculate(file, Algorithm::Sha256, cancel, result, &error));
    expectError(G_IO_ERROR_CANCELLED);
    TEST_CHECK(!loadExpected(manifest, file, Algorithm::Md5, cancel, expected, &error));
    expectError(G_IO_ERROR_CANCELLED);
    g_object_unref(cancel);

    for (const bool replace : {false, true}) {
      write(file, "abc");
      TEST_CHECK(!calculate(file, Algorithm::Sha256, nullptr, result, &error, [&](auto done, auto) {
        if (done == 0)
          return;
        if (replace) {
          std::filesystem::rename(file, dir / "original");
          write(file, "abc");
        } else {
          write(file, "def");
        }
      }));
      expectError(G_IO_ERROR_BUSY);
    }
  });
}

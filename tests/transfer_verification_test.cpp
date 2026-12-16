#include "filemanager/operations/file_operation_engine.h"
#include "test_isolation.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <limits>
#include <thread>

namespace {
  namespace fs = std::filesystem;
  namespace engine = filemanager::file_operation_engine;
  using filemanager::VerificationOutcome;
  using nythera::util::checksum::Algorithm;

  void write(const fs::path& path, std::string_view data) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(data.data(), static_cast<std::streamsize>(data.size()));
    stream.close();
    TEST_CHECK(stream.good());
  }

  std::string read(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    TEST_CHECK(stream.good());
    return {std::istreambuf_iterator<char>(stream), {}};
  }

  std::optional<fs::path> staging(const fs::path& destination) {
    for (const auto& entry : fs::directory_iterator(destination)) {
      if (entry.path().filename().string().starts_with(".nythera-partial-"))
        return entry.path() / ".nythera-partial-item";
    }
    return std::nullopt;
  }

  bool hasOutcome(const engine::Result& result, VerificationOutcome outcome) {
    return std::ranges::any_of(result.verification, [&](const auto& entry) {
      return entry.outcome == outcome;
    });
  }

  engine::Request copyRequest(const fs::path& source, const fs::path& destination) {
    return {
        .kind = engine::Kind::Copy,
        .sources = {source.string()},
        .destination = destination,
        .verificationAlgorithm = Algorithm::Blake3
    };
  }

  engine::Result run(engine::Request request, const engine::Callbacks& callbacks = {}) {
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    engine::FileTransferPauseState pause;
    return engine::executeLocalOperation(request, cancel, &pause, callbacks);
  }
} // namespace

int main() {
  return nythera::test::runTest([] {
    nythera::test::ScopedTestEnv env({.prefix = "nythera-transfer-verification"});
    const auto from = env.work() / "from";
    const auto to = env.work() / "to";
    fs::create_directory(from);
    fs::create_directory(to);
    const auto source = from / "file";
    const auto target = to / "file";
    write(source, "original");
    {
      g_autoptr(GFile) file = g_file_new_for_path(source.c_str());
      g_autoptr(GError) error = nullptr;
      engine::TransferMeasure measure{.bytes = std::numeric_limits<std::uint64_t>::max()};
      TEST_CHECK(!engine::measureTree(file, nullptr, measure, &error));
      TEST_CHECK(g_error_matches(error, G_IO_ERROR, G_IO_ERROR_FAILED));
      TEST_CHECK(measure.bytes == std::numeric_limits<std::uint64_t>::max());
    }
    fs::permissions(source, fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read);
    write(target, "prior destination");
    engine::Callbacks replace{
        .resolveConflict = [](const auto&, const auto&, bool, const auto&, auto*) {
          return engine::ConflictDecision{.action = engine::ConflictAction::Replace};
        }
    };
    auto mismatch = replace;
    bool corrupted = false;
    mismatch.transfer.verificationProgress = [&](bool active, auto bytes, auto) {
      if (active && bytes == 0 && !corrupted) {
        write(staging(to).value(), "modified");
        corrupted = true;
      }
    };
    const auto failed = run(copyRequest(source, to), mismatch);
    TEST_CHECK(
        !failed.ok && !failed.mutated && hasOutcome(failed, VerificationOutcome::ChecksumMismatch)
    );
    TEST_CHECK(failed.verification.front().expected != failed.verification.front().actual);
    TEST_CHECK(
        failed.failedTransfers.size() == 1 && failed.failedTransfers.front().destination == target
    );
    TEST_CHECK(read(target) == "prior destination" && read(source) == "original" && !staging(to));

    auto size = replace;
    auto sizeRequest = copyRequest(source, to);
    sizeRequest.verificationAlgorithm.reset();
    bool resized = false;
    size.transfer.boundary = [&](auto bytes) {
      if (bytes && !resized) {
        fs::resize_file(staging(to).value(), 1);
        resized = true;
      }
    };
    const auto wrongSize = run(sizeRequest, size);
    TEST_CHECK(!wrongSize.ok && hasOutcome(wrongSize, VerificationOutcome::SizeMismatch));
    TEST_CHECK(read(target) == "prior destination" && !staging(to));

    const auto copied = run(copyRequest(source, to), replace);
    if (!copied.ok)
      g_printerr("Copy failed: %s\n", copied.message.c_str());
    TEST_CHECK(
        copied.ok && read(target) == "original" && hasOutcome(copied, VerificationOutcome::Verified)
    );
    TEST_CHECK(copied.verification.front().expected == copied.verification.front().actual);

    TEST_CHECK(fs::status(source).permissions() == fs::status(target).permissions());

    const auto sparse = from / "sparse";
    write(sparse, "start");
    fs::resize_file(sparse, 8 * 1024 * 1024);
    const auto sparseResult = run(copyRequest(sparse, to));
    TEST_CHECK(sparseResult.ok && hasOutcome(sparseResult, VerificationOutcome::Verified));
    TEST_CHECK(fs::file_size(to / "sparse") == fs::file_size(sparse));

    const auto srcTree = from / "tree";
    const auto destTree = to / "tree";
    fs::create_directories(srcTree / "sub");
    write(srcTree / "aaa", "first");
    write(srcTree / "sub" / "bbb", "second");
    fs::create_symlink("aaa", srcTree / "link");
    auto changed = engine::Callbacks{};
    int paths = 0;
    fs::path previous;
    bool inVerification = false;
    changed.transfer.verificationProgress = [&](bool active, auto, auto) {
      if (active && !inVerification) {
        ++paths;
        if (paths == 1) {
          const auto staged = staging(to).value();
          previous = fs::exists(staged / "aaa") ? srcTree / "aaa" : srcTree / "sub" / "bbb";
        } else if (paths == 2) {
          write(previous, "edited");
        }
      }
      inVerification = active;
    };
    const auto sourceChanged = run(copyRequest(srcTree, to), changed);
    TEST_CHECK(!sourceChanged.ok && hasOutcome(sourceChanged, VerificationOutcome::SourceModified));
    TEST_CHECK(read(previous) == "edited" && !fs::exists(destTree) && !staging(to));
    const auto recursive = run(copyRequest(srcTree, to));
    TEST_CHECK(
        recursive.ok && recursive.verification.size() == 2 && fs::is_symlink(destTree / "link")
    );

    const auto nextSource = srcTree / "new";
    const auto separateSource = from / "independent";
    write(nextSource, "new");
    write(separateSource, "independent");
    auto merge = engine::Callbacks{
        .resolveConflict =
            [](const auto&, const auto&, bool, const engine::ConflictMetadata& meta, auto*) {
              return engine::ConflictDecision{
                  .action = meta.incoming.type == G_FILE_TYPE_DIRECTORY
                      ? engine::ConflictAction::Merge
                      : engine::ConflictAction::Skip
              };
            }
    };
    auto mergedRequest = copyRequest(srcTree, to);
    mergedRequest.sources.push_back(separateSource);
    bool damagedMerge = false;
    merge.transfer.verificationProgress = [&](bool active, auto bytes, auto total) {
      if (active && bytes == 0 && total == 3 && !damagedMerge) {
        write(staging(destTree).value(), "bad");
        damagedMerge = true;
      }
    };
    const auto merged = run(mergedRequest, merge);
    TEST_CHECK(!merged.ok && hasOutcome(merged, VerificationOutcome::ChecksumMismatch));
    TEST_CHECK(
        merged.failedTransfers.size() == 1 && merged.failedTransfers.front().source == nextSource
    );
    TEST_CHECK(fs::exists(to / "independent") && !fs::exists(destTree / "new"));
    auto retry = mergedRequest;
    retry.sources = {merged.failedTransfers.front().source};
    retry.retryTargets = {merged.failedTransfers.front().destination};
    const auto untouched = engine::revision(to / "independent");
    TEST_CHECK(run(retry, merge).ok && read(destTree / "new") == "new");
    TEST_CHECK(engine::revision(to / "independent") == untouched);

    const auto cancelTarget = to / "cancel";
    const auto cancelSource = from / "cancel";
    write(cancelSource, std::string(512 * 1024, 'a'));
    auto request = copyRequest(cancelSource, to);
    engine::FileTransferPauseState pause;
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    engine::Callbacks controls;
    std::atomic_bool acknowledged = false;
    controls.transfer.verificationProgress = [&](bool active, auto bytes, auto) {
      if (active && bytes == 0 && !pause.requested() && !acknowledged)
        pause.pause();
    };
    controls.transfer.acknowledgePause = [&](bool paused) {
      if (paused)
        acknowledged = true;
    };
    engine::Result resumed;
    std::jthread worker([&] {
      resumed = engine::executeLocalOperation(request, cancel, &pause, controls);
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!acknowledged && std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const bool stoppedBeforePublish = !fs::exists(cancelTarget);
    pause.resume();
    if (!acknowledged) {
      g_cancellable_cancel(cancel);
      pause.cancel();
    }
    worker.join();
    TEST_CHECK(acknowledged && stoppedBeforePublish && resumed.ok && fs::exists(cancelTarget));

    fs::remove(cancelTarget);
    controls.transfer.verificationProgress = [&](bool active, auto bytes, auto) {
      if (active && bytes == 0)
        g_cancellable_cancel(cancel);
    };
    const auto cancelled = engine::executeLocalOperation(request, cancel, &pause, controls);
    TEST_CHECK(cancelled.cancelled && hasOutcome(cancelled, VerificationOutcome::Cancelled));
    TEST_CHECK(!fs::exists(cancelTarget) && fs::exists(cancelSource) && !staging(to));

    auto sameDevice = copyRequest(cancelSource, to);
    sameDevice.kind = engine::Kind::Move;
    const auto renamed = run(sameDevice);
    TEST_CHECK(
        renamed.ok
        && renamed.verification.empty()
        && !fs::exists(cancelSource)
        && fs::exists(cancelTarget)
    );

    nythera::test::ScopedOwnedDir other(
        "/dev/shm",
        nythera::test::uniqueToken("nythera-verification"),
        false
    );
    TEST_CHECK(other.created());
    TEST_CHECK(engine::revision(other.path())->device != engine::revision(from)->device);
    auto crossDevice = copyRequest(srcTree, other.path());
    crossDevice.kind = engine::Kind::Move;
    bool damagedMove = false;
    engine::Callbacks corruptMove;
    corruptMove.transfer.verificationProgress = [&](bool active, auto bytes, auto) {
      if (active && bytes == 0 && !damagedMove) {
        const auto staged = staging(other.path()).value();
        const auto built = fs::exists(staged / "aaa") ? staged / "aaa"
            : fs::exists(staged / "new")              ? staged / "new"
                                                      : staged / "sub" / "bbb";
        const auto contents = read(built);
        write(built, std::string(contents.size(), 'x'));
        damagedMove = true;
      }
    };
    const auto refusedMove = run(crossDevice, corruptMove);
    TEST_CHECK(!refusedMove.ok && hasOutcome(refusedMove, VerificationOutcome::ChecksumMismatch));
    TEST_CHECK(
        fs::exists(srcTree / "aaa")
        && fs::exists(srcTree / "sub" / "bbb")
        && fs::exists(srcTree / "new")
    );
    TEST_CHECK(!fs::exists(other.path() / "tree") && !staging(other.path()));
    std::vector<std::string> seenItems;
    engine::Callbacks itemTracker;
    itemTracker.transfer.currentItem = [&](std::string item) {
      seenItems.push_back(std::move(item));
    };
    const auto move = run(crossDevice, itemTracker);
    TEST_CHECK(move.ok && move.verification.size() == 3 && !fs::exists(srcTree));
    TEST_CHECK(fs::is_symlink(other.path() / "tree" / "link"));
    TEST_CHECK(std::ranges::find(seenItems, "aaa") != seenItems.end());
    TEST_CHECK(std::ranges::find(seenItems, "bbb") != seenItems.end());
    TEST_CHECK(std::ranges::find(seenItems, "new") != seenItems.end());
  });
}

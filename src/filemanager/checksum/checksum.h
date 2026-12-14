#pragma once

#include "util/checksum_engine.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <gio/gio.h>
#include <optional>
#include <string>
#include <string_view>

namespace filemanager::checksum {
  using nythera::util::checksum::Algorithm;
  using nythera::util::checksum::calculate;
  using nythera::util::checksum::name;
  using nythera::util::checksum::Progress;
  using nythera::util::checksum::Result;
  constexpr Algorithm automaticAlgorithms[]{
      Algorithm::Sha256,
      Algorithm::Sha384,
      Algorithm::Sha512,
      Algorithm::Blake3,
      Algorithm::Xxh3_128
  };
  constexpr Algorithm manualAlgorithms[]{
      Algorithm::Sha256,
      Algorithm::Sha384,
      Algorithm::Sha512,
      Algorithm::Blake3,
      Algorithm::Xxh3_128,
      Algorithm::Md5,
      Algorithm::Sha1
  };
  [[nodiscard]] bool automaticAlgorithm(Algorithm algorithm);
  [[nodiscard]] const char* label(Algorithm algorithm);
  struct ManifestEntry {
    Algorithm algorithm;
    std::string hash;
    std::string filename;
  };

  enum class ManifestWrite { Sidecar, Create, Update };
  [[nodiscard]] std::string_view sidecarExtension(Algorithm algorithm);
  [[nodiscard]] bool saveManifest(
      const std::filesystem::path& manifest,
      const std::filesystem::path& target,
      Algorithm algorithm,
      std::string_view hash,
      ManifestWrite mode,
      GCancellable* cancel,
      GError** error
  );

  enum class Comparison { Match, Mismatch };

  [[nodiscard]] bool
  eligibleSelection(const std::filesystem::path& path, std::size_t count, bool localSelection);
  [[nodiscard]] std::string normalizeHash(std::string_view hash);
  // Call after validating expected against the selected algorithm.
  [[nodiscard]] Comparison compare(std::string_view calculated, std::string_view expected);
  [[nodiscard]] bool loadExpected(
      const std::filesystem::path& manifest,
      const std::filesystem::path& target,
      Algorithm algorithm,
      GCancellable* cancellable,
      std::string& expected,
      GError** error
  );
  [[nodiscard]] std::optional<Algorithm> fromHash(std::string_view hash) noexcept;
  [[nodiscard]] std::optional<Algorithm> fromManifestName(std::string_view filename) noexcept;
  [[nodiscard]] bool validHash(std::string_view hash, Algorithm algorithm) noexcept;
  [[nodiscard]] std::optional<ManifestEntry>
  parseManifestLine(std::string_view line, Algorithm algorithm);
} // namespace filemanager::checksum

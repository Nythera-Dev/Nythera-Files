#include "filemanager/checksum.h"

#include <algorithm>

namespace filemanager::checksum {
  namespace {
    std::string_view trim(std::string_view text) {
      while (!text.empty() && g_ascii_isspace(text.front()))
        text.remove_prefix(1);
      while (!text.empty() && g_ascii_isspace(text.back()))
        text.remove_suffix(1);
      return text;
    }
  } // namespace

  bool eligibleSelection(const std::filesystem::path& path, std::size_t count, bool localSelection) {
    if (count != 1 || !localSelection || !path.is_absolute())
      return false;
    std::error_code error;
    return std::filesystem::is_regular_file(std::filesystem::symlink_status(path, error));
  }

  std::string normalizeHash(std::string_view hash) { return nythera::util::checksum::normalize(hash); }

  Comparison compare(std::string_view calculated, std::string_view expected) {
    return nythera::util::checksum::matches(calculated, expected) ? Comparison::Match : Comparison::Mismatch;
  }

  bool automaticAlgorithm(Algorithm algorithm) {
    return std::ranges::find(automaticAlgorithms, algorithm) != std::end(automaticAlgorithms);
  }

  const char* label(Algorithm algorithm) {
    switch (algorithm) {
    case Algorithm::Md5:
      return "MD5 (legacy)";
    case Algorithm::Sha1:
      return "SHA-1 (legacy)";
    case Algorithm::Xxh3_128:
      return "XXH3-128 (non-cryptographic)";
    default:
      return name(algorithm);
    }
  }

  std::optional<Algorithm> fromHash(std::string_view hash) noexcept {
    std::optional<Algorithm> detected;
    for (const auto algorithm : manualAlgorithms) {
      if (validHash(hash, algorithm)) {
        if (detected)
          return std::nullopt;
        detected = algorithm;
      }
    }
    return detected;
  }

  std::optional<Algorithm> fromManifestName(std::string_view filename) noexcept {
    auto lower = normalizeHash(filename);
    if (lower.ends_with(".sha256"))
      return Algorithm::Sha256;
    if (lower.ends_with(".sha384"))
      return Algorithm::Sha384;
    if (lower.ends_with(".sha512"))
      return Algorithm::Sha512;
    if (lower.ends_with(".sha1"))
      return Algorithm::Sha1;
    if (lower.ends_with(".md5"))
      return Algorithm::Md5;
    if (lower.ends_with(".blake3") || lower.ends_with(".b3"))
      return Algorithm::Blake3;
    if (lower.ends_with(".xxh3-128") || lower.ends_with(".xxh128"))
      return Algorithm::Xxh3_128;
    return std::nullopt;
  }

  bool validHash(std::string_view hash, Algorithm algorithm) noexcept {
    return hash.size() == nythera::util::checksum::hexLength(algorithm)
        && std::ranges::all_of(hash, [](unsigned char c) { return g_ascii_isxdigit(c); });
  }
  std::optional<ManifestEntry> parseManifestLine(std::string_view line, Algorithm algorithm) {
    if (line.ends_with('\r'))
      line.remove_suffix(1);
    const bool escaped = line.starts_with('\\');
    if (escaped)
      line.remove_prefix(1);
    const auto split = line.find_first_of(" \t");
    if (split == std::string_view::npos || !validHash(line.substr(0, split), algorithm))
      return std::nullopt;
    const auto hash = line.substr(0, split);
    auto rest = line.substr(split);
    if (rest.starts_with("  ") || rest.starts_with(" *"))
      rest.remove_prefix(2); // Keep filename whitespace and literal leading asterisks.
    else
      rest.remove_prefix(1);
    if (rest.empty() || rest.find('\0') != std::string_view::npos)
      return std::nullopt;
    std::string filename;
    for (std::size_t i = 0; i < rest.size(); ++i) {
      if (!escaped || rest[i] != '\\') {
        filename += rest[i];
        continue;
      }
      if (++i == rest.size())
        return std::nullopt;
      switch (rest[i]) {
      case '\\':
        filename += '\\';
        break;
      case 'n':
        filename += '\n';
        break;
      case 'r':
        filename += '\r';
        break;
      default:
        return std::nullopt;
      }
    }
    return ManifestEntry{algorithm, normalizeHash(hash), std::move(filename)};
  }

  bool loadExpected(
      const std::filesystem::path& manifest, const std::filesystem::path& target, Algorithm algorithm,
      GCancellable* cancellable, std::string& expected, GError** error
  ) {
    constexpr std::size_t maxManifestBytes = 4 * 1024 * 1024;
    std::string contents;
    const auto invalid = [error](const char* message) {
      g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, message);
      return false;
    };
    if (!nythera::util::checksum::readRegular(manifest, cancellable, error, {}, [&](std::string_view chunk) {
          if (contents.size() + chunk.size() > maxManifestBytes)
            return invalid("Checksum manifests must be 4 MiB or smaller.");
          contents.append(chunk);
          return true;
        }))
      return false;

    std::optional<std::string> named, bare;
    std::size_t entries = 0;
    std::string_view remaining(contents);
    while (!remaining.empty()) {
      if (g_cancellable_set_error_if_cancelled(cancellable, error))
        return false;
      const auto end = remaining.find('\n');
      const auto line = remaining.substr(0, end);
      remaining.remove_prefix(end == std::string_view::npos ? remaining.size() : end + 1);
      const auto stripped = trim(line);
      if (stripped.empty() || stripped.starts_with('#'))
        continue;
      ++entries;
      if (validHash(stripped, algorithm)) {
        bare = normalizeHash(stripped);
        continue;
      }
      const auto parsed = parseManifestLine(line, algorithm);
      if (!parsed)
        return invalid("Malformed checksum manifest or incorrect algorithm.");
      // Manifest names are labels only. They never become paths passed to I/O.
      const std::filesystem::path relative(parsed->filename);
      if (relative.is_absolute() || std::ranges::find(relative, "..") != relative.end())
        continue;
      const auto normalized = relative.lexically_normal();
      if (normalized != target.filename()
          && (manifest.parent_path() / normalized).lexically_normal() != target.lexically_normal())
        continue;
      if (named && *named != parsed->hash)
        return invalid("The manifest contains conflicting checksums for the selected file.");
      named = parsed->hash;
    }
    if (bare && entries != 1)
      return invalid("A checksum without a filename must be the only entry in the manifest.");
    if (!bare && !named)
      return invalid("The manifest contains no checksum for the selected file.");
    expected = bare ? std::move(*bare) : std::move(*named);
    return true;
  }

} // namespace filemanager::checksum

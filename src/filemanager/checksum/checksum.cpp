#include "filemanager/checksum/checksum.h"

#include "filemanager/operations/fs_compat.h"

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <memory>
#include <unistd.h>

namespace filemanager::checksum {
  namespace {
    std::string_view trim(std::string_view text) {
      while (!text.empty() && g_ascii_isspace(text.front()))
        text.remove_prefix(1);
      while (!text.empty() && g_ascii_isspace(text.back()))
        text.remove_suffix(1);
      return text;
    }

    constexpr std::size_t maxManifestBytes = 4 * 1024 * 1024;

    bool invalid(GError** error, const char* message) {
      g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, message);
      return false;
    }

    bool readManifest(
        const std::filesystem::path& path,
        GCancellable* cancel,
        std::string& contents,
        GError** error
    ) {
      return nythera::util::checksum::readRegular(
          path,
          cancel,
          error,
          {},
          [&](std::string_view chunk) {
            if (contents.size() + chunk.size() > maxManifestBytes)
              return invalid(error, "Checksum manifests must be 4 MiB or smaller.");
            contents.append(chunk);
            return true;
          }
      );
    }

    bool matchesTarget(
        const std::filesystem::path& entry,
        const std::filesystem::path& manifest,
        const std::filesystem::path& target
    ) {
      // Entry names are labels. Only the selected target is used for file I/O.
      return (manifest.parent_path() / entry).lexically_normal() == target.lexically_normal();
    }

    std::string formatEntry(std::string_view hash, std::string_view relative) {
      const bool escape = relative.find_first_of("\\\n\r") != std::string_view::npos;
      std::string line = escape ? "\\" : "";
      line.append(hash);
      line += "  ";
      for (const char ch : relative) {
        switch (ch) {
        case '\\':
          line += "\\\\";
          break;
        case '\n':
          line += "\\n";
          break;
        case '\r':
          line += "\\r";
          break;
        default:
          line += ch;
          break;
        }
      }
      return line;
    }

    bool createManifest(
        const std::filesystem::path& destination,
        std::string_view contents,
        GCancellable* cancel,
        GError** error
    ) {
      auto temporary = (destination.parent_path() / ".nythera-checksum-XXXXXX").string();
      const auto ioError = [error](int code) {
        g_set_error_literal(error, G_IO_ERROR, g_io_error_from_errno(code), g_strerror(code));
        return false;
      };
      const int fd = g_mkstemp_full(temporary.data(), O_WRONLY | O_CLOEXEC, 0666);
      if (fd < 0)
        return ioError(errno);
      struct RemoveTemporary {
        const std::string& path;
        ~RemoveTemporary() { unlink(path.c_str()); }
      } remove{temporary};
      while (!contents.empty()) {
        const auto count = write(fd, contents.data(), contents.size());
        if (count < 0 && errno == EINTR)
          continue;
        if (count <= 0) {
          const int code = count < 0 ? errno : EIO;
          close(fd);
          return ioError(code);
        }
        contents.remove_prefix(static_cast<std::size_t>(count));
      }
      if (close(fd) != 0)
        return ioError(errno);
      if (g_cancellable_set_error_if_cancelled(cancel, error))
        return false;
      int code = 0;
      return fs_compat::renameNoReplaceRaw(temporary.c_str(), destination.c_str(), code, error);
    }

    std::optional<Algorithm> conventionalManifestAlgorithm(std::string_view filename) {
      if (const auto algorithm = fromManifestName(filename))
        return algorithm;
      const auto lower = normalizeHash(filename);
      for (const auto algorithm : manualAlgorithms) {
        const auto prefix = sidecarExtension(algorithm).substr(1);
        if (lower.starts_with(prefix) && std::string_view(lower).substr(prefix.size()) == "sums")
          return algorithm;
      }
      return std::nullopt;
    }
  } // namespace

  std::string_view sidecarExtension(Algorithm algorithm) {
    switch (algorithm) {
    case Algorithm::Md5:
      return ".md5";
    case Algorithm::Sha1:
      return ".sha1";
    case Algorithm::Sha256:
      return ".sha256";
    case Algorithm::Sha384:
      return ".sha384";
    case Algorithm::Sha512:
      return ".sha512";
    case Algorithm::Blake3:
      return ".blake3";
    case Algorithm::Xxh3_128:
      return ".xxh3-128";
    }
    return ".sha256";
  }

  bool
  eligibleSelection(const std::filesystem::path& path, std::size_t count, bool localSelection) {
    if (count != 1 || !localSelection || !path.is_absolute())
      return false;
    std::error_code error;
    return std::filesystem::is_regular_file(std::filesystem::symlink_status(path, error));
  }

  std::string normalizeHash(std::string_view hash) {
    return nythera::util::checksum::normalize(hash);
  }

  Comparison compare(std::string_view calculated, std::string_view expected) {
    return nythera::util::checksum::matches(calculated, expected) ? Comparison::Match
                                                                  : Comparison::Mismatch;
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
    if (rest.empty() || rest.contains('\0'))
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

  bool saveManifest(
      const std::filesystem::path& manifest,
      const std::filesystem::path& target,
      Algorithm algorithm,
      std::string_view hash,
      ManifestWrite mode,
      GCancellable* cancel,
      GError** error
  ) {
    std::error_code ec;
    if (manifest.lexically_normal() == target.lexically_normal()
        || std::filesystem::equivalent(manifest, target, ec))
      return invalid(error, "Choose a manifest path different from the file being checksummed.");
    const auto relative =
        target.lexically_normal().lexically_relative(manifest.parent_path().lexically_normal());
    if (relative.empty() || !validHash(hash, algorithm))
      return invalid(error, "Could not make a checksum entry for this file.");
    const auto entry = formatEntry(hash, relative.native());
    if (mode != ManifestWrite::Sidecar) {
      if (const auto known = conventionalManifestAlgorithm(manifest.filename().native());
          known && *known != algorithm)
        return invalid(error, "The manifest name indicates a different checksum algorithm.");
    }
    if (mode == ManifestWrite::Create)
      return createManifest(manifest, entry + '\n', cancel, error);

    const std::unique_ptr<GFile, decltype(&g_object_unref)> file(
        g_file_new_for_path(manifest.c_str()),
        g_object_unref
    );
    std::unique_ptr<GFileInfo, decltype(&g_object_unref)> info(nullptr, g_object_unref);
    const char* etag = nullptr;
    std::string contents;
    if (mode == ManifestWrite::Update) {
      info.reset(g_file_query_info(
          file.get(),
          G_FILE_ATTRIBUTE_ETAG_VALUE,
          G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS,
          cancel,
          error
      ));
      if (!info)
        return false;
      etag = g_file_info_get_etag(info.get());
      if (!etag)
        return invalid(error, "Could not check the manifest for concurrent changes.");
      std::string original;
      if (!readManifest(manifest, cancel, original, error))
        return false;
      std::string_view remaining(original);
      bool replaced = false;
      while (!remaining.empty()) {
        if (g_cancellable_set_error_if_cancelled(cancel, error))
          return false;
        const auto end = remaining.find('\n');
        const auto line = remaining.substr(0, end);
        const auto bytes = remaining.substr(0, end == std::string_view::npos ? end : end + 1);
        remaining.remove_prefix(bytes.size());
        const auto stripped = trim(line);
        if (stripped.empty() || stripped.starts_with('#')) {
          contents.append(bytes);
          continue;
        }
        const auto parsed = parseManifestLine(line, algorithm);
        if (!parsed)
          return invalid(
              error,
              "The manifest must contain named entries for the selected checksum algorithm."
          );
        if (!matchesTarget(parsed->filename, manifest, target)) {
          contents.append(bytes);
        } else if (!replaced) {
          contents += entry;
          if (line.ends_with('\r'))
            contents += '\r';
          if (end != std::string_view::npos)
            contents += '\n';
          replaced = true;
        }
      }
      if (!replaced) {
        if (!contents.empty() && !contents.ends_with('\n'))
          contents += '\n';
        contents += entry + '\n';
      }
      if (contents.size() > maxManifestBytes)
        return invalid(error, "Checksum manifests must be 4 MiB or smaller.");
    } else {
      contents = entry + '\n';
    }
    return g_file_replace_contents(
        file.get(),
        contents.data(),
        contents.size(),
        etag,
        false,
        G_FILE_CREATE_NONE,
        nullptr,
        cancel,
        error
    );
  }

  bool loadExpected(
      const std::filesystem::path& manifest,
      const std::filesystem::path& target,
      Algorithm algorithm,
      GCancellable* cancellable,
      std::string& expected,
      GError** error
  ) {
    std::string contents;
    if (!readManifest(manifest, cancellable, contents, error))
      return false;

    std::optional<std::string> named, legacyBasename, bare;
    bool legacyConflict = false;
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
        return invalid(error, "Malformed checksum manifest or incorrect algorithm.");
      const std::filesystem::path entry(parsed->filename);
      if (!entry.is_absolute() && matchesTarget(entry, manifest, target)) {
        if (named && *named != parsed->hash)
          return invalid(
              error,
              "The manifest contains conflicting checksums for the selected file."
          );
        named = parsed->hash;
      } else if (
          !entry.is_absolute()
          && std::ranges::find(entry, "..") == entry.end()
          && entry.lexically_normal() == target.filename()
      ) {
        legacyConflict = legacyConflict || (legacyBasename && *legacyBasename != parsed->hash);
        legacyBasename = parsed->hash;
      }
    }
    if (bare && entries != 1)
      return invalid(
          error,
          "A checksum without a filename must be the only entry in the manifest."
      );
    // A relative path that resolves to the target takes precedence over legacy basename-only
    // manifests.
    if (!named) {
      if (legacyConflict)
        return invalid(error, "The manifest contains conflicting checksums for the selected file.");
      named = std::move(legacyBasename);
    }
    if (!bare && !named)
      return invalid(error, "The manifest contains no checksum for the selected file.");
    expected = bare ? std::move(*bare) : std::move(*named);
    return true;
  }

} // namespace filemanager::checksum

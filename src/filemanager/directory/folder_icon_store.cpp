#include "filemanager/directory/folder_icon_store.h"

#include "config/application_paths.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <list>
#include <memory>
#include <mutex>
#include <sqlite3.h>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <unordered_map>

namespace filemanager::folder_icons {
  namespace {
    namespace fs = std::filesystem;
    constexpr std::size_t kDirectoryMetadataLimit = 65536;
    constexpr std::size_t kDirectoryCacheLimit = 128;
    using Db = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
    using Stmt = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

    struct Identity {
      std::uint64_t device = 0;
      std::uint64_t inode = 0;
      bool valid = false;
    };

    Identity identityFor(const fs::path& path) {
      struct stat info{};
      if (::lstat(path.c_str(), &info) != 0)
        return {};
      return {
          static_cast<std::uint64_t>(info.st_dev),
          static_cast<std::uint64_t>(info.st_ino),
          true
      };
    }

    fs::path normalized(const fs::path& path) { return path.lexically_normal(); }

    bool isWithin(const fs::path& path, const fs::path& root) {
      const auto relative = path.lexically_relative(root);
      return !relative.empty() && *relative.begin() != ".." && !relative.is_absolute();
    }

    void setError(GError** error, GIOErrorEnum code, const char* message) {
      if (error)
        g_set_error_literal(error, G_IO_ERROR, code, message);
    }

    Db openDatabase(const fs::path& path, bool create, GError** error) {
      if (path.empty()) {
        setError(error, G_IO_ERROR_FAILED, "The folder icon database path is unavailable.");
        return {nullptr, sqlite3_close};
      }
      if (create) {
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        if (ec) {
          if (error)
            g_set_error(
                error,
                G_IO_ERROR,
                G_IO_ERROR_FAILED,
                "Could not create the folder icon database directory: %s",
                ec.message().c_str()
            );
          return {nullptr, sqlite3_close};
        }
      } else {
        std::error_code ec;
        if (!fs::exists(path, ec) || ec)
          return {nullptr, sqlite3_close};
      }
      sqlite3* raw = nullptr;
      const int flags = create ? SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE : SQLITE_OPEN_READONLY;
      const int rc = sqlite3_open_v2(path.c_str(), &raw, flags | SQLITE_OPEN_NOFOLLOW, nullptr);
      Db db(raw, sqlite3_close);
      if (rc != SQLITE_OK || !raw || sqlite3_busy_timeout(raw, 1500) != SQLITE_OK) {
        if (error)
          g_set_error(
              error,
              G_IO_ERROR,
              G_IO_ERROR_FAILED,
              "Folder icon database: %s",
              raw ? sqlite3_errmsg(raw) : "could not open the database"
          );
        db.reset();
        return db;
      }
      if (create
          && sqlite3_exec(
                 raw,
                 "CREATE TABLE IF NOT EXISTS folder_icons ("
                 "path TEXT PRIMARY KEY NOT NULL, icon TEXT NOT NULL, themed INTEGER NOT NULL, "
                 "device INTEGER, inode INTEGER) WITHOUT ROWID",
                 nullptr,
                 nullptr,
                 nullptr
             ) != SQLITE_OK) {
        if (error)
          g_set_error(
              error,
              G_IO_ERROR,
              G_IO_ERROR_FAILED,
              "Folder icon database: %s",
              sqlite3_errmsg(raw)
          );
        db.reset();
      }
      return db;
    }

    Stmt prepare(sqlite3* db, const char* sql, GError** error) {
      sqlite3_stmt* raw = nullptr;
      if (sqlite3_prepare_v2(db, sql, -1, &raw, nullptr) != SQLITE_OK) {
        if (error)
          g_set_error(
              error,
              G_IO_ERROR,
              G_IO_ERROR_FAILED,
              "Folder icon database: %s",
              sqlite3_errmsg(db)
          );
        return {nullptr, sqlite3_finalize};
      }
      return {raw, sqlite3_finalize};
    }

    bool bindPath(sqlite3_stmt* stmt, int index, const fs::path& path) {
      const auto value = path.string();
      return sqlite3_bind_text(stmt, index, value.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK;
    }

    struct DirectoryMetadata {
      std::optional<std::string> icon;
      std::optional<std::string> emptyIcon;
      bool valid = false;
    };

    struct CacheEntry {
      std::string contents;
      std::int64_t mtime = 0;
      std::int64_t size = 0;
      std::list<std::string>::iterator lru;
    };
    std::mutex g_cacheMutex;
    std::list<std::string> g_cacheLru;
    std::unordered_map<std::string, CacheEntry> g_directoryCache;

    std::optional<std::string>
    readBounded(const fs::path& path, std::int64_t& mtime, std::int64_t& size) {
      const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
      if (fd < 0)
        return std::nullopt;
      struct stat info{};
      if (::fstat(fd, &info) != 0
          || !S_ISREG(info.st_mode)
          || info.st_size < 0
          || static_cast<std::uint64_t>(info.st_size) > kDirectoryMetadataLimit) {
        ::close(fd);
        return std::nullopt;
      }
      mtime = static_cast<std::int64_t>(info.st_mtim.tv_sec) * 1000000000LL
          + static_cast<std::int64_t>(info.st_mtim.tv_nsec);
      size = static_cast<std::int64_t>(info.st_size);
      const auto key = path.string();
      {
        std::scoped_lock lock(g_cacheMutex);
        const auto found = g_directoryCache.find(key);
        if (found != g_directoryCache.end()
            && found->second.mtime == mtime
            && found->second.size == size) {
          g_cacheLru.splice(g_cacheLru.begin(), g_cacheLru, found->second.lru);
          ::close(fd);
          return found->second.contents;
        }
      }
      std::string data(kDirectoryMetadataLimit + 1, '\0');
      std::size_t count = 0;
      while (count < data.size()) {
        const auto bytes = ::read(fd, data.data() + count, data.size() - count);
        if (bytes < 0 && errno == EINTR)
          continue;
        if (bytes < 0) {
          ::close(fd);
          return std::nullopt;
        }
        if (bytes == 0)
          break;
        count += static_cast<std::size_t>(bytes);
      }
      ::close(fd);
      if (count > kDirectoryMetadataLimit)
        return std::nullopt;
      data.resize(count);
      {
        std::scoped_lock lock(g_cacheMutex);
        if (const auto old = g_directoryCache.find(key); old != g_directoryCache.end()) {
          g_cacheLru.erase(old->second.lru);
          g_directoryCache.erase(old);
        }
        g_cacheLru.push_front(key);
        g_directoryCache.emplace(key, CacheEntry{data, mtime, size, g_cacheLru.begin()});
        while (g_directoryCache.size() > kDirectoryCacheLimit) {
          g_directoryCache.erase(g_cacheLru.back());
          g_cacheLru.pop_back();
        }
      }
      return data;
    }

    std::optional<std::string> readBoundedAt(int dirFd, const char* name) {
      const int fd = ::openat(dirFd, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
      if (fd < 0)
        return std::nullopt;
      struct stat info{};
      if (::fstat(fd, &info) != 0
          || !S_ISREG(info.st_mode)
          || info.st_size < 0
          || static_cast<std::uint64_t>(info.st_size) > kDirectoryMetadataLimit) {
        ::close(fd);
        return std::nullopt;
      }
      std::string data(kDirectoryMetadataLimit + 1, '\0');
      std::size_t count = 0;
      while (count < data.size()) {
        const auto bytes = ::read(fd, data.data() + count, data.size() - count);
        if (bytes < 0 && errno == EINTR)
          continue;
        if (bytes < 0) {
          ::close(fd);
          return std::nullopt;
        }
        if (bytes == 0)
          break;
        count += static_cast<std::size_t>(bytes);
      }
      ::close(fd);
      if (count > kDirectoryMetadataLimit)
        return std::nullopt;
      data.resize(count);
      return data;
    }

    DirectoryMetadata parseMetadata(const std::string& data) {
      DirectoryMetadata result;
      if (data.empty() || std::memchr(data.data(), '\0', data.size()))
        return result;
      GKeyFile* file = g_key_file_new();
      if (!g_key_file_load_from_data(file, data.data(), data.size(), G_KEY_FILE_NONE, nullptr)) {
        g_key_file_unref(file);
        return result;
      }
      result.valid = true;
      auto get = [file](const char* key) -> std::optional<std::string> {
        gchar* value = g_key_file_get_string(file, "Desktop Entry", key, nullptr);
        if (!value)
          return std::nullopt;
        std::string copy(value);
        g_free(value);
        if (copy.empty() || copy.size() > 4096)
          return std::nullopt;
        return copy;
      };
      result.icon = get("Icon");
      result.emptyIcon = get("EmptyIcon");
      g_key_file_unref(file);
      return result;
    }

    IconAssociation associationFromMetadata(const std::string& value, const fs::path& folder) {
      fs::path iconPath(value);
      if (iconPath.is_absolute())
        return {iconPath.lexically_normal().string(), false};
      if (value.contains('/') || value.contains('\\') || value == "." || value == "..")
        return {(folder / iconPath).lexically_normal().string(), false};
      return {value, true};
    }

    bool isEmptyDirectory(const fs::path& path) {
      std::error_code ec;
      for (fs::directory_iterator it(path, ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (name.empty() || name.front() != '.')
          return false;
      }
      return !ec;
    }

    std::optional<IconAssociation> readSidecar(const fs::path& folder) {
      std::int64_t mtime = 0, size = 0;
      auto data = readBounded(folder / ".directory", mtime, size);
      if (!data)
        return std::nullopt;
      const auto metadata = parseMetadata(*data);
      if (metadata.emptyIcon && isEmptyDirectory(folder))
        return associationFromMetadata(*metadata.emptyIcon, folder);
      if (metadata.icon)
        return associationFromMetadata(*metadata.icon, folder);
      return std::nullopt;
    }

    bool writeSidecar(const fs::path& folder, const IconAssociation* association, GError** error) {
      const auto path = folder / ".directory";
      const int dirFd = ::open(folder.c_str(), O_RDONLY | O_CLOEXEC | O_DIRECTORY | O_NOFOLLOW);
      if (dirFd < 0) {
        if (error)
          g_set_error(
              error,
              G_IO_ERROR,
              G_IO_ERROR_FAILED,
              "Could not safely open folder: %s",
              g_strerror(errno)
          );
        return false;
      }
      GKeyFile* keyFile = g_key_file_new();
      struct stat existingInfo{};
      const bool existing = ::fstatat(dirFd, ".directory", &existingInfo, AT_SYMLINK_NOFOLLOW) == 0;
      if (!existing && errno != ENOENT) {
        if (error)
          g_set_error(
              error,
              G_IO_ERROR,
              G_IO_ERROR_FAILED,
              "Could not inspect .directory file: %s",
              g_strerror(errno)
          );
        g_key_file_unref(keyFile);
        ::close(dirFd);
        return false;
      }
      if (existing) {
        if (!S_ISREG(existingInfo.st_mode)) {
          setError(
              error,
              G_IO_ERROR_INVALID_DATA,
              ".directory must be a regular file, not a symlink or special file."
          );
          g_key_file_unref(keyFile);
          ::close(dirFd);
          return false;
        }
        const auto contents = readBoundedAt(dirFd, ".directory");
        if (!contents
            || !g_key_file_load_from_data(
                keyFile,
                contents->data(),
                contents->size(),
                static_cast<GKeyFileFlags>(G_KEY_FILE_KEEP_COMMENTS | G_KEY_FILE_KEEP_TRANSLATIONS),
                error
            )) {
          if (error && !*error)
            g_set_error_literal(
                error,
                G_IO_ERROR,
                G_IO_ERROR_INVALID_DATA,
                ".directory file is unreadable or too large."
            );
          g_key_file_unref(keyFile);
          ::close(dirFd);
          return false;
        }
      }
      if (!association
          && !g_key_file_has_key(keyFile, "Desktop Entry", "Icon", nullptr)
          && !g_key_file_has_key(keyFile, "Desktop Entry", "EmptyIcon", nullptr)) {
        g_key_file_unref(keyFile);
        ::close(dirFd);
        return true;
      }
      if (!g_key_file_has_group(keyFile, "Desktop Entry"))
        g_key_file_set_string(keyFile, "Desktop Entry", "Type", "Directory");
      if (association) {
        std::string value = association->icon;
        if (!association->themed) {
          fs::path image(value);
          if (image.is_absolute()) {
            std::error_code ec;
            const auto absoluteFolder = fs::absolute(folder, ec).lexically_normal();
            const auto relative = ec ? fs::path{} : image.lexically_relative(absoluteFolder);
            if (!relative.empty() && !relative.is_absolute() && *relative.begin() != "..") {
              value = relative.generic_string();
              if (!value.starts_with("./"))
                value = "./" + value;
            }
          }
        }
        g_key_file_set_string(keyFile, "Desktop Entry", "Icon", value.c_str());
      } else {
        g_key_file_remove_key(keyFile, "Desktop Entry", "Icon", nullptr);
      }
      // EmptyIcon is a separate KDE empty-folder override. A user-selected icon
      // takes precedence for every folder state, so remove only that key.
      g_key_file_remove_key(keyFile, "Desktop Entry", "EmptyIcon", nullptr);
      gsize length = 0;
      gchar* serialized = g_key_file_to_data(keyFile, &length, error);
      g_key_file_unref(keyFile);
      if (!serialized) {
        ::close(dirFd);
        return false;
      }
      gchar* uuid = g_uuid_string_random();
      const std::string tempName = ".directory.nythera-" + std::string(uuid ? uuid : "fallback");
      g_free(uuid);
      const int tempFd =
          ::openat(dirFd, tempName.c_str(), O_WRONLY | O_CLOEXEC | O_CREAT | O_EXCL, 0600);
      bool written = tempFd >= 0;
      if (written) {
        std::size_t offset = 0;
        while (offset < length) {
          const auto bytes = ::write(tempFd, serialized + offset, length - offset);
          if (bytes < 0 && errno == EINTR)
            continue;
          if (bytes <= 0) {
            written = false;
            break;
          }
          offset += static_cast<std::size_t>(bytes);
        }
        const mode_t mode = existing ? (existingInfo.st_mode & 07777) : 0644;
        if (written && ::fchmod(tempFd, mode) != 0)
          written = false;
        if (written && ::fsync(tempFd) != 0)
          written = false;
        if (::close(tempFd) != 0)
          written = false;
        if (written) {
          struct stat currentInfo{};
          const bool existsNow =
              ::fstatat(dirFd, ".directory", &currentInfo, AT_SYMLINK_NOFOLLOW) == 0;
          const bool sameExisting = existing
              && existsNow
              && currentInfo.st_dev == existingInfo.st_dev
              && currentInfo.st_ino == existingInfo.st_ino
              && currentInfo.st_size == existingInfo.st_size
              && currentInfo.st_mtim.tv_sec == existingInfo.st_mtim.tv_sec
              && currentInfo.st_mtim.tv_nsec == existingInfo.st_mtim.tv_nsec;
          const bool stillAbsent = !existing && !existsNow && errno == ENOENT;
          if ((!sameExisting && !stillAbsent)
              || ::renameat(dirFd, tempName.c_str(), dirFd, ".directory") != 0)
            written = false;
        }
        if (!written)
          ::unlinkat(dirFd, tempName.c_str(), 0);
      } else if (error) {
        g_set_error(
            error,
            G_IO_ERROR,
            G_IO_ERROR_FAILED,
            "Could not create a temporary .directory file: %s",
            g_strerror(errno)
        );
      }
      if (!written && error && !*error)
        g_set_error(
            error,
            G_IO_ERROR,
            G_IO_ERROR_FAILED,
            "Could not safely update .directory: %s",
            g_strerror(errno)
        );
      ::close(dirFd);
      g_free(serialized);
      if (written) {
        std::scoped_lock lock(g_cacheMutex);
        const auto key = path.string();
        if (const auto entry = g_directoryCache.find(key); entry != g_directoryCache.end()) {
          g_cacheLru.erase(entry->second.lru);
          g_directoryCache.erase(entry);
        }
      }
      return written;
    }

    std::optional<IconAssociation> readDatabase(const fs::path& database, const fs::path& path) {
      auto db = openDatabase(database, false, nullptr);
      if (!db)
        return std::nullopt;
      auto stmt = prepare(
          db.get(),
          "SELECT icon, themed, device, inode FROM folder_icons WHERE path = ?1",
          nullptr
      );
      if (!stmt || !bindPath(stmt.get(), 1, path) || sqlite3_step(stmt.get()) != SQLITE_ROW)
        return std::nullopt;
      const auto* icon = reinterpret_cast<const char*>(sqlite3_column_text(stmt.get(), 0));
      if (!icon || !*icon)
        return std::nullopt;
      const Identity current = identityFor(path);
      if (current.valid
          && sqlite3_column_type(stmt.get(), 2) != SQLITE_NULL
          && sqlite3_column_type(stmt.get(), 3) != SQLITE_NULL) {
        const auto storedDevice = static_cast<std::uint64_t>(sqlite3_column_int64(stmt.get(), 2));
        const auto storedInode = static_cast<std::uint64_t>(sqlite3_column_int64(stmt.get(), 3));
        if (current.device != storedDevice || current.inode != storedInode)
          return std::nullopt;
      }
      return IconAssociation{icon, sqlite3_column_int(stmt.get(), 1) != 0};
    }

    bool writeDatabase(
        const fs::path& database,
        const fs::path& path,
        const IconAssociation* association,
        GError** error
    ) {
      auto db = openDatabase(database, true, error);
      if (!db)
        return false;
      const Identity identity = identityFor(path);
      auto stmt = prepare(
          db.get(),
          association ? "INSERT INTO folder_icons(path, icon, themed, device, inode) VALUES(?1, "
                        "?2, ?3, ?4, ?5) "
                        "ON CONFLICT(path) DO UPDATE SET icon=excluded.icon, "
                        "themed=excluded.themed, device=excluded.device, inode=excluded.inode"
                      : "DELETE FROM folder_icons WHERE path = ?1",
          error
      );
      if (!stmt || !bindPath(stmt.get(), 1, path))
        return false;
      if (association) {
        sqlite3_bind_text(stmt.get(), 2, association->icon.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(stmt.get(), 3, association->themed ? 1 : 0);
        if (identity.valid) {
          sqlite3_bind_int64(stmt.get(), 4, static_cast<sqlite3_int64>(identity.device));
          sqlite3_bind_int64(stmt.get(), 5, static_cast<sqlite3_int64>(identity.inode));
        } else {
          sqlite3_bind_null(stmt.get(), 4);
          sqlite3_bind_null(stmt.get(), 5);
        }
      }
      if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
        if (error)
          g_set_error(
              error,
              G_IO_ERROR,
              G_IO_ERROR_FAILED,
              "Folder icon database: %s",
              sqlite3_errmsg(db.get())
          );
        return false;
      }
      return true;
    }
  } // namespace

  FolderIconStore::FolderIconStore(fs::path databasePath)
      : m_databasePath(std::move(databasePath)) {
    if (m_databasePath.empty()) {
      const auto root = FileUtils::applicationStateDir("files");
      if (!root.empty())
        m_databasePath = fs::path(root) / "databases/folder-icons.sqlite3";
    }
  }

  std::vector<IconAssociation> FolderIconStore::resolve(const fs::path& rawPath) const {
    std::vector<IconAssociation> result;
    const auto path = normalized(rawPath);
    const Identity linkIdentity = identityFor(path);
    struct stat targetInfo{};
    struct stat linkInfo{};
    const bool isLink =
        linkIdentity.valid && ::lstat(path.c_str(), &linkInfo) == 0 && S_ISLNK(linkInfo.st_mode);
    if (isLink) {
      if (const auto own = readDatabase(m_databasePath, path))
        result.push_back(*own);
      if (::stat(path.c_str(), &targetInfo) == 0 && S_ISDIR(targetInfo.st_mode)) {
        std::error_code ec;
        const auto target = fs::canonical(path, ec).lexically_normal();
        if (ec)
          return result;
        if (const auto sidecar = readSidecar(target))
          result.push_back(*sidecar);
        if (const auto local = readDatabase(m_databasePath, target))
          result.push_back(*local);
      }
      return result;
    }
    struct stat info{};
    if (::stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode))
      if (const auto sidecar = readSidecar(path))
        result.push_back(*sidecar);
    if (const auto local = readDatabase(m_databasePath, path))
      result.push_back(*local);
    return result;
  }

  bool FolderIconStore::set(
      const fs::path& rawPath,
      const IconAssociation& association,
      StoragePreference preference,
      GError** error
  ) {
    const auto path = normalized(rawPath);
    struct stat noFollow{};
    const bool isLink = ::lstat(path.c_str(), &noFollow) == 0 && S_ISLNK(noFollow.st_mode);
    if (isLink) {
      struct stat target{};
      if (::stat(path.c_str(), &target) != 0 || !S_ISDIR(target.st_mode)) {
        setError(
            error,
            G_IO_ERROR_NOT_DIRECTORY,
            "Custom icons can only be assigned to directory symlinks."
        );
        return false;
      }
      return writeDatabase(m_databasePath, path, &association, error);
    }
    struct stat target{};
    if (::stat(path.c_str(), &target) != 0 || !S_ISDIR(target.st_mode)) {
      setError(
          error,
          G_IO_ERROR_NOT_DIRECTORY,
          "Custom icons can only be assigned to directories or directory symlinks."
      );
      return false;
    }
    const auto sidecarPath = path / ".directory";
    struct stat sidecarInfo{};
    const bool sidecarExists = ::lstat(sidecarPath.c_str(), &sidecarInfo) == 0;
    if (!sidecarExists && errno != ENOENT) {
      if (error)
        g_set_error(
            error,
            G_IO_ERROR,
            G_IO_ERROR_FAILED,
            "Could not inspect .directory file: %s",
            g_strerror(errno)
        );
      return false;
    }
    if (sidecarExists && !S_ISREG(sidecarInfo.st_mode)) {
      setError(
          error,
          G_IO_ERROR_INVALID_DATA,
          ".directory must be a regular file, not a symlink or special file."
      );
      return false;
    }
    std::int64_t sidecarMtime = 0, sidecarSize = 0;
    const auto existingContents = sidecarExists
        ? readBounded(sidecarPath, sidecarMtime, sidecarSize)
        : std::optional<std::string>{};
    if (sidecarExists && !existingContents) {
      setError(
          error,
          G_IO_ERROR_INVALID_DATA,
          ".directory is inaccessible or exceeds the supported size limit."
      );
      return false;
    }
    const auto existing = existingContents ? parseMetadata(*existingContents) : DirectoryMetadata{};
    if (sidecarExists && !existing.valid) {
      setError(error, G_IO_ERROR_INVALID_DATA, ".directory contains invalid metadata.");
      return false;
    }
    const bool hasExistingIcon = existing.icon.has_value() || existing.emptyIcon.has_value();
    if (preference == StoragePreference::Directory) {
      return writeSidecar(path, &association, error);
    }
    if (!writeDatabase(m_databasePath, path, &association, error))
      return false;
    return !hasExistingIcon || writeSidecar(path, &association, error);
  }

  bool FolderIconStore::restoreDefault(const fs::path& rawPath, GError** error) {
    const auto path = normalized(rawPath);
    struct stat noFollow{};
    const bool isLink = ::lstat(path.c_str(), &noFollow) == 0 && S_ISLNK(noFollow.st_mode);
    if (isLink)
      return writeDatabase(m_databasePath, path, nullptr, error);
    struct stat sidecarInfo{};
    const bool hasSidecar = ::lstat((path / ".directory").c_str(), &sidecarInfo) == 0;
    if (!hasSidecar && errno != ENOENT) {
      if (error)
        g_set_error(
            error,
            G_IO_ERROR,
            G_IO_ERROR_FAILED,
            "Could not inspect .directory file: %s",
            g_strerror(errno)
        );
      return false;
    }
    if (hasSidecar && !writeSidecar(path, nullptr, error))
      return false;
    return writeDatabase(m_databasePath, path, nullptr, error);
  }

  bool
  FolderIconStore::remapMovedPath(const fs::path& rawOld, const fs::path& rawNew, GError** error) {
    const auto oldPath = normalized(rawOld);
    const auto newPath = normalized(rawNew);
    auto db = openDatabase(m_databasePath, true, error);
    if (!db)
      return error == nullptr || *error == nullptr;
    auto query = prepare(db.get(), "SELECT path, icon, themed FROM folder_icons", error);
    if (!query)
      return false;
    struct Row {
      fs::path path;
      std::string icon;
      bool themed = true;
    };
    std::vector<Row> rows;
    while (sqlite3_step(query.get()) == SQLITE_ROW) {
      const auto* path = reinterpret_cast<const char*>(sqlite3_column_text(query.get(), 0));
      const auto* icon = reinterpret_cast<const char*>(sqlite3_column_text(query.get(), 1));
      if (!path || !icon)
        continue;
      const fs::path source(path);
      const bool pathMoves = source == oldPath || isWithin(source, oldPath);
      const bool imageMoves = sqlite3_column_int(query.get(), 2) == 0
          && (fs::path(icon) == oldPath || isWithin(fs::path(icon), oldPath));
      if (pathMoves || imageMoves)
        rows.push_back({source, icon, sqlite3_column_int(query.get(), 2) != 0});
    }
    if (rows.empty())
      return true;
    if (sqlite3_exec(db.get(), "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) != SQLITE_OK)
      return false;
    for (const auto& row : rows) {
      const bool pathMoves = row.path == oldPath || isWithin(row.path, oldPath);
      const auto suffix =
          pathMoves && row.path != oldPath ? row.path.lexically_relative(oldPath) : fs::path{};
      const auto destination =
          pathMoves ? (suffix.empty() ? newPath : (newPath / suffix)).lexically_normal() : row.path;
      std::string icon = row.icon;
      if (!row.themed) {
        const fs::path image(icon);
        if (image == oldPath || isWithin(image, oldPath))
          icon = (image == oldPath ? newPath : newPath / image.lexically_relative(oldPath))
                     .lexically_normal()
                     .string();
      }
      const Identity identity = identityFor(destination);
      auto update = prepare(
          db.get(),
          "INSERT INTO folder_icons(path, icon, themed, device, inode) VALUES(?1, ?2, ?3, ?4, ?5) "
          "ON CONFLICT(path) DO UPDATE SET icon=excluded.icon, themed=excluded.themed, "
          "device=excluded.device, inode=excluded.inode",
          error
      );
      if (!update || !bindPath(update.get(), 1, destination)) {
        sqlite3_exec(db.get(), "ROLLBACK", nullptr, nullptr, nullptr);
        return false;
      }
      sqlite3_bind_text(update.get(), 2, icon.c_str(), -1, SQLITE_TRANSIENT);
      sqlite3_bind_int(update.get(), 3, row.themed ? 1 : 0);
      if (identity.valid) {
        sqlite3_bind_int64(update.get(), 4, static_cast<sqlite3_int64>(identity.device));
        sqlite3_bind_int64(update.get(), 5, static_cast<sqlite3_int64>(identity.inode));
      } else {
        sqlite3_bind_null(update.get(), 4);
        sqlite3_bind_null(update.get(), 5);
      }
      if (sqlite3_step(update.get()) != SQLITE_DONE) {
        sqlite3_exec(db.get(), "ROLLBACK", nullptr, nullptr, nullptr);
        return false;
      }
      if (pathMoves && destination != row.path) {
        auto remove = prepare(db.get(), "DELETE FROM folder_icons WHERE path=?1", error);
        if (!remove
            || !bindPath(remove.get(), 1, row.path)
            || sqlite3_step(remove.get()) != SQLITE_DONE) {
          sqlite3_exec(db.get(), "ROLLBACK", nullptr, nullptr, nullptr);
          return false;
        }
      }
    }
    if (sqlite3_exec(db.get(), "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK) {
      sqlite3_exec(db.get(), "ROLLBACK", nullptr, nullptr, nullptr);
      return false;
    }
    invalidate(oldPath);
    invalidate(newPath);
    return true;
  }

  void FolderIconStore::invalidate(const fs::path& path) {
    std::scoped_lock lock(g_cacheMutex);
    if (path.empty()) {
      g_directoryCache.clear();
      g_cacheLru.clear();
      return;
    }
    const auto root = path.lexically_normal();
    for (auto it = g_directoryCache.begin(); it != g_directoryCache.end();) {
      const fs::path metadataPath(it->first);
      const auto folder = metadataPath.parent_path();
      if (folder == root || isWithin(folder, root)) {
        g_cacheLru.erase(it->second.lru);
        it = g_directoryCache.erase(it);
      } else {
        ++it;
      }
    }
  }

} // namespace filemanager::folder_icons

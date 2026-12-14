#include "filemanager/checksum/checksum_store.h"

#include "config/application_paths.h"

#include <memory>
#include <sqlite3.h>

namespace filemanager::checksum {
  namespace {
    using Database = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
    using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

    bool reportDatabaseError(sqlite3* db, GError** error) {
      g_set_error(
          error,
          G_IO_ERROR,
          G_IO_ERROR_FAILED,
          "Checksum database: %s",
          db ? sqlite3_errmsg(db) : "could not open the database"
      );
      return false;
    }

    Database open(const std::filesystem::path& path, int flags, GError** error) {
      sqlite3* raw = nullptr;
      const int result = sqlite3_open_v2(path.c_str(), &raw, flags | SQLITE_OPEN_NOFOLLOW, nullptr);
      Database db(raw, sqlite3_close);
      if (result != SQLITE_OK || sqlite3_busy_timeout(raw, 1500) != SQLITE_OK) {
        reportDatabaseError(raw, error);
        db.reset();
      }
      return db;
    }

    Statement prepare(
        sqlite3* db,
        const char* sql,
        const std::filesystem::path& target,
        Algorithm algorithm
    ) {
      sqlite3_stmt* raw = nullptr;
      const int result = sqlite3_prepare_v2(db, sql, -1, &raw, nullptr);
      Statement stmt(raw, sqlite3_finalize);
      if (result != SQLITE_OK
          || sqlite3_bind_text(raw, 1, target.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK
          || sqlite3_bind_text(raw, 2, name(algorithm), -1, SQLITE_STATIC) != SQLITE_OK)
        stmt.reset();
      return stmt;
    }
  } // namespace

  std::filesystem::path savedChecksumsPath() {
    const auto dir = FileUtils::applicationStateDir(FileUtils::Application::Files);
    return dir.empty() ? std::filesystem::path{}
                       : std::filesystem::path(dir) / "databases/checksums.sqlite3";
  }

  bool readSavedChecksum(
      const std::filesystem::path& database,
      const std::filesystem::path& target,
      Algorithm algorithm,
      GCancellable* cancel,
      std::string& hash,
      GError** error
  ) {
    hash.clear();
    if (g_cancellable_set_error_if_cancelled(cancel, error))
      return false;
    std::error_code ec;
    if (!std::filesystem::exists(database, ec) && !ec)
      return true;
    auto db = open(database, SQLITE_OPEN_READONLY, error);
    if (!db)
      return false;
    const auto stmt = prepare(
        db.get(),
        "SELECT hash FROM checksums WHERE path = ?1 AND algorithm = ?2",
        target,
        algorithm
    );
    if (!stmt)
      return reportDatabaseError(db.get(), error);
    const int result = sqlite3_step(stmt.get());
    if (result == SQLITE_DONE)
      return true;
    if (result != SQLITE_ROW)
      return reportDatabaseError(db.get(), error);
    const auto* value = reinterpret_cast<const char*>(sqlite3_column_text(stmt.get(), 0));
    if (!value || !validHash(value, algorithm)) {
      g_set_error_literal(
          error,
          G_IO_ERROR,
          G_IO_ERROR_INVALID_DATA,
          "The saved checksum is invalid."
      );
      return false;
    }
    hash = value;
    return !g_cancellable_set_error_if_cancelled(cancel, error);
  }

  bool storeChecksum(
      const std::filesystem::path& database,
      const std::filesystem::path& target,
      Algorithm algorithm,
      std::string_view hash,
      GCancellable* cancel,
      GError** error
  ) {
    if (g_cancellable_set_error_if_cancelled(cancel, error))
      return false;
    std::error_code ec;
    std::filesystem::create_directories(database.parent_path(), ec);
    if (ec) {
      g_set_error(
          error,
          G_IO_ERROR,
          G_IO_ERROR_FAILED,
          "Could not create the checksum database directory: %s",
          ec.message().c_str()
      );
      return false;
    }
    auto db = open(database, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, error);
    if (!db)
      return false;
    if (sqlite3_exec(
            db.get(),
            "CREATE TABLE IF NOT EXISTS checksums (path TEXT NOT NULL, algorithm TEXT NOT NULL, "
            "hash TEXT NOT NULL, PRIMARY KEY (path, algorithm)) WITHOUT ROWID",
            nullptr,
            nullptr,
            nullptr
        )
        != SQLITE_OK)
      return reportDatabaseError(db.get(), error);
    const auto stmt = prepare(
        db.get(),
        "INSERT INTO checksums VALUES (?1, ?2, ?3) "
        "ON CONFLICT (path, algorithm) DO UPDATE SET hash = excluded.hash",
        target,
        algorithm
    );
    if (!stmt
        || sqlite3_bind_text(
               stmt.get(),
               3,
               hash.data(),
               static_cast<int>(hash.size()),
               SQLITE_TRANSIENT
           ) != SQLITE_OK)
      return reportDatabaseError(db.get(), error);
    if (g_cancellable_set_error_if_cancelled(cancel, error))
      return false;
    return sqlite3_step(stmt.get()) == SQLITE_DONE || reportDatabaseError(db.get(), error);
  }

} // namespace filemanager::checksum

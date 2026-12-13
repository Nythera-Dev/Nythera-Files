#pragma once

#include <cerrno>
#include <fcntl.h>
#include <filesystem>
#include <sys/file.h>
#include <unistd.h>
#include <utility>

namespace filemanager {
  // Use a separate inode because the data file is atomically replaced on every write.
  class RuntimeFileLock {
  public:
    RuntimeFileLock() = default;

    explicit RuntimeFileLock(std::filesystem::path path) : RuntimeFileLock(std::move(path), true) {}

    [[nodiscard]] static RuntimeFileLock acquireLockFile(std::filesystem::path path) {
      return RuntimeFileLock(std::move(path), true, true);
    }

    [[nodiscard]] static RuntimeFileLock tryAcquire(std::filesystem::path path) {
      return RuntimeFileLock(std::move(path), false);
    }

    [[nodiscard]] static RuntimeFileLock tryAcquireLockFile(std::filesystem::path path) {
      return RuntimeFileLock(std::move(path), false, true);
    }

    RuntimeFileLock(const RuntimeFileLock&) = delete;
    RuntimeFileLock& operator=(const RuntimeFileLock&) = delete;

    RuntimeFileLock(RuntimeFileLock&& other) noexcept : m_fd(std::exchange(other.m_fd, -1)) {}
    RuntimeFileLock& operator=(RuntimeFileLock&& other) noexcept {
      if (this != &other) {
        release();
        m_fd = std::exchange(other.m_fd, -1);
      }
      return *this;
    }

    ~RuntimeFileLock() { release(); }

    void release() noexcept {
      if (m_fd >= 0) {
        ::close(std::exchange(m_fd, -1));
      }
    }

    [[nodiscard]] bool locked() const noexcept { return m_fd >= 0; }
    explicit operator bool() const noexcept { return locked(); }

  private:
    RuntimeFileLock(std::filesystem::path path, bool blocking, bool exact = false) {
      if (path.empty())
        return;
      std::error_code error;
      std::filesystem::create_directories(path.parent_path(), error);
      if (error)
        return;
      if (!exact)
        path += ".lock";
      m_fd = ::open(path.c_str(), O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_RDWR, 0600);
      if (m_fd < 0)
        return;
      const int flags = blocking ? LOCK_EX : (LOCK_EX | LOCK_NB);
      int result;
      do {
        result = ::flock(m_fd, flags);
      } while (result < 0 && errno == EINTR);
      if (result != 0) {
        ::close(m_fd);
        m_fd = -1;
      }
    }

    int m_fd = -1;
  };
} // namespace filemanager

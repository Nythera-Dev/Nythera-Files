#pragma once

#include "filemanager/checksum/checksum.h"

namespace filemanager::checksum {

  [[nodiscard]] std::filesystem::path savedChecksumsPath();

  // A successful lookup with an empty result means the path and algorithm have no saved checksum.
  [[nodiscard]] bool readSavedChecksum(
      const std::filesystem::path& database,
      const std::filesystem::path& target,
      Algorithm algorithm,
      GCancellable* cancel,
      std::string& hash,
      GError** error
  );

  [[nodiscard]] bool storeChecksum(
      const std::filesystem::path& database,
      const std::filesystem::path& target,
      Algorithm algorithm,
      std::string_view hash,
      GCancellable* cancel,
      GError** error
  );

} // namespace filemanager::checksum

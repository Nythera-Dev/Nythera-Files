#pragma once

#include <filesystem>

namespace filemanager {

  [[nodiscard]] bool exportDiagnosticReport(const std::filesystem::path& path);

} // namespace filemanager

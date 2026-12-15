#pragma once

#include "config/config_merge.h"

namespace filemanager {
  [[nodiscard]] nythera::config::SourcedMergeResult loadInheritedSources();
  [[nodiscard]] std::string inheritedWallpaperPath(const toml::table& root);
} // namespace filemanager

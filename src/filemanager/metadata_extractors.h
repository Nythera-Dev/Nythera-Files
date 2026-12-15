#pragma once

#include "core/files/metadata/capabilities.h"

namespace filemanager {
  [[nodiscard]] inline const nythera::metadata::Extractors& applicationMetadataExtractors() {
    static const nythera::metadata::Extractors extractors{
        nythera::metadata::documentExtractor(),
        nythera::metadata::mediaExtractor(),
        nythera::metadata::imageExtractor(),
    };
    return extractors;
  }
} // namespace filemanager

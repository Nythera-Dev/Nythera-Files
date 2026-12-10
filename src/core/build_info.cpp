#include "core/build_info.h"

#include "nythera_about_version.h"

namespace nythera::build_info {

  std::string_view displayVersion() noexcept { return "v" NYTHERA_ABOUT_PACKAGE_VERSION; }

} // namespace nythera::build_info

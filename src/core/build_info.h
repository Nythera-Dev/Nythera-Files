#pragma once

#include <string_view>

namespace nythera::build_info {

  [[nodiscard]] std::string_view displayVersion() noexcept;

} // namespace nythera::build_info

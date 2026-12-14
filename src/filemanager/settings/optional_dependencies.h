#pragma once

#include <array>
#include <cstddef>

namespace filemanager {

  enum class OptionalDependency : std::size_t {
    SevenZip,
    VideoFilmstrip,
    Fzf,
    Ripgrep,
    RipgrepAll,
    Pandoc,
    Nmap,
    Avahi,
    Count
  };
  using OptionalDependencyStatus =
      std::array<bool, static_cast<std::size_t>(OptionalDependency::Count)>;

  [[nodiscard]] bool hasOptionalDependency(OptionalDependency dependency);
  [[nodiscard]] OptionalDependencyStatus findOptionalDependencies();

} // namespace filemanager

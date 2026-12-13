#include "filemanager/settings/optional_dependencies.h"

#include "filemanager/preview/thumbnail_provider.h"
#include "filemanager/search/fzf_search.h"
#include "filemanager/search/search_content.h"
#include "net/discovery/avahi_discovery.h"
#include "net/discovery/nmap_discovery.h"

#ifdef NYTHERA_FILES_ARCHIVES
#include "filemanager/archive/archive_backend.h"
#endif

namespace filemanager {

  bool hasOptionalDependency(OptionalDependency dependency) {
    switch (dependency) {
    case OptionalDependency::SevenZip:
#ifdef NYTHERA_FILES_ARCHIVES
      return archive_backend::sevenZipProgram().has_value();
#else
      return false;
#endif
    case OptionalDependency::VideoFilmstrip:
      return preview::hasVideoFilmstripProvider();
    case OptionalDependency::Fzf:
      return !findFzf().empty();
    case OptionalDependency::Ripgrep:
      return hasContentSearchTool("rg");
    case OptionalDependency::RipgrepAll:
      return !findContentBackends().rga.empty();
    case OptionalDependency::Pandoc:
      return hasContentSearchTool("pandoc");
    case OptionalDependency::Nmap:
      return net::discovery::isNmapAvailable();
    case OptionalDependency::Avahi:
      return net::discovery::isAvahiBrowseAvailable();
    case OptionalDependency::Count:
      return false;
    }
    return false;
  }

  OptionalDependencyStatus findOptionalDependencies() {
    OptionalDependencyStatus status{};
    for (std::size_t i = 0; i < status.size(); ++i)
      status[i] = hasOptionalDependency(static_cast<OptionalDependency>(i));
    return status;
  }

} // namespace filemanager

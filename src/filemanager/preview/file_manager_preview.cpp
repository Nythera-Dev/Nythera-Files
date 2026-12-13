#include "filemanager/app/file_manager.h"
#include "filemanager/preview/preview_options.h"
#include "filemanager/preview/thumbnail_provider.h"
#include "filemanager/search/search_content.h"
#include "filemanager/settings/settings_async.h"
#include "filemanager/settings/settings_pages.h"

#include <format>

void FileManager::applyThumbnailLimits() {
  constexpr std::size_t mib = 1024 * 1024;
  m_pickerThumbnails.setSourceFileLimit(static_cast<std::size_t>(m_settings.thumbnailMaxFileMiB()) * mib);
  m_pickerThumbnails.setFreedesktopCacheBudget(static_cast<std::size_t>(m_settings.thumbnailCacheMiB()) * mib);
}

void FileManager::setThumbnailPolicy(filemanager::ThumbnailPolicy policy) {
  if (!m_settings.setThumbnailPolicy(policy)) {
    setStatus("Could not save the thumbnail policy");
    return;
  }
  m_search.clearThumbnails();
  if (m_window.surface())
    m_window.surface()->requestLayout();
  if (auto* grid = m_workspace.activeGrid())
    grid->notifyDataChanged();
}

void FileManager::inspectThumbnailCache(bool clear) {
  const auto run = [this, clear] {
    manageCache(filemanager::FilesCache::Thumbnails, clear, [this, alive = std::weak_ptr<bool>(m_alive)](auto message) {
      const auto life = alive.lock();
      if (life && *life)
        setStatus(std::move(message));
    });
  };
  if (clear)
    showDialog(
        "Clear Thumbnail Cache", "Remove thumbnails saved by Nythera Files from the shared cache?",
        {{"Cancel", 0, filemanager::DialogChoiceStyle::Cancel}, {"Clear", 1}}, [run](int response) {
          if (response == 1)
            run();
        }
    );
  else
    run();
}

void FileManager::manageCache(filemanager::FilesCache cache, bool clear, std::function<void(std::string)> onResult) {
  using enum filemanager::FilesCache;
  const auto size = [](std::uintmax_t bytes) {
    g_autofree char* text = g_format_size_full(bytes, G_FORMAT_SIZE_IEC_UNITS);
    return std::string(text);
  };
  switch (cache) {
  case Thumbnails:
    m_pickerThumbnails.requestFreedesktopCacheDetails(clear, [clear, reply = std::move(onResult), size](auto info) {
      const auto result = std::format(
          "{} Files thumbnails · {} owned · {} shared", info.owned.thumbnails, size(info.owned.bytes),
          size(info.shared.bytes)
      );
      reply(
          (info.failures ? (clear ? "Clear incomplete. " : "Usage incomplete. ")
               : clear   ? "Cleared. "
                         : "")
          + result
      );
    });
    break;
  case Metadata:
    m_columnMetadata.requestCacheInfo(clear, [clear, reply = std::move(onResult), size](auto info) mutable {
      filemanager::postSettingsResult([clear, reply = std::move(reply), size, info] {
        const auto prefix = !info.complete ? (clear ? "Clear incomplete. " : "Usage incomplete. ")
            : clear                        ? "Cleared. "
                                           : "";
        reply(prefix + size(info.bytes) + " on disk");
      });
    });
    break;
  case Extraction:
    filemanager::runSettingsWork(
        [clear] { return filemanager::inspectExtractionCache(clear); },
        [clear, reply = std::move(onResult), size](const auto& info) {
          const auto prefix = info.error.empty() ? (clear ? "Cleared. " : "") : info.error + ". ";
          reply(prefix + size(info.bytes) + " on disk");
        }
    );
    break;
  case Count:
    break;
  }
}

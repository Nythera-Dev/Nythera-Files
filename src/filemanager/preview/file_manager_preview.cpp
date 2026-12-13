#include "filemanager/app/file_manager.h"
#include "filemanager/archive/file_archive_actions.h"
#include "filemanager/interaction/file_interaction.h"
#include "filemanager/preview/preview_options.h"
#include "filemanager/preview/thumbnail_provider.h"
#include "filemanager/search/search_content.h"
#include "filemanager/settings/inline_settings_hint.h"
#include "filemanager/settings/optional_dependencies.h"
#include "filemanager/settings/settings_async.h"
#include "filemanager/settings/settings_pages.h"
#include "ui/controls/virtual_grid_view.h"

#include <algorithm>
#include <format>

const FileEntry* FileManager::selectedPreviewEntry() {
  auto& tab = activeTab();
  if (!tab.capabilities().canGenerateThumbnails || tab.selectionCount() != 1)
    return nullptr;
  const std::filesystem::path selected(*tab.selectedPaths().begin());
  if (!selected.is_absolute())
    return nullptr;
  const auto& entries = tab.session.entries();
  if (m_workspace.activeGrid()) {
    const auto index = m_workspace.activeGrid()->selectedIndex();
    if (index && *index < entries.size() && entries[*index].absPath == selected)
      return &entries[*index];
  }
  const auto found = std::ranges::find(entries, selected, &FileEntry::absPath);
  return found == entries.end() ? nullptr : &*found;
}

void FileManager::syncSelectionDependencyHint() {
  if (!m_selectionDependencyHint)
    return;
  using filemanager::OptionalDependency;
  std::string_view message;
  if (const auto* entry = selectedPreviewEntry(); entry && !entry->isDir) {
#ifdef NYTHERA_FILES_ARCHIVES
    if (filemanager::canRouteArchive(activeTab(), *entry)
        && filemanager::archive_backend::formatFromName(entry->name) == filemanager::archive_backend::Format::SevenZip
        && !filemanager::hasOptionalDependency(OptionalDependency::SevenZip))
      message = "Encrypted 7z unavailable —";
#endif
    if (message.empty()
        && m_settings.thumbnailPolicy() != filemanager::ThumbnailPolicy::Never
        && entry->type.starts_with("video/")
        && !filemanager::hasOptionalDependency(OptionalDependency::VideoFilmstrip))
      message = "Video filmstrips unavailable —";
  }
  if (m_selectionDependencyHint->setMessage(message) && m_surface)
    m_surface->requestLayout();
}

void FileManager::setPreviewMode(filemanager::PreviewMode mode) {
  if (activeSession().browsingArchive())
    return;
  if (mode != filemanager::PreviewMode::Hidden)
    m_lastVisiblePreviewMode = mode;
  if (!m_settings.setPreviewMode(mode))
    setStatus("Could not save the preview pane setting");
  if (m_surface)
    m_surface->requestLayout();
}

void FileManager::togglePreviewPane() {
  if (activeSession().browsingArchive())
    return;
  const auto current = m_settings.previewMode();
  if (current == filemanager::PreviewMode::Hidden) {
    setPreviewMode(m_lastVisiblePreviewMode);
  } else {
    m_lastVisiblePreviewMode = current;
    setPreviewMode(filemanager::PreviewMode::Hidden);
  }
}

bool FileManager::canOpenPreviewed(const FileEntry* entry, bool with) {
  return entry && activeTab().capabilities().canLaunchApps && (!with || !entry->isDir);
}

void FileManager::openPreviewed(bool with) {
  const auto* entry = selectedPreviewEntry();
  if (!canOpenPreviewed(entry, with))
    return;
  const auto path = entry->absPath;
  if (with) {
    m_menus.setContextMenuTarget(path);
    m_launcher.openApplicationChooser(path);
  } else {
    activatePath(path);
  }
}

void FileManager::syncFilePreview(filemanager::FilePreview& preview, filemanager::PreviewMode mode, int side) {
  auto& tab = activeTab();
  const auto* entry = selectedPreviewEntry();
  preview.setActionsEnabled(canOpenPreviewed(entry, false), canOpenPreviewed(entry, true));
  std::string source;
  bool protectedCopy = false;
  const auto policy = m_settings.thumbnailPolicy();
  if (entry && mode != filemanager::PreviewMode::Hidden) {
    if (!tab.hasActiveAdminSession() || filemanager::userCanReadPath(entry->absPath)) {
      source = entry->absPath.string();
    } else if (policy != filemanager::ThumbnailPolicy::Never) {
      const auto& entries = tab.session.entries();
      const auto index = static_cast<std::size_t>(entry - entries.data());
      if (auto copy = m_protectedFiles.thumbnailPath(tab, *entry, index); copy && !copy->empty()) {
        source = std::move(*copy);
        protectedCopy = true;
      }
    }
  }
  preview.select(entry, std::move(source), protectedCopy, mode, policy, side, m_settings.displayFormat());
}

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
  m_searchThumbnails.clear();
  if (m_surface)
    m_surface->requestLayout();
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

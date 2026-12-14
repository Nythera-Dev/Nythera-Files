#include "filemanager/config/files_runtime_state.h"

#include "config/application_paths.h"
#include "filemanager/config/runtime_file_lock.h"
#include "filemanager/navigation/location_path.h"
#include "filemanager/views/file_view_zoom.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <glib.h>
#include <nlohmann/json.hpp>
#include <sstream>
#include <stdexcept>

namespace filemanager {

  namespace {
    namespace fs = std::filesystem;
    constexpr std::string_view kOwner = "files";

    float loadClampedFloat(
        const StateStore& state,
        std::string_view key,
        float defaultValue,
        float minValue,
        float maxValue
    ) {
      if (const auto stored = state.stringValue(kOwner, key)) {
        try {
          const float value = std::stof(*stored);
          if (std::isfinite(value))
            return std::clamp(value, minValue, maxValue);
        } catch (const std::exception&) {
        }
      }
      return defaultValue;
    }
  } // namespace

  FilesRuntimeState::FilesRuntimeState() : FilesRuntimeState(defaultStatePath()) {}

  FilesRuntimeState::FilesRuntimeState(fs::path runtimeStatePath)
      : m_state(std::move(runtimeStatePath)) {
    if (!prepareStateLayout())
      throw std::runtime_error("Could not prepare the Nythera Files state directory layout");
    m_state.load();
  }

  bool FilesRuntimeState::prepareStateLayout() {
    const fs::path root(FileUtils::applicationStateDir(FileUtils::Application::Files));
    if (root.empty())
      return true;
    std::error_code ec;
    bool layoutReady = true;
    for (const auto* directory : {"databases", "history", "locks", "logs"}) {
      const auto status = fs::status(root / directory, ec);
      if (ec == std::errc::no_such_file_or_directory) {
        ec.clear();
        layoutReady = false;
      } else if (ec) {
        return false;
      } else if (!fs::is_directory(status)) {
        layoutReady = false;
      }
    }
    bool hasLegacyFiles = false;
    for (const auto* name :
         {"checksums.sqlite3",
          "recent_activity.json",
          "search-history.json",
          "recent_activity.json.lock",
          "search-history.json.lock",
          "state.toml.lock",
          "wastebin.lock"}) {
      if (fs::exists(root / name, ec))
        hasLegacyFiles = true;
      else if (ec)
        return false;
    }
    const auto rootStatus = fs::status(root, ec);
    if (ec == std::errc::no_such_file_or_directory) {
      ec.clear();
      layoutReady = false;
    } else if (ec) {
      return false;
    } else if (fs::is_directory(rootStatus)) {
      for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (name.starts_with("files-") && name.ends_with(".log")) {
          hasLegacyFiles = true;
          break;
        }
      }
      if (ec)
        return false;
    } else {
      layoutReady = false;
    }
    if (layoutReady && !hasLegacyFiles)
      return true;

    for (const auto* directory : {"databases", "history", "locks", "logs"}) {
      fs::create_directories(root / directory, ec);
      if (ec)
        return false;
    }
    const auto moveIfMissing = [&](const fs::path& from, const fs::path& to) {
      ec.clear();
      if (!fs::exists(from, ec))
        return !ec;
      if (ec)
        return false;
      if (fs::exists(to, ec))
        return false;
      if (ec)
        return false;
      fs::rename(from, to, ec);
      return !ec;
    };
    for (const auto* name :
         {"recent_activity.json.lock",
          "search-history.json.lock",
          "state.toml.lock",
          "wastebin.lock"}) {
      if (!moveIfMissing(root / name, root / "locks" / name))
        return false;
    }
    const RuntimeFileLock migrationLock =
        RuntimeFileLock::acquireLockFile(root / "locks/state.toml.lock");
    if (!migrationLock)
      return false;
    for (const auto& [name, directory] : std::array<std::pair<const char*, const char*>, 3>{
             {{"checksums.sqlite3", "databases"},
              {"recent_activity.json", "history"},
              {"search-history.json", "history"}}
         }) {
      if (!moveIfMissing(root / name, root / directory / name))
        return false;
    }
    ec.clear();
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
      const auto name = it->path().filename().string();
      if (name.starts_with("files-")
          && name.ends_with(".log")
          && !moveIfMissing(it->path(), root / "logs" / name))
        return false;
    }
    return !ec;
  }

  fs::path FilesRuntimeState::defaultStatePath() {
    const auto dir = FileUtils::applicationStateDir(FileUtils::Application::Files);
    return dir.empty() ? fs::path{} : fs::path(dir) / "state.toml";
  }

  fs::path FilesRuntimeState::stateDir() const {
    if (!m_state.path().empty())
      return m_state.path().parent_path();
    const auto dir = FileUtils::applicationStateDir(FileUtils::Application::Files);
    return dir.empty() ? fs::path{} : fs::path(dir);
  }

  fs::path FilesRuntimeState::wastebinLockPath() const {
    const auto dir = stateDir();
    return dir.empty() ? fs::path{} : dir / "locks" / "wastebin";
  }

  bool FilesRuntimeState::updateRuntimeState(const std::function<bool()>& update) {
    const RuntimeFileLock lock =
        RuntimeFileLock::acquireLockFile(stateDir() / "locks" / "state.toml.lock");
    if (!lock)
      return false;
    m_state.loadReadOnly();
    return m_state.parseError().empty() && update();
  }

  namespace {
    constexpr std::string_view kFolderViews = "remembered_folder_views";
    constexpr std::string_view kNetworkDeviceLabels = "network_device_labels";
    constexpr std::string_view kNetworkGridZoom = "network_grid_zoom";
    constexpr std::string_view kNetworkListZoom = "network_list_zoom";

    toml::table readFolderView(const StateStore& state, const std::string& path) {
      const auto views = state.stringMap(kOwner, kFolderViews);
      const auto found = views.find(path);
      if (found == views.end() || found->second.empty())
        return {};
      try {
        return toml::parse(found->second);
      } catch (const toml::parse_error&) {
        return {};
      }
    }
  } // namespace

  toml::table FilesRuntimeState::loadFolderView(const fs::path& directory) const {
    if (!directory.is_absolute())
      return {};
    StateStore state(m_state.path());
    state.loadReadOnly();
    return readFolderView(state, normalizeTabPath(directory).native());
  }

  bool FilesRuntimeState::saveFolderView(const fs::path& directory, const toml::table& changes) {
    if (!directory.is_absolute() || changes.empty())
      return true;
    const auto key = normalizeTabPath(directory).native();
    return updateRuntimeState([&] {
      auto table = readFolderView(m_state, key);
      for (const auto& [field, value] : changes)
        table.insert_or_assign(field, value);
      std::ostringstream output;
      output << table;
      const auto stored = output.str();
      const std::pair<std::string_view, std::string_view> entry{key, stored};
      return m_state.setValues(kOwner, {}, kFolderViews, std::span(&entry, 1));
    });
  }

  bool FilesRuntimeState::resetFolderView(const fs::path& directory) {
    if (!directory.is_absolute())
      return true;
    const auto key = normalizeTabPath(directory).native();
    return updateRuntimeState([&] {
      if (readFolderView(m_state, key).empty())
        return true;
      const std::pair<std::string_view, std::string_view> entry{key, {}};
      return m_state.setValues(kOwner, {}, kFolderViews, std::span(&entry, 1));
    });
  }

  std::unordered_map<std::string, std::string> FilesRuntimeState::loadNetworkDeviceLabels() const {
    StateStore state(m_state.path());
    state.loadReadOnly();
    auto labels = state.stringMap(kOwner, kNetworkDeviceLabels);
    std::erase_if(labels, [](const auto& entry) { return entry.second.empty(); });
    return labels;
  }

  bool
  FilesRuntimeState::saveNetworkDeviceLabel(std::string_view deviceKey, std::string_view label) {
    if (deviceKey.empty())
      return false;
    return updateRuntimeState([&] {
      const std::pair entry{deviceKey, label};
      return m_state.setValues(kOwner, {}, kNetworkDeviceLabels, std::span(&entry, 1));
    });
  }

  float FilesRuntimeState::loadNetworkGridZoom() const {
    return loadClampedFloat(
        m_state,
        kNetworkGridZoom,
        view_zoom::kDefaultScale,
        view_zoom::kMinScale,
        view_zoom::kMaxScale
    );
  }

  float FilesRuntimeState::loadNetworkListZoom() const {
    return loadClampedFloat(
        m_state,
        kNetworkListZoom,
        view_zoom::kDefaultScale,
        view_zoom::kMinScale,
        view_zoom::kMaxScale
    );
  }

  bool FilesRuntimeState::saveNetworkGridZoom(float scale) {
    return updateRuntimeState([&] {
      return m_state.setString(kOwner, kNetworkGridZoom, std::to_string(view_zoom::clamp(scale)));
    });
  }

  bool FilesRuntimeState::saveNetworkListZoom(float scale) {
    return updateRuntimeState([&] {
      return m_state.setString(kOwner, kNetworkListZoom, std::to_string(view_zoom::clamp(scale)));
    });
  }

  float FilesRuntimeState::loadPreviewWidth() const {
    return loadClampedFloat(m_state, "preview_width", 320.0F, 208.0F, 800.0F);
  }

  bool FilesRuntimeState::savePreviewWidth(float width) {
    return updateRuntimeState([&] {
      return m_state.setString(kOwner, "preview_width", std::to_string(width));
    });
  }

  float
  FilesRuntimeState::loadSidebarWidth(float defaultWidth, float minWidth, float maxWidth) const {
    return loadClampedFloat(m_state, "sidebar_width", defaultWidth, minWidth, maxWidth);
  }

  bool FilesRuntimeState::saveSidebarWidth(float width) {
    return updateRuntimeState([&] {
      return m_state.setString(kOwner, "sidebar_width", std::to_string(width));
    });
  }

  float
  FilesRuntimeState::loadStatusHeight(float defaultHeight, float minHeight, float maxHeight) const {
    return loadClampedFloat(m_state, "status_height", defaultHeight, minHeight, maxHeight);
  }

  bool FilesRuntimeState::saveStatusHeight(float height) {
    return updateRuntimeState([&] {
      return m_state.setString(kOwner, "status_height", std::to_string(height));
    });
  }

  bool FilesRuntimeState::placesSectionExpanded(std::string_view key) const {
    return m_state.boolValue(kOwner, key).value_or(true);
  }

  bool FilesRuntimeState::setPlacesSectionExpanded(std::string_view key, bool expanded) {
    return updateRuntimeState([&] { return m_state.setBool(kOwner, key, expanded); });
  }

  std::string FilesRuntimeState::dialogSizeStateKey(std::string_view title, bool conflictDialog) {
    if (conflictDialog)
      return "conflict_dialog_size";
    std::string key = "dialog_size_";
    bool separator = false;
    for (const unsigned char character : title) {
      if ((character >= 'A' && character <= 'Z')
          || (character >= 'a' && character <= 'z')
          || (character >= '0' && character <= '9')) {
        const auto normalized =
            character >= 'A' && character <= 'Z' ? character + ('a' - 'A') : character;
        key.push_back(static_cast<char>(normalized));
        separator = false;
      } else if (!separator && key.back() != '_') {
        key.push_back('_');
        separator = true;
      }
    }
    while (!key.empty() && key.back() == '_')
      key.pop_back();
    return key;
  }

  std::optional<std::pair<std::uint32_t, std::uint32_t>> FilesRuntimeState::loadWindowSize(
      std::string_view key,
      std::uint32_t minWidth,
      std::uint32_t minHeight
  ) const {
    const auto saved = m_state.stringValue(kOwner, key);
    if (!saved)
      return std::nullopt;
    const auto separator = saved->find('x');
    if (separator == std::string::npos)
      return std::nullopt;
    std::uint32_t savedWidth = 0;
    std::uint32_t savedHeight = 0;
    const auto [widthEnd, widthError] =
        std::from_chars(saved->data(), saved->data() + separator, savedWidth);
    const auto [heightEnd, heightError] =
        std::from_chars(saved->data() + separator + 1, saved->data() + saved->size(), savedHeight);
    if (widthError == std::errc{}
        && widthEnd == saved->data() + separator
        && heightError == std::errc{}
        && heightEnd == saved->data() + saved->size()
        && savedWidth >= minWidth
        && savedHeight >= minHeight) {
      return std::pair{savedWidth, savedHeight};
    }
    return std::nullopt;
  }

  bool FilesRuntimeState::saveDialogSize(
      std::string_view key,
      std::uint32_t width,
      std::uint32_t height
  ) {
    const auto size = std::to_string(width) + "x" + std::to_string(height);
    return updateRuntimeState([&] { return m_state.setString(kOwner, key, size); });
  }

  std::optional<std::pair<std::uint32_t, std::uint32_t>> FilesRuntimeState::loadDialogSize(
      std::string_view key,
      std::uint32_t minWidth,
      std::uint32_t minHeight
  ) const {
    return loadWindowSize(key, minWidth, minHeight);
  }

  std::optional<std::uint32_t> FilesRuntimeState::loadDialogWidth(std::string_view key) const {
    const auto stored = m_state.stringValue(kOwner, key);
    if (!stored)
      return std::nullopt;
    std::uint32_t width = 0;
    const auto* const end = stored->data() + stored->size();
    const auto [parsed, error] = std::from_chars(stored->data(), end, width);
    if (error != std::errc{} || parsed != end || width == 0)
      return std::nullopt;
    return width;
  }

  bool FilesRuntimeState::saveDialogWidth(std::string_view key, std::uint32_t width) {
    return updateRuntimeState([&] {
      return m_state.setString(kOwner, key, std::to_string(width));
    });
  }

  std::optional<std::pair<std::uint32_t, std::uint32_t>>
  FilesRuntimeState::loadPropertiesSize() const {
    return loadWindowSize("properties_window_size", 440, 400);
  }

  bool FilesRuntimeState::savePropertiesSize(std::uint32_t width, std::uint32_t height) {
    return saveDialogSize("properties_window_size", width, height);
  }

  std::optional<std::pair<std::uint32_t, std::uint32_t>>
  FilesRuntimeState::loadSettingsWindowSize() const {
    return loadWindowSize("settings_window_size", 640, 420);
  }

  bool FilesRuntimeState::saveSettingsWindowSize(std::uint32_t width, std::uint32_t height) {
    return saveDialogSize("settings_window_size", width, height);
  }

  std::vector<std::string> FilesRuntimeState::loadCollapsedSettingsSections() const {
    return m_state.stringArrayValue(kOwner, "collapsed_settings_sections")
        .value_or(std::vector<std::string>{});
  }

  bool FilesRuntimeState::saveCollapsedSettingsSections(const std::vector<std::string>& sections) {
    return m_state.setStringArray(kOwner, "collapsed_settings_sections", sections);
  }

  std::optional<WindowGeometryState> FilesRuntimeState::loadMainWindowGeometry() const {
    const auto size = loadWindowSize("main_window_size", 560, 380);
    if (!size)
      return std::nullopt;
    return WindowGeometryState{
        .width = size->first,
        .height = size->second,
        .maximized = m_state.boolValue(kOwner, "main_window_maximized").value_or(false),
    };
  }

  bool FilesRuntimeState::saveMainWindowGeometry(const WindowGeometryState& geometry) {
    return updateRuntimeState([&] {
      const auto size = std::format("{}x{}", geometry.width, geometry.height);
      return m_state.setString(kOwner, "main_window_size", size)
          && m_state.setBool(kOwner, "main_window_maximized", geometry.maximized);
    });
  }

  std::optional<fs::path> FilesRuntimeState::loadLastVisitedLocation() const {
    const auto stored = m_state.stringValue(kOwner, "last_visited_location");
    if (!stored || stored->empty())
      return std::nullopt;
    fs::path p(*stored);
    return p.is_absolute() ? std::optional(p) : std::nullopt;
  }

  bool FilesRuntimeState::saveLastVisitedLocation(const fs::path& path) {
    if (path.empty() || !path.is_absolute())
      return false;
    return updateRuntimeState([&] {
      return m_state.setString(kOwner, "last_visited_location", path.string());
    });
  }

  std::optional<fs::path> FilesRuntimeState::loadLastPickerFolder() const {
    const fs::path path(m_state.stringValue(kOwner, "last_picker_folder").value_or(""));
    return path.is_absolute() ? std::optional(path) : std::nullopt;
  }

  bool FilesRuntimeState::saveLastPickerFolder(const fs::path& path) {
    if (!path.is_absolute() || !g_utf8_validate(path.c_str(), -1, nullptr))
      return false;
    return updateRuntimeState([&] {
      return m_state.setString(kOwner, "last_picker_folder", path.string());
    });
  }

  SavedTabsState FilesRuntimeState::loadLastWindowTabs() const {
    SavedTabsState result;
    const auto stored = m_state.stringValue(kOwner, "last_window_tabs");
    if (!stored || stored->empty())
      return result;
    try {
      const auto root = nlohmann::json::parse(*stored);
      if (!root.is_object())
        return result;
      if (const auto it = root.find("paths"); it != root.end() && it->is_array()) {
        for (const auto& entry : *it) {
          if (!entry.is_string())
            continue;
          const fs::path p(entry.get<std::string>());
          if (p.is_absolute())
            result.paths.push_back(p);
        }
      }
      if (const auto it = root.find("layouts"); it != root.end() && it->is_array()) {
        for (const auto& layoutEntry : *it) {
          if (!layoutEntry.is_object())
            continue;
          SavedTabLayout layout;
          layout.activeLeafIndex = layoutEntry.value("activeLeaf", std::size_t{0});
          if (const auto nodesIt = layoutEntry.find("nodes");
              nodesIt != layoutEntry.end() && nodesIt->is_array()) {
            for (const auto& nodeEntry : *nodesIt) {
              if (!nodeEntry.is_object())
                continue;
              SavedSplitNodeData node;
              if (const auto pathStr = nodeEntry.value("path", std::string{}); !pathStr.empty()) {
                const fs::path p(pathStr);
                if (p.is_absolute())
                  node.path = p;
              }
              node.orientation =
                  nodeEntry.value("orientation", std::string("horizontal")) == "vertical"
                  ? SplitOrientation::Vertical
                  : SplitOrientation::Horizontal;
              node.fraction =
                  clampSplitFraction(nodeEntry.value("fraction", kDefaultSplitFraction));
              node.first = nodeEntry.value("first", -1);
              node.second = nodeEntry.value("second", -1);
              layout.nodes.push_back(std::move(node));
            }
          }
          result.layouts.push_back(std::move(layout));
        }
      }
      result.activeIndex = root.value("active", std::size_t{0});
      if (!result.paths.empty() && result.activeIndex >= result.paths.size())
        result.activeIndex = 0;
    } catch (const std::exception&) {
    }
    return result;
  }

  bool FilesRuntimeState::saveLastWindowTabs(const SavedTabsState& tabs) {
    try {
      nlohmann::json pathsJson = nlohmann::json::array();
      for (const auto& p : tabs.paths) {
        if (!p.empty() && p.is_absolute())
          pathsJson.push_back(p.string());
      }
      nlohmann::json layoutsJson = nlohmann::json::array();
      for (const auto& layout : tabs.layouts) {
        nlohmann::json nodesJson = nlohmann::json::array();
        for (const auto& node : layout.nodes) {
          nodesJson.push_back({
              {"path", node.path.string()},
              {"orientation",
               node.orientation == SplitOrientation::Vertical ? "vertical" : "horizontal"},
              {"fraction", node.fraction},
              {"first", node.first},
              {"second", node.second},
          });
        }
        layoutsJson.push_back({
            {"activeLeaf", layout.activeLeafIndex},
            {"nodes", std::move(nodesJson)},
        });
      }
      const nlohmann::json root = {
          {"paths", std::move(pathsJson)},
          {"layouts", std::move(layoutsJson)},
          {"active", tabs.activeIndex},
      };
      return updateRuntimeState([&] {
        return m_state.setString(kOwner, "last_window_tabs", root.dump());
      });
    } catch (const std::exception&) {
      return false;
    }
  }

  std::optional<WastebinAutoCleanupRecord>
  FilesRuntimeState::loadWastebinAutoCleanupRecord(bool reloadFromDisk) {
    if (reloadFromDisk)
      m_state.loadReadOnly();
    const auto stored = m_state.stringValue(kOwner, "wastebin_last_auto_cleanup");
    if (!stored || stored->empty())
      return std::nullopt;
    std::int64_t value = 0;
    const auto [end, error] =
        std::from_chars(stored->data(), stored->data() + stored->size(), value);
    if (error != std::errc{} || end != stored->data() + stored->size() || value < 0)
      return std::nullopt;
    const auto policy = m_state.stringValue(kOwner, "wastebin_last_auto_cleanup_policy");
    return WastebinAutoCleanupRecord{
        .timestampSec = value,
        .policyToken = policy.value_or(std::string{}),
    };
  }

  bool FilesRuntimeState::saveWastebinAutoCleanupRecord(const WastebinAutoCleanupRecord& record) {
    return updateRuntimeState([&] {
      return m_state.setString(
                 kOwner,
                 "wastebin_last_auto_cleanup",
                 std::to_string(record.timestampSec)
             )
          && m_state.setString(kOwner, "wastebin_last_auto_cleanup_policy", record.policyToken);
    });
  }

  bool FilesRuntimeState::clearWastebinAutoCleanupPolicyToken() {
    return updateRuntimeState([&] {
      return m_state.setString(kOwner, "wastebin_last_auto_cleanup_policy", "");
    });
  }

  std::optional<std::int64_t> FilesRuntimeState::loadWastebinLastAutoCleanup(bool reloadFromDisk) {
    const auto record = loadWastebinAutoCleanupRecord(reloadFromDisk);
    return record ? std::optional<std::int64_t>{record->timestampSec} : std::nullopt;
  }

  bool FilesRuntimeState::saveWastebinLastAutoCleanup(std::int64_t unixSec) {
    return updateRuntimeState([&] {
      return m_state.setString(kOwner, "wastebin_last_auto_cleanup", std::to_string(unixSec));
    });
  }

} // namespace filemanager

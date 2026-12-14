#pragma once

#include "config/config_sources.h"
#include "filemanager/config/file_manager_settings.h"

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

namespace filemanager {

  enum class SettingsCategory : std::uint8_t {
    General,
    Appearance,
    Navigation,
    FilesAndFolders,
    FilePicker,
    Search,
    Integrations,
    Customisation,
    Shortcuts,
    Advanced,
    MaintenanceAndDiagnostics,
  };

  struct SettingsCategoryDescriptor {
    SettingsCategory category;
    std::string_view id;
    std::string_view label;
    std::string_view glyph;
  };

  inline constexpr std::array<SettingsCategoryDescriptor, 11> kSettingsCategories{{
      {SettingsCategory::General, "general", "General", "settings"},
      {SettingsCategory::Appearance, "appearance", "Appearance", "palette"},
      {SettingsCategory::Navigation, "navigation", "Navigation", "compass"},
      {SettingsCategory::FilesAndFolders, "files_and_folders", "Files & Folders", "folder"},
      {SettingsCategory::FilePicker, "file_picker", "File Picker", "folder-open"},
      {SettingsCategory::Search, "search", "Search", "search"},
      {SettingsCategory::Integrations, "integrations", "Integrations", "plug"},
      {SettingsCategory::Customisation, "customisation", "Customisation", "wand"},
      {SettingsCategory::Shortcuts, "shortcuts", "Shortcuts", "keyboard"},
      {SettingsCategory::Advanced, "advanced", "Advanced", "adjustments"},
      {SettingsCategory::MaintenanceAndDiagnostics, "maintenance", "Maintenance", "stethoscope"},
  }};

  [[nodiscard]] inline const SettingsCategoryDescriptor&
  categoryDescriptor(SettingsCategory category) noexcept {
    const auto index = static_cast<std::size_t>(category);
    return index < kSettingsCategories.size() ? kSettingsCategories[index]
                                              : kSettingsCategories.front();
  }

  [[nodiscard]] inline std::vector<nythera::config::ConfigKeyPath>
  categoryPreferenceKeys(SettingsCategory category) {
    return filesConfigSchema().keysForCategory(categoryDescriptor(category).id, false);
  }

  // Returns the preference keys managed by the Settings interface (explicitly
  // excluding saved_places, place_order, hidden_mounts, and runtime state).
  [[nodiscard]] inline std::vector<nythera::config::ConfigKeyPath>
  categoryResettableKeys(SettingsCategory category) {
    return filesConfigSchema().keysForCategory(categoryDescriptor(category).id, true);
  }

  [[nodiscard]] inline std::vector<nythera::config::ConfigKeyPath> allResettablePreferenceKeys() {
    return filesConfigSchema().allResettableKeys();
  }

} // namespace filemanager

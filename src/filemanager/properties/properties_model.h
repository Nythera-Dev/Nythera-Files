#pragma once

#include "filemanager/directory/file_entry_info.h"
#include "filemanager/directory/folder_size.h"
#include "filemanager/properties/property_operations.h"

#include <cstdint>
#include <filesystem>
#include <gio/gio.h>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

class FileManagerTestAccess;
class PropertiesWindow;

namespace filemanager {
  class BrowserTab;
  class FileManagerSettings;
  struct Place;

  enum class PropertySectionId {
    None,
    Identity,
    Selection,
    SizeAndStorage,
    Timestamps,
    Ownership,
    SpecialPermissions,
    Technical,
    Filesystem,
    OtherMetadata,
  };

  enum class PropertyRowId {
    None,
    Name,
    Location,
    FullPath,
    LinkTarget,
    OpenWith,
    Size,
    FolderSize,
    LinkSize,
    TotalSize,
    SizeOnDisk,
    Contents,
    ScanDetails,
    Owner,
    Group,
    FilesystemType,
    MountPoint,
    Capacity,
    FreeSpace,
    CustomMetadata,
  };

  struct PropertyRow {
    PropertyRowId id = PropertyRowId::None;
    std::string label;
    std::string value;
  };

  struct PropertySection {
    PropertySectionId id = PropertySectionId::None;
    std::string title;
    std::vector<PropertyRow> rows;
  };

  struct SelectionPermissionItem {
    std::filesystem::path path;
    std::uint64_t device = 0;
    std::uint64_t inode = 0;
    std::uint32_t mode = 0;
    bool directory = false;
    bool supported = false;
    std::uint32_t owner = 0;
    std::uint32_t group = 0;
    bool applied = false;
  };

  class PropertiesModel {
  public:
    void resetForTarget(
        const std::filesystem::path& path,
        const Place* volume,
        const BrowserTab* adminTab,
        const std::optional<std::pair<std::uint32_t, std::uint32_t>>& savedSize
    );

    void applyQueryResult(
        GFileInfo* info,
        const std::string& error,
        bool refreshing,
        bool hasAdminSession,
        const FileManagerSettings& settings,
        bool& outReplaced
    );
    void applyChoices(
        PropertyAccounts accounts,
        std::vector<std::shared_ptr<GAppInfo>> apps,
        std::shared_ptr<GAppInfo> current
    );
    void
    applyFilesystemInfo(GFileInfo* info, const FileManagerSettings& settings, bool& outReadOnly);
    void syncFilesystemSections();
    void updateFolderSizeRows(
        bool scanning,
        bool complete,
        const FolderSizeResult& result,
        const FileManagerSettings& settings
    );
    void applyAdminSelectionSummary(const FolderSizeResult& result, bool hasActiveAdminTab);
    [[nodiscard]] bool permissionsPending() const;
    bool refreshDisplayFormatting(
        bool folderComplete,
        const FolderSizeResult& result,
        const FileManagerSettings& settings
    );
    void clearCachedDisplayValues();

    [[nodiscard]] std::string
    formatSizeText(std::uint64_t bytes, const FileManagerSettings& settings) const;
    [[nodiscard]] std::string
    formatTimeText(std::uint64_t seconds, const FileManagerSettings& settings) const;

    static void mergeSelectionScan(
        FolderSizeResult& target,
        const FolderSizeResult& source,
        const std::filesystem::path& root
    );
    static std::string specialPermissionsText(std::uint32_t mode);
    static GFile* fileForPath(const std::filesystem::path& path);

  private:
    friend class ::PropertiesWindow;
    friend class PropertiesSessionController;
    friend class PropertiesTabBuilder;
    friend class ::FileManagerTestAccess;

    std::filesystem::path m_path;
    bool m_volumeOnly = false;
    bool m_multipleSelection = false;
    std::vector<std::filesystem::path> m_selectionPaths;
    std::vector<SelectionPermissionItem> m_selectionPermissionItems;
    std::uint64_t m_selectionRegularFiles = 0;
    std::uint64_t m_selectionFolders = 0;
    std::uint64_t m_selectionBytes = 0;
    std::uint64_t m_selectionAllocatedBytes = 0;
    bool m_selectionAllocatedAvailable = true;
    bool m_selectionSameFilesystem = false;
    std::uint64_t m_selectionFilesystemDevice = 0;
    bool m_selectionFilesystemQueryStarted = false;

    std::string m_nameDraft;
    std::string m_applySummary;
    bool m_itemAvailable = false;
    bool m_mountTarget = false;
    PropertyAccounts m_accounts;
    std::vector<std::shared_ptr<GAppInfo>> m_applications;
    std::shared_ptr<GAppInfo> m_defaultApplication;
    std::shared_ptr<GAppInfo> m_pendingApplication;
    std::string m_mime;
    std::string m_pendingOwner;
    std::string m_pendingGroup;
    std::string m_renameError;
    std::string m_applicationError;
    std::string m_permissionError;
    std::uint32_t m_uid = 0;
    std::uint32_t m_gid = 0;
    bool m_recursive = false;
    std::uint32_t m_selectionTouchedMode = 0;
    bool m_retainPending = false;
    std::set<std::string> m_expandedMetadata;
    bool m_folderDetailsExpanded = false;
    std::optional<FileEntry> m_metadataEntry;
    std::vector<std::string> m_iconNames;
    std::string m_displayName;
    std::string m_permissionMessage;
    std::uint32_t m_originalMode = 0;
    std::uint32_t m_editedMode = 0;
    std::uint64_t m_inode = 0;
    std::uint32_t m_device = 0;
    bool m_permissionEditable = false;
    bool m_modeAvailable = false;
    float m_capacity = -1.0F;
    std::vector<PropertySection> m_general;
    std::vector<PropertySection> m_permissions;
    std::vector<PropertySection> m_details;
    PropertySection m_filesystem{PropertySectionId::Filesystem, "Filesystem", {}};
    std::string m_filesystemId;
    bool m_loading = true;
    bool m_directory = false;
    bool m_symlink = false;
    bool m_symlinkToDirectory = false;
    std::uint32_t m_preferredWidth = 500;
    std::uint32_t m_preferredHeight = 620;
    std::optional<std::uint64_t> m_createdTimeSec;
    std::optional<std::uint64_t> m_modifiedTimeSec;
    std::optional<std::uint64_t> m_accessedTimeSec;
    std::optional<std::uint64_t> m_rawLinkSize;
    std::optional<std::uint64_t> m_rawFileSize;
    std::optional<std::uint64_t> m_rawSizeOnDisk;
    std::optional<std::uint64_t> m_rawFsFree;
    std::optional<std::uint64_t> m_rawFsTotal;
  };
} // namespace filemanager

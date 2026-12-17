#include "filemanager/properties/properties_model.h"

#include "core/files/file_display_format.h"
#include "filemanager/config/file_manager_settings.h"
#include "filemanager/places/places_model.h"
#include "filemanager/properties/property_metadata.h"
#include "filemanager/properties/property_scan_presentation.h"
#include "filemanager/ui/byte_size_format.h"
#include "filemanager/workspace/browser_tab.h"

#include <algorithm>
#include <iomanip>
#include <limits>
#include <ranges>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

namespace filemanager {
  namespace {
    std::string groupedNumber(std::uint64_t value) { return propertyScanCountText(value); }

    std::string formatCapacityText(
        std::uint64_t used,
        std::uint64_t total,
        nythera::files::SizeUnitFormat units
    ) {
      std::ostringstream capacity;
      capacity
          << formatFixedByteSize(used, units)
          << " / "
          << formatFixedByteSize(total, units)
          << " used";
      if (total)
        capacity
            << " ("
            << std::fixed
            << std::setprecision(1)
            << static_cast<double>(used) / static_cast<double>(total) * 100.0
            << "%)";
      return capacity.str();
    }
  } // namespace

  std::string PropertiesModel::specialPermissionsText(std::uint32_t mode) {
    std::string bits;
    if (mode & 04000)
      bits += "Setuid  ";
    if (mode & 02000)
      bits += "Setgid  ";
    if (mode & 01000)
      bits += "Sticky";
    return bits.empty() ? "None" : bits;
  }

  GFile* PropertiesModel::fileForPath(const std::filesystem::path& path) {
    const auto text = path.string();
    return text.starts_with("trash:/") ? g_file_new_for_uri(text.c_str())
                                       : g_file_new_for_path(text.c_str());
  }

  void PropertiesModel::mergeSelectionScan(
      FolderSizeResult& target,
      const FolderSizeResult& source,
      const std::filesystem::path& root
  ) {
    const auto add = [&](std::uint64_t& value, std::uint64_t amount) {
      if (amount > std::numeric_limits<std::uint64_t>::max() - value) {
        ++target.errors;
        if (target.reason.empty())
          target.reason = "The combined selection total exceeds the supported range.";
      } else
        value += amount;
    };
    add(target.bytes, source.bytes);
    add(target.allocatedBytes, source.allocatedBytes);
    add(target.files, source.files);
    add(target.folders, source.folders);
    add(target.links, source.links);
    add(target.other, source.other);
    add(target.errors, source.errors);
    add(target.excludedMounts, source.excludedMounts);
    add(target.permissionErrors, source.permissionErrors);
    add(target.vanishedEntries, source.vanishedEntries);
    add(target.ioErrors, source.ioErrors);
    add(target.unreadableDirectories, source.unreadableDirectories);
    target.failed = target.failed || source.failed;
    target.cancelled = target.cancelled || source.cancelled;
    target.allocatedSizeAvailable = target.allocatedSizeAvailable && source.allocatedSizeAvailable;
    if (target.reason.empty())
      target.reason = source.reason;
    for (auto diagnostic : source.diagnostics) {
      if (target.diagnostics.size() >= 16)
        break;
      diagnostic.path = root.string() + (diagnostic.path.empty() ? "" : "/" + diagnostic.path);
      target.diagnostics.push_back(std::move(diagnostic));
    }
  }

  void PropertiesModel::resetForTarget(
      const std::filesystem::path& path,
      const Place* volume,
      const BrowserTab* adminTab,
      const std::optional<std::pair<std::uint32_t, std::uint32_t>>& savedSize
  ) {
    m_volumeOnly = volume != nullptr;
    m_multipleSelection = m_selectionPaths.size() > 1;
    m_path = path;
    m_nameDraft = path.filename().string();
    m_itemAvailable = false;
    m_mountTarget = false;
    m_applySummary.clear();
    m_general.clear();
    clearCachedDisplayValues();
    m_permissions.clear();
    m_details.clear();
    m_filesystem = {PropertySectionId::Filesystem, "Filesystem", {}};
    m_filesystemId.clear();
    m_loading = true;
    m_directory = false;
    m_symlink = false;
    m_symlinkToDirectory = false;
    m_preferredWidth = 500;
    m_preferredHeight = 620;
    m_permissionEditable = false;
    m_modeAvailable = false;
    m_selectionPermissionItems.clear();
    m_selectionRegularFiles = 0;
    m_selectionFolders = 0;
    m_selectionBytes = 0;
    m_selectionAllocatedBytes = 0;
    m_selectionAllocatedAvailable = true;
    m_selectionSameFilesystem = false;
    m_selectionFilesystemDevice = 0;
    m_selectionFilesystemQueryStarted = false;
    m_selectionTouchedMode = 0;
    m_renameError.clear();
    m_applicationError.clear();
    m_permissionError.clear();
    m_mime.clear();
    m_pendingOwner.clear();
    m_pendingGroup.clear();
    m_pendingApplication.reset();
    m_defaultApplication.reset();
    m_applications.clear();
    m_accounts = {};
    m_recursive = false;
    m_retainPending = false;
    m_expandedMetadata.clear();
    m_folderDetailsExpanded = false;
    m_originalMode = m_editedMode = 0;
    m_permissionMessage.clear();
    m_capacity = -1.0F;
    m_iconNames = {"text-x-generic"};
    m_displayName = m_multipleSelection
        ? std::to_string(m_selectionPaths.size()) + " items selected"
        : path.filename().empty() ? path.string()
                                  : path.filename().string();
    if (savedSize) {
      m_preferredWidth = savedSize->first;
      m_preferredHeight = savedSize->second;
    }
    if (volume) {
      m_loading = false;
      m_displayName = volume->label;
      m_iconNames = volume->iconNames;
      PropertySection identity{
          PropertySectionId::Identity,
          "Identity",
          {{PropertyRowId::Name, "Name", volume->label},
           {PropertyRowId::None, "State", "Unmounted"}}
      };
      if (!volume->details.empty())
        identity.rows.push_back({PropertyRowId::None, "Description", volume->details});
      m_general.push_back(std::move(identity));
      PropertySection metadata{PropertySectionId::OtherMetadata, "Volume", {}};
      if (!volume->filesystemType.empty())
        metadata.rows.push_back(
            {PropertyRowId::FilesystemType, "Filesystem type", volume->filesystemType}
        );
      if (!volume->mountSource.empty())
        metadata.rows.push_back({PropertyRowId::CustomMetadata, "Source", volume->mountSource});
      if (volume->volume) {
        for (const auto& [label, kind] :
             {std::pair{"UUID", G_VOLUME_IDENTIFIER_KIND_UUID},
              std::pair{"Device", G_VOLUME_IDENTIFIER_KIND_UNIX_DEVICE}}) {
          gchar* value = g_volume_get_identifier(volume->volume.get(), kind);
          if (value && *value)
            metadata.rows.push_back({PropertyRowId::CustomMetadata, label, value});
          g_free(value);
        }
      }
      if (!metadata.rows.empty())
        m_details.push_back(std::move(metadata));
    } else if (m_multipleSelection) {
      const auto commonParent = m_selectionPaths.front().parent_path();
      bool sameParent = true;
      bool sameFilesystem = true;
      bool allPermissionsAvailable = true;
      bool allPermissionEditable = true;
      bool firstIdentity = true;
      uid_t commonOwner = 0;
      gid_t commonGroup = 0;
      dev_t commonDevice = 0;
      std::uint32_t anyMode = 0;
      std::uint32_t commonMode = 07777U;
      for (const auto& selected : m_selectionPaths) {
        sameParent = sameParent && selected.parent_path() == commonParent;
        struct stat info{};
        if (lstat(selected.c_str(), &info) != 0) {
          allPermissionsAvailable = false;
          allPermissionEditable = false;
          SelectionPermissionItem item{.path = selected};
          bool foundPrivilegedIdentity = false;
          if (adminTab && adminTab->hasActiveAdminSession()) {
            const auto found =
                std::ranges::find(adminTab->session.entries(), selected, &FileEntry::absPath);
            if (found != adminTab->session.entries().end() && found->hasIdentity) {
              item.device = found->device;
              item.inode = found->inode;
              item.directory = found->isDir;
              item.supported = false;
              foundPrivilegedIdentity = true;
              if (item.directory)
                ++m_selectionFolders;
              else
                ++m_selectionRegularFiles;
              if (firstIdentity) {
                commonDevice = static_cast<dev_t>(found->device);
                firstIdentity = false;
                sameFilesystem = true;
              } else
                sameFilesystem = sameFilesystem && found->device == commonDevice;
            }
          }
          if (!foundPrivilegedIdentity)
            sameFilesystem = false;
          m_selectionPermissionItems.push_back(std::move(item));
          continue;
        }
        if (firstIdentity) {
          commonDevice = info.st_dev;
          commonOwner = info.st_uid;
          commonGroup = info.st_gid;
          firstIdentity = false;
        } else {
          sameFilesystem = sameFilesystem && info.st_dev == commonDevice;
          if (commonOwner != info.st_uid)
            commonOwner = static_cast<uid_t>(-1);
          if (commonGroup != info.st_gid)
            commonGroup = static_cast<gid_t>(-1);
        }
        const bool directory = S_ISDIR(info.st_mode);
        if (directory)
          ++m_selectionFolders;
        else
          ++m_selectionRegularFiles;
        const bool supported = directory || S_ISREG(info.st_mode);
        allPermissionsAvailable = allPermissionsAvailable && supported;
        allPermissionEditable =
            allPermissionEditable && supported && (geteuid() == 0 || geteuid() == info.st_uid);
        anyMode |= static_cast<std::uint32_t>(info.st_mode & 07777U);
        commonMode &= static_cast<std::uint32_t>(info.st_mode & 07777U);
        m_selectionPermissionItems.push_back(
            {selected,
             static_cast<std::uint64_t>(info.st_dev),
             static_cast<std::uint64_t>(info.st_ino),
             static_cast<std::uint32_t>(info.st_mode & 07777U),
             directory,
             directory || S_ISREG(info.st_mode),
             static_cast<std::uint32_t>(info.st_uid),
             static_cast<std::uint32_t>(info.st_gid)}
        );
      }
      m_selectionSameFilesystem = !firstIdentity && sameFilesystem;
      m_selectionFilesystemDevice = static_cast<std::uint64_t>(commonDevice);
      m_directory = m_selectionFolders > 0;
      m_modeAvailable =
          allPermissionsAvailable && m_selectionPermissionItems.size() == m_selectionPaths.size();
      m_permissionEditable = m_modeAvailable && allPermissionEditable;
      m_originalMode = m_editedMode = anyMode;
      m_permissions = {
          {PropertySectionId::Ownership,
           "Ownership",
           {{PropertyRowId::Owner,
             "Owner",
             commonOwner == static_cast<uid_t>(-1) ? "Mixed"
                                                   : "UID " + std::to_string(commonOwner)},
            {PropertyRowId::Group,
             "Group",
             commonGroup == static_cast<gid_t>(-1) ? "Mixed"
                                                   : "GID " + std::to_string(commonGroup)}}}
      };
      if (m_modeAvailable) {
        const bool mixedSpecial = ((anyMode ^ commonMode) & 07000U) != 0;
        m_permissions.push_back(
            {PropertySectionId::SpecialPermissions,
             "Special permissions",
             {{PropertyRowId::None,
               "Bits",
               mixedSpecial ? "Mixed" : specialPermissionsText(commonMode)}}}
        );
      }
      m_permissionMessage = m_permissionEditable
          ? "Permission changes apply to every selected item. Mixed bits appear checked when any "
            "selected item has "
            "them; "
            "toggling a bit applies that value to all selected items."
          : "Permission changes are unavailable because one or more selected items cannot be "
            "safely edited.";
      m_general.push_back(
          {PropertySectionId::Selection,
           "Selection",
           {{PropertyRowId::None, "Items", std::to_string(m_selectionPaths.size())},
            {PropertyRowId::None, "Files", std::to_string(m_selectionRegularFiles)},
            {PropertyRowId::None, "Folders", std::to_string(m_selectionFolders)},
            {PropertyRowId::Location,
             "Location",
             sameParent ? commonParent.string() : "Multiple locations"}}}
      );
      m_general.push_back(
          {PropertySectionId::SizeAndStorage,
           "Size and storage",
           {{PropertyRowId::TotalSize, "Total size", "Calculating…"},
            {PropertyRowId::SizeOnDisk, "Size on disk", "Calculating…"},
            {PropertyRowId::Contents, "Contents", "Calculating…"}}}
      );
      m_selectionAllocatedAvailable = m_selectionSameFilesystem;
      m_loading = false;
      // Reserve room for the storage rows that arrive after the filesystem query.
      m_preferredHeight = m_selectionSameFilesystem ? 560 : 450;
    }
  }

  void PropertiesModel::applyQueryResult(
      GFileInfo* info,
      const std::string& error,
      bool refreshing,
      bool hasAdminSession,
      const FileManagerSettings& settings,
      bool& outReplaced
  ) {
    m_loading = false;
    m_symlink = false;
    m_symlinkToDirectory = false;
    outReplaced = info
        && refreshing
        && (g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_UNIX_INODE) != m_inode
            || g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_DEVICE) != m_device);
    m_itemAvailable = info && !outReplaced;
    m_metadataEntry.reset();
    if (m_itemAvailable
        && !hasAdminSession
        && g_file_info_get_file_type(info) == G_FILE_TYPE_REGULAR)
      m_metadataEntry = makeFileEntry(info, m_path);

    if (!info || outReplaced) {
      m_permissionEditable = false;
      m_mountTarget = false;
      m_filesystem.rows.clear();
      m_capacity = -1.0F;
      m_modeAvailable = false;
      m_permissions.clear();
      m_details.clear();
      m_general = {
          {PropertySectionId::None,
           "Item status",
           {{PropertyRowId::None, "State", "Unavailable"},
            {PropertyRowId::None,
             "Reason",
             outReplaced ? "The item was replaced. Reopen Properties." : error}}}
      };
      syncFilesystemSections();
      return;
    }

    const auto* const name = g_file_info_get_display_name(info);
    if (name)
      m_displayName = name;
    const bool link = g_file_info_get_is_symlink(info);
    m_symlink = link;
    if (!link)
      m_symlinkToDirectory = false;
    const auto type = g_file_info_get_file_type(info);
    m_directory = type == G_FILE_TYPE_DIRECTORY;
    PropertySection identity{PropertySectionId::Identity, "Identity", {}};
    const auto namePresentation = propertyNamePresentation(
        m_path == m_path.root_path(),
        name ? name : m_path.filename().string()
    );
    identity.rows.push_back({PropertyRowId::Name, "Name", namePresentation.text});
    identity.rows.push_back({PropertyRowId::None, "Type", propertyTypeDescription(info)});
    identity.rows.push_back({PropertyRowId::Location, "Location", m_path.parent_path().string()});
    identity.rows.push_back({PropertyRowId::FullPath, "Full path", m_path.string()});
    if (link) {
      const auto* const target = g_file_info_get_symlink_target(info);
      if (target) {
        const std::filesystem::path targetPath(target);
        identity.rows.push_back(
            {PropertyRowId::LinkTarget,
             "Link target",
             (targetPath.is_absolute() ? targetPath : m_path.parent_path() / targetPath)
                 .lexically_normal()
                 .string()}
        );
      }
    }
    const auto* const mime = g_file_info_get_content_type(info);
    m_mime = mime && !link ? mime : "";
    if (!m_mime.empty())
      identity.rows.push_back({PropertyRowId::OpenWith, "Open with", "Loading applications…"});
    m_general = {std::move(identity)};

    PropertySection size{PropertySectionId::SizeAndStorage, "Size and storage", {}};
    if (link) {
      if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_SIZE))
        m_rawLinkSize = g_file_info_get_size(info);
      size.rows.push_back(
          {PropertyRowId::LinkSize,
           "Link size",
           m_rawLinkSize ? formatSizeText(*m_rawLinkSize, settings) : "Unavailable"}
      );
    } else if (
        type != G_FILE_TYPE_DIRECTORY
        && g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_SIZE)
    ) {
      m_rawFileSize = g_file_info_get_size(info);
      size.rows.push_back({PropertyRowId::Size, "Size", formatSizeText(*m_rawFileSize, settings)});
      if (!link && g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_UNIX_BLOCKS)) {
        m_rawSizeOnDisk =
            g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_UNIX_BLOCKS) * 512ULL;
        size.rows.push_back(
            {PropertyRowId::SizeOnDisk, "Size on disk", formatSizeText(*m_rawSizeOnDisk, settings)}
        );
      }
    } else if (type == G_FILE_TYPE_DIRECTORY) {
      size.rows.push_back({PropertyRowId::FolderSize, "Folder size", "Calculating…"});
    }
    m_general.push_back(std::move(size));

    PropertySection timestamps{PropertySectionId::Timestamps, "Timestamps", {}};
    if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_TIME_CREATED)) {
      m_createdTimeSec = g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_TIME_CREATED);
      timestamps.rows.push_back(
          {PropertyRowId::None, "Created", formatTimeText(*m_createdTimeSec, settings)}
      );
    }
    if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_TIME_MODIFIED)) {
      m_modifiedTimeSec = g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_TIME_MODIFIED);
      timestamps.rows.push_back(
          {PropertyRowId::None, "Modified", formatTimeText(*m_modifiedTimeSec, settings)}
      );
    }
    if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_TIME_ACCESS)) {
      m_accessedTimeSec = g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_TIME_ACCESS);
      timestamps.rows.push_back(
          {PropertyRowId::None, "Last accessed", formatTimeText(*m_accessedTimeSec, settings)}
      );
    }
    if (!timestamps.rows.empty())
      m_general.push_back(std::move(timestamps));

    const bool hasUid = g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_UNIX_UID);
    const bool hasGid = g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_UNIX_GID);
    const bool hasMode = g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_UNIX_MODE);
    m_modeAvailable = hasMode;
    const auto mode = g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_MODE);
    const auto uid = g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_UID);
    const auto gid = g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_GID);
    m_uid = uid;
    m_gid = gid;
    if (!m_retainPending) {
      m_pendingOwner.clear();
      m_pendingGroup.clear();
    } else {
      for (const auto& account : m_accounts.users)
        if (account.name == m_pendingOwner && account.id == uid)
          m_pendingOwner.clear();
      for (const auto& account : m_accounts.groups)
        if (account.name == m_pendingGroup && account.id == gid)
          m_pendingGroup.clear();
    }
    const auto pendingMask = (m_originalMode ^ m_editedMode) & 0777U;
    const auto desired = m_editedMode;
    m_originalMode = mode;
    m_editedMode = m_retainPending ? (mode & ~pendingMask) | (desired & pendingMask) : mode;
    m_retainPending = false;
    m_inode = g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_UNIX_INODE);
    m_device = g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_DEVICE);
    m_permissionEditable = hasMode
        && hasUid
        && !link
        && m_path.is_absolute()
        && (type == G_FILE_TYPE_REGULAR || type == G_FILE_TYPE_DIRECTORY)
        && g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_UNIX_INODE)
        && g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_UNIX_DEVICE);
    const auto* ownerName = g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_OWNER_USER);
    const auto* groupName = g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_OWNER_GROUP);
    m_permissions = {
        {PropertySectionId::Ownership,
         "Ownership",
         {{PropertyRowId::Owner,
           "Owner",
           hasUid ? std::string(ownerName ? ownerName : "Unknown")
                   + " (UID "
                   + std::to_string(uid)
                   + ")"
                  : "Unavailable"},
          {PropertyRowId::Group,
           "Group",
           hasGid ? std::string(groupName ? groupName : "Unknown")
                   + " (GID "
                   + std::to_string(gid)
                   + ")"
                  : "Unavailable"}}}
    };
    m_permissionMessage = m_permissionEditable ? ""
        : link ? "Link permissions are read-only; the target is never changed."
               : "Permissions are read-only for this item or current process.";
    if (hasMode) {
      PropertySection special{PropertySectionId::SpecialPermissions, "Special permissions", {}};
      special.rows.push_back({PropertyRowId::None, "Bits", specialPermissionsText(mode)});
      m_permissions.push_back(std::move(special));
    }

    PropertySection technical{PropertySectionId::Technical, "File information", {}};
    if (mime)
      technical.rows.push_back({PropertyRowId::CustomMetadata, "MIME type", mime});
    const auto extension = propertyFilenameSuffix(m_path, m_directory);
    if (!extension.empty() && type != G_FILE_TYPE_DIRECTORY)
      technical.rows.push_back({PropertyRowId::CustomMetadata, "Filename suffix", extension});
    if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_UNIX_INODE))
      technical.rows.push_back(
          {PropertyRowId::CustomMetadata,
           "Inode",
           std::to_string(g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_UNIX_INODE))}
      );
    if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_UNIX_DEVICE))
      technical.rows.push_back(
          {PropertyRowId::CustomMetadata,
           "Device ID",
           std::to_string(g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_DEVICE))}
      );
    if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_UNIX_NLINK))
      technical.rows.push_back(
          {PropertyRowId::CustomMetadata,
           "Hard links",
           std::to_string(g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_UNIX_NLINK))}
      );
    if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_IS_HIDDEN))
      technical.rows.push_back(
          {PropertyRowId::CustomMetadata, "Hidden", g_file_info_get_is_hidden(info) ? "Yes" : "No"}
      );
    if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_IS_BACKUP))
      technical.rows.push_back(
          {PropertyRowId::CustomMetadata,
           "Backup file",
           g_file_info_get_is_backup(info) ? "Yes" : "No"}
      );
    if (link)
      technical.rows.push_back(
          {PropertyRowId::CustomMetadata,
           "Link metadata",
           "Metadata describes the link itself; its target was not followed"}
      );
    if (const auto* id = g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_ID_FILESYSTEM))
      m_filesystemId = id;
    m_details = {std::move(technical)};
    {
      std::vector<std::string> iconNames;
      GIcon* icon = g_file_info_get_icon(info);
      if (icon && G_IS_EMBLEMED_ICON(icon))
        icon = g_emblemed_icon_get_icon(G_EMBLEMED_ICON(icon));
      if (icon && G_IS_THEMED_ICON(icon)) {
        const gchar* const* names = g_themed_icon_get_names(G_THEMED_ICON(icon));
        for (const auto* iconName = names; iconName && *iconName; ++iconName)
          iconNames.emplace_back(*iconName);
      }
      if (iconNames.empty())
        iconNames.emplace_back(m_directory ? "folder" : "text-x-generic");
      m_iconNames = std::move(iconNames);
    }
    PropertySection other{PropertySectionId::OtherMetadata, "Other metadata", {}};
    if (const auto* context =
            g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_SELINUX_CONTEXT))
      other.rows.push_back({PropertyRowId::CustomMetadata, "SELinux context", context});
    if (!other.rows.empty())
      m_details.push_back(std::move(other));
    if (m_directory && !link) {
      m_details.push_back(
          {PropertySectionId::OtherMetadata,
           "Folder calculation",
           {{PropertyRowId::CustomMetadata,
             "Counting policy",
             "Regular files, folders, links and special entries are counted separately; the "
             "selected root is excluded. "
             "Hidden entries are included."},
            {PropertyRowId::CustomMetadata,
             "Logical bytes",
             "Regular-file and link sizes; hard links count once per name. Directory inode sizes "
             "and allocated storage "
             "are excluded."},
            {PropertyRowId::CustomMetadata,
             "Boundaries",
             "Symbolic links are not followed. Child mounts and unsafe or unreadable subtrees are "
             "excluded. One failed "
             "subtree may omit many descendants."},
            {PropertyRowId::CustomMetadata,
             "Limits",
             "Depth 128; 1,000,000 entries; relative paths 4,096 bytes. Results are observations, "
             "not a filesystem "
             "snapshot."}}}
      );
    }
    syncFilesystemSections();
  }

  void PropertiesModel::applyChoices(
      PropertyAccounts accounts,
      std::vector<std::shared_ptr<GAppInfo>> apps,
      std::shared_ptr<GAppInfo> current
  ) {
    m_accounts = std::move(accounts);
    m_applications = std::move(apps);
    m_defaultApplication = std::move(current);
    if (m_pendingApplication
        && m_defaultApplication
        && g_app_info_equal(m_pendingApplication.get(), m_defaultApplication.get()))
      m_pendingApplication.reset();
    auto identity = std::ranges::find(m_general, PropertySectionId::Identity, &PropertySection::id);
    if (identity != m_general.end()) {
      auto row = std::ranges::find(identity->rows, PropertyRowId::OpenWith, &PropertyRow::id);
      if (row != identity->rows.end())
        row->value = m_defaultApplication ? g_app_info_get_display_name(m_defaultApplication.get())
                                          : "No default application";
    }
  }

  void PropertiesModel::applyFilesystemInfo(
      GFileInfo* info,
      const FileManagerSettings& settings,
      bool& outReadOnly
  ) {
    outReadOnly = false;
    if (!info)
      return;
    if (g_file_info_get_attribute_boolean(info, G_FILE_ATTRIBUTE_FILESYSTEM_READONLY)) {
      m_permissionEditable = false;
      m_permissionMessage = "This filesystem is read-only.";
      outReadOnly = true;
    }
    if (!m_mountTarget)
      return;
    // Unix mount metadata retains NFS version information that GIO can flatten
    // to "nfs". Capacity completion must not replace that more precise label.
    if (std::ranges::none_of(m_filesystem.rows, [](const auto& row) {
          return row.id == PropertyRowId::FilesystemType;
        })) {
      if (const auto* type =
              g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_FILESYSTEM_TYPE))
        m_filesystem.rows.push_back(
            {PropertyRowId::FilesystemType,
             "Filesystem type",
             propertyFilesystemTypeDescription(type)}
        );
    }
    if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_FILESYSTEM_SIZE)) {
      const auto total = g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_FILESYSTEM_SIZE);
      m_rawFsTotal = total;
      if (g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE)) {
        const auto free = g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE);
        m_rawFsFree = free;
        const auto used = total - std::min(total, free);
        m_filesystem.rows.push_back(
            {PropertyRowId::Capacity,
             "Capacity",
             formatCapacityText(used, total, settings.sizeFormat())}
        );
        m_filesystem.rows.push_back(
            {PropertyRowId::FreeSpace, "Free space", formatSizeText(free, settings)}
        );
        if (total)
          m_capacity = static_cast<float>(static_cast<double>(used) / static_cast<double>(total));
      } else {
        m_rawFsFree.reset();
        m_filesystem.rows.push_back(
            {PropertyRowId::Capacity, "Capacity", formatSizeText(total, settings)}
        );
      }
    }
    syncFilesystemSections();
  }

  void PropertiesModel::syncFilesystemSections() {
    // Keep the overview compact; technical filesystem fields belong to Details.
    auto storage =
        std::ranges::find(m_general, PropertySectionId::SizeAndStorage, &PropertySection::id);
    if (storage != m_general.end()) {
      std::erase_if(storage->rows, [](const auto& row) {
        return row.id == PropertyRowId::FilesystemType
            || row.id == PropertyRowId::MountPoint
            || row.id == PropertyRowId::Capacity
            || row.id == PropertyRowId::FreeSpace;
      });
      if (m_mountTarget)
        for (const auto id :
             {PropertyRowId::FilesystemType,
              PropertyRowId::MountPoint,
              PropertyRowId::Capacity,
              PropertyRowId::FreeSpace})
          for (const auto& row : m_filesystem.rows)
            if (row.id == id)
              storage->rows.push_back(row);
    }
    PropertySection details{PropertySectionId::Filesystem, "Filesystem", {}};
    if (m_mountTarget && !m_filesystemId.empty())
      details.rows.push_back({PropertyRowId::CustomMetadata, "Filesystem ID", m_filesystemId});
    if (m_mountTarget)
      for (const auto& row : m_filesystem.rows)
        if (row.id != PropertyRowId::Capacity && row.id != PropertyRowId::FreeSpace)
          details.rows.push_back(row);
    auto found = std::ranges::find(m_details, PropertySectionId::Filesystem, &PropertySection::id);
    if (found != m_details.end())
      *found = std::move(details);
    else if (!details.rows.empty())
      m_details.insert(
          m_details.begin()
              + static_cast<std::ptrdiff_t>(std::min<std::size_t>(1, m_details.size())),
          std::move(details)
      );
    if (!m_mountTarget)
      std::erase_if(m_details, [](const auto& section) {
        return section.id == PropertySectionId::Filesystem;
      });
  }

  void PropertiesModel::updateFolderSizeRows(
      bool scanning,
      bool complete,
      const FolderSizeResult& result,
      const FileManagerSettings& settings
  ) {
    auto size =
        std::ranges::find(m_general, PropertySectionId::SizeAndStorage, &PropertySection::id);
    if (size == m_general.end() || (!m_directory && !m_multipleSelection))
      return;
    std::erase_if(size->rows, [](const auto& row) {
      return row.id == PropertyRowId::FolderSize
          || row.id == PropertyRowId::TotalSize
          || row.id == PropertyRowId::SizeOnDisk
          || row.id == PropertyRowId::Contents
          || row.id == PropertyRowId::ScanDetails;
    });
    std::vector<PropertyRow> rows;
    if (scanning || !complete) {
      rows.push_back(
          {m_multipleSelection ? PropertyRowId::TotalSize : PropertyRowId::FolderSize,
           m_multipleSelection ? "Total size" : "Folder size",
           "Calculating…"}
      );
      if (m_multipleSelection)
        rows.push_back({PropertyRowId::SizeOnDisk, "Size on disk", "Calculating…"});
    } else {
      auto text = formatSizeText(result.bytes, settings);
      if (result.bytes >= 1024)
        text += " (" + groupedNumber(result.bytes) + " bytes)";
      rows.push_back(
          {m_multipleSelection ? PropertyRowId::TotalSize : PropertyRowId::FolderSize,
           m_multipleSelection ? "Total size" : "Folder size",
           text}
      );
      if (m_multipleSelection)
        rows.push_back(
            {PropertyRowId::SizeOnDisk,
             "Size on disk",
             result.allocatedSizeAvailable ? formatSizeText(result.allocatedBytes, settings)
                                           : "Unavailable from the active filesystem helper"}
        );
      std::string counts =
          groupedNumber(result.files) + " files · " + groupedNumber(result.folders) + " folders";
      if (result.links)
        counts += " · " + groupedNumber(result.links) + " links";
      if (result.other)
        counts += " · " + groupedNumber(result.other) + " other entries";
      rows.push_back({PropertyRowId::Contents, "Contents", std::move(counts)});
      const auto scanPresentation = propertyScanPresentation(result);
      if (scanPresentation.showDisclosure)
        rows.push_back({PropertyRowId::ScanDetails, "Scan details", scanPresentation.summary});
    }
    size->rows.insert(size->rows.begin(), rows.begin(), rows.end());
  }

  void PropertiesModel::applyAdminSelectionSummary(
      const FolderSizeResult& result,
      bool hasActiveAdminTab
  ) {
    m_selectionBytes = result.bytes;
    m_selectionAllocatedBytes = result.allocatedBytes;
    m_selectionAllocatedAvailable = result.allocatedSizeAvailable;
    bool allSupported = m_selectionPermissionItems.size() == m_selectionPaths.size();
    bool first = true;
    std::uint32_t owner = 0, group = 0, anyMode = 0, commonMode = 07777U;
    bool mixedOwner = false, mixedGroup = false;
    for (const auto& item : m_selectionPermissionItems) {
      allSupported = allSupported && item.supported;
      if (!item.supported)
        continue;
      if (first) {
        owner = item.owner;
        group = item.group;
        first = false;
      } else {
        mixedOwner = mixedOwner || owner != item.owner;
        mixedGroup = mixedGroup || group != item.group;
      }
      anyMode |= item.mode;
      commonMode &= item.mode;
    }
    m_modeAvailable = allSupported && !first;
    m_permissionEditable = m_modeAvailable && hasActiveAdminTab;
    m_originalMode = m_editedMode = anyMode;
    m_selectionTouchedMode = 0;
    if (!m_permissions.empty() && m_permissions.front().id == PropertySectionId::Ownership) {
      m_permissions.front().rows = {
          {PropertyRowId::Owner, "Owner", mixedOwner ? "Mixed" : "UID " + std::to_string(owner)},
          {PropertyRowId::Group, "Group", mixedGroup ? "Mixed" : "GID " + std::to_string(group)},
      };
      if (m_modeAvailable) {
        const bool mixedSpecial = ((anyMode ^ commonMode) & 07000U) != 0;
        m_permissions.resize(1);
        m_permissions.push_back(
            {PropertySectionId::SpecialPermissions,
             "Special permissions",
             {{PropertyRowId::None,
               "Bits",
               mixedSpecial ? "Mixed" : specialPermissionsText(commonMode)}}}
        );
      }
    }
    m_permissionMessage = m_permissionEditable
        ? "Permission changes apply to every selected item. Mixed bits appear checked when any "
          "selected item has them; "
          "toggling a bit applies that value to all selected items."
        : "Permission changes are unavailable because one or more selected items cannot be safely "
          "edited.";
  }

  bool PropertiesModel::permissionsPending() const {
    if (m_multipleSelection)
      return m_selectionTouchedMode != 0;
    return ((m_originalMode ^ m_editedMode) & 0777) != 0
        || !m_pendingOwner.empty()
        || !m_pendingGroup.empty()
        || m_pendingApplication != nullptr;
  }

  void PropertiesModel::clearCachedDisplayValues() {
    m_createdTimeSec.reset();
    m_modifiedTimeSec.reset();
    m_accessedTimeSec.reset();
    m_rawLinkSize.reset();
    m_rawFileSize.reset();
    m_rawSizeOnDisk.reset();
    m_rawFsFree.reset();
    m_rawFsTotal.reset();
  }

  std::string
  PropertiesModel::formatSizeText(std::uint64_t bytes, const FileManagerSettings& settings) const {
    return formatFixedByteSize(bytes, settings.sizeFormat());
  }

  std::string PropertiesModel::formatTimeText(
      std::uint64_t seconds,
      const FileManagerSettings& settings
  ) const {
    return nythera::files::formatUnixTimestamp(
        static_cast<std::int64_t>(seconds),
        settings.displayFormat()
    );
  }

  bool PropertiesModel::refreshDisplayFormatting(
      bool folderComplete,
      const FolderSizeResult& result,
      const FileManagerSettings& settings
  ) {
    bool updated = false;
    for (auto& section : m_general) {
      if (section.id == PropertySectionId::Timestamps) {
        for (auto& row : section.rows) {
          if (row.label == "Created" && m_createdTimeSec) {
            row.value = formatTimeText(*m_createdTimeSec, settings);
            updated = true;
          } else if (row.label == "Modified" && m_modifiedTimeSec) {
            row.value = formatTimeText(*m_modifiedTimeSec, settings);
            updated = true;
          } else if (row.label == "Last accessed" && m_accessedTimeSec) {
            row.value = formatTimeText(*m_accessedTimeSec, settings);
            updated = true;
          }
        }
      } else if (section.id == PropertySectionId::SizeAndStorage) {
        for (auto& row : section.rows) {
          if (row.id == PropertyRowId::LinkSize && m_rawLinkSize) {
            row.value = formatSizeText(*m_rawLinkSize, settings);
            updated = true;
          } else if (row.id == PropertyRowId::Size && m_rawFileSize) {
            row.value = formatSizeText(*m_rawFileSize, settings);
            updated = true;
          } else if (row.id == PropertyRowId::SizeOnDisk) {
            if (m_multipleSelection && folderComplete && result.allocatedSizeAvailable) {
              row.value = formatSizeText(result.allocatedBytes, settings);
              updated = true;
            } else if (m_rawSizeOnDisk) {
              row.value = formatSizeText(*m_rawSizeOnDisk, settings);
              updated = true;
            }
          } else if (
              (row.id == PropertyRowId::FolderSize || row.id == PropertyRowId::TotalSize)
              && folderComplete
          ) {
            auto text = formatSizeText(result.bytes, settings);
            if (result.bytes >= 1024)
              text += " (" + groupedNumber(result.bytes) + " bytes)";
            row.value = std::move(text);
            updated = true;
          } else if (row.id == PropertyRowId::Capacity && m_rawFsTotal) {
            if (m_rawFsFree) {
              const auto used = *m_rawFsTotal - std::min(*m_rawFsTotal, *m_rawFsFree);
              row.value = formatCapacityText(used, *m_rawFsTotal, settings.sizeFormat());
            } else {
              row.value = formatSizeText(*m_rawFsTotal, settings);
            }
            updated = true;
          } else if (row.id == PropertyRowId::FreeSpace && m_rawFsFree) {
            row.value = formatSizeText(*m_rawFsFree, settings);
            updated = true;
          }
        }
      }
    }

    for (auto& row : m_filesystem.rows) {
      if (row.id == PropertyRowId::Capacity && m_rawFsTotal) {
        if (m_rawFsFree) {
          const auto used = *m_rawFsTotal - std::min(*m_rawFsTotal, *m_rawFsFree);
          row.value = formatCapacityText(used, *m_rawFsTotal, settings.sizeFormat());
        } else {
          row.value = formatSizeText(*m_rawFsTotal, settings);
        }
        updated = true;
      } else if (row.id == PropertyRowId::FreeSpace && m_rawFsFree) {
        row.value = formatSizeText(*m_rawFsFree, settings);
        updated = true;
      }
    }
    return updated;
  }
} // namespace filemanager

# Nythera Files — Testing Patch Notes

User-facing changes for `nythera-files-git` testing snapshots.

## Latest Update: 0.3.0-1 (2026-12-12)

### New Features

- Added a Network Explorer (`network:/`) with Map, Grid, and List views to discover local network devices, inspect details and management pages, assign custom labels, and mount or browse shared folders.
- Added direct `smb://` navigation with SMB breadcrumbs, share listing, and Wastebin support for GVfs-mounted SMB shares including trashing, restoring, emptying, and permanent deletion.
- Added a Browse Network shortcut to the Places sidebar and grouped network mounts into SMB and NFS subsections.
- Added an Open Terminal Here action to folder and directory background context menus.
- Added `org.freedesktop.FileManager1` D-Bus service integration so other applications can open folders and reveal files in Files when it is set as the default file manager.
- Added Nmap and Avahi optional dependency checks in Settings Integrations and diagnostic reports for local network discovery.

### Improvements

- Unified animated action rows and header/close button styling across modal dialogs, file picker, preview, properties, and settings windows.

### Fixes

- Fixed file moves and overwrite replacements failing on mounts that support neither `RENAME_NOREPLACE` nor hard links, such as cloud FUSE filesystems.
- Fixed external file-reveal requests so target items—including hidden files—are selected and revealed after their containing folder finishes loading.
- Fixed the Frequent Locations popup menu placement by anchoring it properly to the Recent button in the Places sidebar.
- Fixed stray hover highlighting on the empty area of the breadcrumb address bar.
- Removed the persistent active selection highlight on Places sidebar items and enlarged the Browse Network icon to match other entries.
- Refined active and hover highlight styling in the tab bar.

---

## Previous Updates

- [0.2.1-1](2026/0.2.1-1.md) — 2026-12-10
- [0.2.0-1](2026/0.2.0-1.md) — 2026-12-09
- [0.1.2.r128.g75ed8f0d50cd](2026/0.1.2.r128.g75ed8f0d50cd.md) — 2026-12-06
- [0.1.1.r111.gfb6fe106b31a](2026/0.1.1.r111.gfb6fe106b31a.md) — 2026-12-04
- [0.1.0.r86.g50d4ecbf0858](2026/0.1.0.r86.g50d4ecbf0858.md) — 2026-12-01
- [0.1.0.r83.gfade9c288b3a](2026/0.1.0.r83.gfade9c288b3a.md) — 2026-12-01

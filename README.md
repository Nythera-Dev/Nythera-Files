# Nythera Files — Testing Patch Notes

User-facing changes for `nythera-files-git` testing snapshots.

## Latest Update: 0.1.0.r83.gfade9c288b3a (2026-12-01)

### New Features

- Added a dedicated Preferences window with categorized settings for theming, behavior, integrations, cache management, optional dependency checks, and diagnostic report export.
- Added built-in archive browsing in tabs alongside archive compression and extraction with selective extraction, drag-to-extract, progress controls, and password-protected archive support.
- Added per-folder view customization and extended file and media metadata columns with sorting, local caching, and an expanded Properties Metadata tab.
- Added customizable keyboard shortcuts with profile import and export, user-defined custom actions, editable context menus, user document templates, and a file associations manager.
- Added an inline Select by Pattern bar to select, add, or deselect items using wildcards or regular expressions.
- Added Recent and Frequent Locations tracking in tabs and the Places sidebar, alongside persistent search history, search scope policies, and a calendar date-range picker.
- Added session persistence for tabs and window geometry, single-instance tab forwarding, drag-and-drop onto tabs, path autocompletion in the address bar, and navigation history menus.
- Added optional file transfer checksum verification (including BLAKE3, XXH3-128, SHA-384, SHA-1, SHA-256, SHA-512, and MD5), scheduled automatic Wastebin cleanup, and expanded Administrator Mode file operations.

### Improvements

- Improved file transfer reliability with destination free-space checks, drive-aware operation scheduling, live status-bar progress and selection size calculation, and retry support for failed transfers.
- Improved Wastebin restore and empty operations with conflict resolution, free-space checks, safer staged transfers, and protection against unmounting devices while Wastebin tasks are running.
- Added confirmation prompts when closing windows with multiple tabs or active transfers, separate zoom levels for list and grid views, and inline hints when optional dependencies are missing.
- Updated the Places sidebar, file previews, Properties window, and menus to respect configured size and date formatting, sidebar layout options, and customized keyboard shortcuts.

### Other Changes

- Updated Arch Linux runtime dependencies to require GVfs protocol backends, UDisks2, FFmpeg, and Poppler, and added AUR packaging for nythera-files-git.

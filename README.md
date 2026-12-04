# Nythera Files — Testing Patch Notes

User-facing changes for `nythera-files-git` testing snapshots.

## Latest Update: 0.1.1.r111.gfb6fe106b31a (2026-12-04)

### New Features

- Added split-pane browsing within tabs, supporting up to four horizontal or vertical resizable panes with pane navigation, close buttons, actions to open locations or move tabs into splits, and saved session layouts.
- Added a Column browsing view alongside List and Grid views that displays ancestor directories, the current folder, and a preview column for selected subfolders.
- Enabled external drag-and-drop from browsed archives by extracting dragged items for target applications and other panes.

### Improvements

- Unified checksum calculation and verification into a single Checksum action and dialog that remembers calculated hashes, pre-fills saved or sidecar checksums, and saves checksums to sidecar or manifest files.
- Improved List view column sizing so an overly wide Name column adapts when horizontal space is limited.
- Organized Nythera Files runtime state, history, databases, locks, and log files into dedicated subdirectories with automatic migration from previous layouts.

### Fixes

- Fixed opening empty files by inferring their type from the filename instead of treating them as generic zero-byte files.
- Fixed inline renaming to handle empty file or folder names cleanly with an informative status message.
- Fixed popup menus targeting the first connected display instead of the display containing the pointer or window.

### Other Changes

- Changed the default disk logging level from Debug to Info.
- Updated runtime dependencies to require SQLite (>= 3.31) and NytheraLib (>= 0.1.1, < 0.2.0).

---

## Previous Updates

- [0.1.0.r86.g50d4ecbf0858](2026/0.1.0.r86.g50d4ecbf0858.md) — 2026-12-01
- [0.1.0.r83.gfade9c288b3a](2026/0.1.0.r83.gfade9c288b3a.md) — 2026-12-01

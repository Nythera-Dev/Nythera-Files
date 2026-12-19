# Nythera Files — Testing Patch Notes

User-facing changes for `nythera-files-git` testing snapshots.

## Latest Update: 0.5.0-1 (2026-12-19)

### New Features

- Added custom folder icons for directories and directory symlinks with a picker in Properties to choose themed icons, custom images, or defaults, displayed across views, tabs, and drag previews.
- Added support for `.directory` folder icon metadata with configurable local or per-folder storage and automatic icon preservation when folders are moved or renamed.
- Added search in the Settings window to find options across categories and jump directly to matching settings.

### Improvements

- Migrated windows, dialogs, sidebars, preview panes, menus, settings, and table headers to shared NytheraLib UI components and typography for more consistent styling and behaviour.
- Made the Settings window sidebar resizable.
- Improved file picker keyboard navigation and multi-item selection handling.
- Displayed target directory artwork for directory symlinks in the Properties window.

### Fixes

- Fixed modal dialog close button tooltips showing an incorrect label and prevented hover tooltips from lingering when dropdown menus open or dialog layouts change.
- Added range checks for negative or overflowing file sizes when measuring transfers and scanning folder sizes in Properties.

### Other Changes

- Updated runtime dependencies to require NytheraLib 0.9.0 (SONAME 2) modules for filesystem, theme, GUI, widgets, and file dialogs.


### Upgrade Note (AUR)

Because NytheraLib 0.9.0 bumps the SONAME from `1` to `2` for `filesystem`, `theme`, `gui`, `widgets`, and `filedialogs`, upgrading `nythera-lib-*-git` in place while `nythera-files-git` 0.4.x is installed will fail dependency checks.

Existing AUR users should:

1. Close running Nythera Files and any other NytheraLib consumers.
2. Remove `nythera-files-git`: `sudo pacman -R nythera-files-git`
3. Upgrade all `nythera-lib-*-git` packages to `0.9.0-1`.
4. Reinstall `nythera-files-git` `0.5.0-1`.

Alternatively, if building all packages beforehand, install all 14 `nythera-lib-*-git` `0.9.0-1` packages and `nythera-files-git` `0.5.0-1` together in a single `pacman -U` transaction.

---

## Previous Updates

- [0.4.2-1](2026/0.4.2-1.md) — 2026-12-15
- [0.4.1-1](2026/0.4.1-1.md) — 2026-12-14
- [0.4.0-1](2026/0.4.0-1.md) — 2026-12-13
- [0.3.0-2](2026/0.3.0-2.md) — 2026-12-12
- [0.3.0-1](2026/0.3.0-1.md) — 2026-12-12
- [0.2.1-1](2026/0.2.1-1.md) — 2026-12-10
- [0.2.0-1](2026/0.2.0-1.md) — 2026-12-09
- [0.1.2.r128.g75ed8f0d50cd](2026/0.1.2.r128.g75ed8f0d50cd.md) — 2026-12-06
- [0.1.1.r111.gfb6fe106b31a](2026/0.1.1.r111.gfb6fe106b31a.md) — 2026-12-04
- [0.1.0.r86.g50d4ecbf0858](2026/0.1.0.r86.g50d4ecbf0858.md) — 2026-12-01
- [0.1.0.r83.gfade9c288b3a](2026/0.1.0.r83.gfade9c288b3a.md) — 2026-12-01

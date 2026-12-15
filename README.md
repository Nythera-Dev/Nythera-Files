# Nythera Files — Testing Patch Notes

User-facing changes for `nythera-files-git` testing snapshots.

## Latest Update: 0.4.2-1 (2026-12-15)

### Fixes

- Restored extended file metadata in the Properties window, including for user-readable files while browsing in administrator mode.
- Restored text-only hover highlighting on tabs in the Properties window, without a filled background.
- Fixed browsing, status information, and Properties access for private user-mounted rclone filesystems while administrator mode is active.
- Fixed potential crashes during tab bar teardown, cancelled or timed-out fzf searches, and drag-and-drop or transfer operations completing after a window closes.
- Fixed a memory leak when transferring file icon attributes in administrator mode.

### Other Changes

- Updated runtime requirements to use the modular NytheraLib (0.8.0-1 or newer) libraries and Cairo.
- Existing users of the aggregate NytheraLib package must remove the old package and reinstall Nythera Files with the new modular dependencies.

---

## Previous Updates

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

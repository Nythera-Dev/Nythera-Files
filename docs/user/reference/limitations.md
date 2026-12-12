# Known limitations

- Nythera Files targets Linux Wayland. Arch Linux is the packaged and primary development platform; other distributions and compositor combinations have not been broadly tested.
- The AUR currently lists `nythera-files-git`, which tracks `testing` and targets x86_64; a stable package is not listed.
- Network Explorer can find devices with no mounted shares, but discovery depends on the local network and is not a physical topology map or a complete inventory of devices and exports. See [Network locations](../guide/network.md).
- Search and previews depend on optional external tools and their supported formats. Results can be partial when filesystems are unavailable or content providers cannot read an item.
- Native archive support can be disabled by the build. Multipart or encrypted RAR is unsupported; RAR4/5 is read-only. Encrypted 7z depends on 7-Zip and has additional link/special-file restrictions.
- Folder-size calculations are best-effort scans, not atomic snapshots. Concurrent filesystem changes, permission errors and child-mount exclusions can produce partial results.
- Administrator Mode applies only to supported operations and requires the installed helper, Polkit authorisation and a system policy that permits the action.
- Undo and redo cover supported operations within a bounded per-window history. They are not a general filesystem snapshot or recovery system.

For current work and planned features, use the [Nythera Files issue tracker](https://github.com/Nythera-Dev/Nythera-Files/issues). This guide describes verified current behaviour and does not maintain a separate roadmap.

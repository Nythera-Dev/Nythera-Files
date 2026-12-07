# Native File Picker

Nythera Files ships an optional XDG Desktop Portal FileChooser backend for Wayland. An application that uses the portal can open a picker even when neither the Files window nor Nythera Shell is running.

## Registration and selection

The installed package provides `nythera-files.portal`, the session D-Bus activation service `org.freedesktop.impl.portal.desktop.nythera_files`, and the hidden desktop entry `dev.nythera.FileManager.Picker.desktop`. Install the optional `xdg-desktop-portal` frontend to use the backend.

For opt-in, add the following key under `[preferred]` in the effective desktop-specific or generic `portals.conf`. Keep the rest of the session's preferences in the same file. Portal configuration files are selected as a whole. An optional fallback can follow `nythera-files`, separated by a semicolon.

```ini
org.freedesktop.impl.portal.FileChooser=nythera-files
```

The frontend reads the selection at startup. Sign out and in, or restart the frontend from the user session when ready to interrupt current portal requests. The portal backend is independent of the default file manager association. Applications using their own file dialogs retain those dialogs.

## Theraxis acceptance

The ordinary Dev launcher exercises the manager. Portal acceptance needs the backend metadata and D-Bus service as well. For a user-local Dev test, point the service's `Exec` at the rebuilt Dev executable and make the portal description available in the frontend's backend discovery directory. Use an isolated session when testing a separate backend discovery directory. The package's service targets the package binary and should be tested through its installed layout.

- With a manager window open, open two portal requests and close one from its caller. The manager and the other picker should remain usable.
- Check single file, multiple files, single folder and multiple folders. Test List, Grid and Column, basic search, breadcrumbs, Places, previews and Quick Look.
- Test SaveFile with a supplied filename and existing destination. In Column view, check that a highlighted directory is the destination while a directory activation navigates into it.
- Test SaveFiles with existing files, repeated filenames and an explicitly requested numbered filename. Check that the group prompt covers existing destinations and that the returned order matches the request.
- Verify application filters, choices, custom accept text, focus and cancelling during a modal request. Repeat with a sandboxed app and with Nythera Shell absent.
- Verify picker preferences and the last accepted folder remain separate from normal manager browsing preferences.

Transport, filter matching and filename rules adapted from [Luciole v1.0.0](https://github.com/noctalia-dev/luciole/tree/v1.0.0) under its MIT licence. The bundled notice is installed as `LICENSE.luciole-picker`.

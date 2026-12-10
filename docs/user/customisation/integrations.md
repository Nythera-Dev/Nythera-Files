# Custom actions and integrations

## Open With and file associations

Use **Open With…** for an individual file. Properties can change the default application for its MIME type; this preference applies to that file type, not only the selected item. Applications must be registered with the desktop environment.

![Open With chooser listing applications compatible with Meeting-Notes.md](../../assets/images/nythera-files-open-with.png)

*Choose an application to open the Markdown file. The **Set as system default for this file type** checkbox is optional.*

## External tools

The Tools menu can open a terminal in the current folder, analyse disk usage, compare selected files or open an archive in an external archive manager. Set preferred applications in Preferences → Integrations. These actions are unavailable when no suitable application is installed or configured.

## Custom actions

Create custom actions in Preferences → Integrations and choose where each should appear. A command may use `%f` or `%F` for local file paths, and `%u` or `%U` for file URLs. Each placeholder must occupy a whole argument. Lowercase placeholders expand for one item. For actions configured to accept multiple selections, use `%F` or `%U` when specifying a selection placeholder. Use `%%` for a literal `%`. If the command has no selection placeholder, Files appends the selected paths. Actions run as your user.

Context-menu layout controls let you reorder or hide built-in actions and place custom actions in file, folder, Places, tab or empty-area menus. Reset a menu layout from its editor if the action order becomes difficult to manage.

## Administrator Mode

Administrator Mode is a time-limited Polkit session for supported privileged file and property operations. Enable it from Tools and authenticate through the system prompt. The session expires after its configured idle interval. It does not run custom commands as root or elevate ordinary application associations. See [Properties and permissions](../guide/properties.md) for supported permission changes.

## Native file chooser portal

Nythera Files includes an opt-in `org.freedesktop.impl.portal.FileChooser` backend (`nythera-files`, D-Bus service `org.freedesktop.impl.portal.desktop.nythera_files`, launching `nythera-file-manager --file-chooser-service` as `dev.nythera.FileManager.Picker`). It requires `xdg-desktop-portal` (see [Optional dependencies](../reference/optional-dependencies.md)).

To use it as your desktop file chooser without replacing other portal interfaces, set `org.freedesktop.impl.portal.FileChooser=nythera-files` under `[preferred]` in `~/.config/xdg-desktop-portal/portals.conf`.

The picker provides List, Grid and Column views, Quick Look, the preview pane, search, shared Recent history, an independent **Show All Files** toggle that preserves caller-supplied filters, and its own defaults in **Preferences → File Picker**.

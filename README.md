# Nythera Files

A native Wayland file manager written in C++, built around the Nythera design philosophy.

Nythera Files started because I couldn't quite find a file manager that combined everything I liked about the existing options.

Dolphin has fantastic functionality, COSMIC Files has a lovely interface, and Thunar has plenty of practical touches. But none of them were quite what I wanted.

So naturally, instead of settling for one, I decided to build my own 🤣

Originally developed as part of [Nythera Shell](https://github.com/Nythera-Dev/Nythera), Files has since grown into a standalone application using the shared [NytheraLib](https://github.com/Nythera-Dev/NytheraLib) rendering and UI infrastructure.

**Nythera Shell is not required to run it.**

## A Note on Development

Like Nythera Shell, **Nythera Files is largely vibe coded.**

I'm learning to code, but C++ isn't something I can write confidently myself. The ideas, design direction and decisions are mine, while much of the implementation is AI-assisted.

I'm not claiming to be an experienced developer, or that the code is perfect. I'm building something I want to use, learning along the way and trying to keep it maintainable.

And yes, it's already grown considerably beyond what I originally planned 😂

## Screenshots

### List View

<img width="1513" height="853" alt="image" src="https://github.com/user-attachments/assets/b37a000b-7735-404b-b8f7-17e0714f8be4" />

### Grid View

<img width="1516" height="855" alt="image" src="https://github.com/user-attachments/assets/e5c72c5f-fc90-4136-8858-a29d879289ce" />

## What Can It Do?

Nythera Files is already a usable file manager, rather than just a visual experiment.

### Browsing & Navigation

- Drag the app bar branding or empty space to move the window, and drag an outer edge or corner to resize it.
- List and grid views with adjustable scaling.
- Multiple tabs, including tab reordering and reopening closed tabs.
- Breadcrumb navigation and directory history.
- **Search (Ctrl+F)** finds files and folders by part of their name in the current folder and its subfolders. Results appear as the search runs. Use **Open Containing Folder** on a result or **Esc** to return to browsing. Search follows the tab's hidden-file setting and skips inaccessible folders and symlink traversal. Search runs with your regular user permissions and is available in regular folder tabs. Eligible visible results on local filesystems generate thumbnails asynchronously. Other results use fast file-type icons. Opening a file or choosing an application can use its full file type.
- Sorting, file selection and drag-and-drop.
- Configurable details-view columns.
- File and folder properties.

### File Operations

- Copy, move, rename, duplicate and delete.
- File and folder creation, including templates.
- Symlink creation and management.
- Conflict resolution and directory merging.
- Undo and redo for supported operations.
- Background transfers with progress reporting.
- Wastebin browsing and file restoration.
- Administrator Mode for supported privileged operations.

### Places & Devices

- Personal Places and bookmarked directories.
- Local devices, mounted volumes and network locations.
- Mount management and filesystem capacity information.
- GIO/GVfs integration: `gvfs` provides `trash://` Wastebin browsing, GVfs volume/remote mounting, and FUSE mount paths, while protocol backends (such as `gvfs-smb`, `gvfs-mtp`, and `gvfs-nfs`) extend remote location support. When GVfs or individual backends are unavailable, local browsing, file operations, and UDisks2/systemd mount tracking continue working gracefully.

On KDE Plasma, Wastebin browsing still needs the GVfs trash backend running on the user's D-Bus session. Dolphin uses KDE's KIO backend, so opening Wastebin there does not verify GVfs. Both can read the same Freedesktop home Wastebin when they run as the same user with the same XDG data directory. The Home Wastebin fallback moves files into that storage after a failed trash operation. Browsing and emptying still use GVfs.

### Tools & Integration

- File, Edit, View, Tools and Help menus.
- Context-sensitive file and folder actions.
- Open With and terminal integration.
- Disk-usage and file-comparison integrations where suitable applications are available.
- MIME-aware icons and file-type handling.

### Search scopes

Search starts in **Current folder & subfolders**. The scope menu also offers **Current folder only**, **Home**, **Local drives**, **All drives**, and named **Custom searches**. Local drives searches home and mounted local storage. All drives also searches mounted network storage such as SMB and NFS. For either drive scope, **Include system directories** adds the root filesystem. Files discovers storage that is already mounted and skips untriggered automounts.

The results view opens when you enter a filename query or activate a valid filter. Clearing the query and all active filters returns to browsing with the search bar still open. The scope menu saves **Show hidden items** and **Follow symbolic links** for standard scopes and separately for each custom search. Both options start off. Following links searches directory targets within their eligible source and lists descendants at their resolved locations. Exclusions and mount boundaries still apply.

Use **Define custom search…** to save included folders and optional additional exclusions, one absolute folder path per line. **Manage custom searches…** lets you edit, rename or delete these profiles. Entering `/` reveals **Include mounted filesystems**. Leave it unchecked to search the root filesystem only, or check it to add mounted local and network storage. Explicitly listed mount paths are searched independently.

Set global exclusions in `$XDG_CONFIG_HOME/nythera/files/search/config.toml` (or `$NYTHERA_CONFIG_HOME/files/search/config.toml` when using the Nythera override). This file also stores profiles saved through the editor.

```toml
exclusions = ["/home/me/private", "/mnt/storage/staging"]
```

Global and profile exclusions are applied before traversal. Virtual and kernel-managed filesystems such as `/proc`, `/sys`, and `/dev` are always skipped.

### fzf search

Files uses `fzf` from `PATH` by default. The search bar offers Contains, Fuzzy, Starts with, Ends with, Exclude, Exact match and None. Contains is the default. The mode adds matching operators internally, while the search field keeps the text you entered. Explicit fzf operators override the selected mode. Compound expressions use None, which also accepts raw fzf syntax. A multi-word query without operators is treated as one phrase by the named modes.

Set these preferences in the Files `config.toml` to disable fzf or change the default mode.

```toml
[files]
fzf_search = false
search_default_mode = "contiguous"
```

The default-mode values are `contiguous`, `fuzzy`, `starts_with`, `ends_with`, `exclude`, `exact` and `none`. Files uses conventional substring matching when fzf is unavailable or disabled. If fzf fails during search, Files reruns the query with substring matching. Search results have their own saved list or grid view, column layout, and sort order. The default list shows Name, Location, Size, Modified and Type. The Location column and grid subtitles show the absolute containing-directory path. Hover over a result to see the full path. Files counts immediate items in visible matching folders when the Size column is shown.

In either list view, drag a column's right divider to resize it, or double-click the divider to fit its displayed contents. Drag a heading to reorder columns. Right-click the header for visibility and sizing options. When columns extend beyond the viewport, scroll horizontally with the scrollbar, a touchpad, or Shift+wheel. Browsing and search remember their own column widths and order.

### Search filters

Open the sliders button in the search toolbar to filter by file size, modification date or contents. The button displays the number of active filters. Collapsing the panel keeps them active. **Clear Filters** beside the sliders removes them together. Empty metadata values leave that filter inactive, and Between requires both values. A filename query and any active filters must all match. Searches continue when you switch tabs. Press **Esc** during an active search to stop it and keep its current results. Press **Esc** again to close the search.

- **File size** supports bytes and decimal or binary units. Between includes both endpoints. Fractional units must resolve to a whole number of bytes.
- **Date modified** uses your local calendar. Before and After exclude the selected day. Between includes both days. Relative months and years use calendar arithmetic.
- **File contents** applies the query and its options when you press **Search** or **Enter**. You can edit a nonempty draft while the last submitted content query remains active. Clearing the content field removes its filter. Plain text uses ripgrep (`rg`). Extracted text uses ripgrep-all (`rga` and `rga-preproc`) and its default extension-based adapters with available dependencies. For example, PDF needs `pdftotext`, several document formats need Pandoc, and media metadata needs FFmpeg. Mail extraction is disabled. If only ripgrep is available, **All supported files** searches plain text. Filename and metadata search work independently of these tools.

Plain-text search runs with time and memory limits. Files larger than 128 MiB use a separate search lane. Extracted text has its own queue, a 128 MiB input limit, and a three-level archive limit. The search status reports access failures, extraction limits and failures, and timed-out batches. Files uses a separate ripgrep-all cache at `$XDG_CACHE_HOME/nythera-files/search-content/ripgrep-all-v2` (under `~/.cache` when the XDG cache variable is unset).

## File previews

Select one item and press **Space** or choose **Quick Look** from its context menu. Use **Left** or **Right** to step one item. **Up** and **Down** step one list item or one grid row. Press **Space** or **Escape** to close Quick Look. The title follows the selected filename. Quick Look and the preview pane keep **Open** and **Open With…** available while the content scrolls.

Under **View → Preview Pane**, choose **Full Preview**, **Information Only**, or **Hidden**. **F8** toggles the pane. Drag the divider to resize it. Full Preview can show scrollable UTF-8 text, images, video stills, embedded audio artwork, and the first page of a PDF. Text previews show details first and indicate when the preview is truncated. Information Only shows a static thumbnail and file details. The pane collapses when the window is too narrow.

Use **Go to Link Target** in a symbolic link’s context menu to go to its target folder or reveal its target file.

List, grid, and search results generate thumbnails for visible items according to **View → Thumbnails**. The default is **Local Locations**. Video stills and audio artwork use FFmpeg. PDF previews use Poppler utilities. Optional GdkPixbuf loaders extend the image formats supported by NytheraLib, and `ffmpegthumbnailer` can add filmstrip borders to browsing thumbnails.

The Freedesktop PNG cache lives at `$XDG_CACHE_HOME/thumbnails` or `~/.cache/thumbnails`. **Settings → Advanced → Cache Management** reports Files-owned usage and total shared usage. Files clears and evicts only thumbnails it generated, removing the oldest first when its budget is exceeded. Quick Look and protected thumbnails remain memory-only. In `[files]`, `thumbnail_max_file_mib` accepts 1–64 MiB for image and PDF source files, and `thumbnail_cache_mib` accepts 16–8192 MiB for Files-owned thumbnails. The defaults are 64 MiB and 256 MiB.

Thumbnail providers and preview behaviour are adapted from [Luciole](https://github.com/noctalia-dev/luciole) under the [MIT licence](src/filemanager/preview/LICENSE.luciole).

### Extended metadata

Enable columns from the list header or **Settings → Files & Folders → Configure View**.
Files reads enabled columns for visible rows and can prefetch one additional viewport. Sorting by an
extracted field schedules the whole result set, with missing values ordered last in either direction.
Document counts come from embedded properties where present, or are counted directly for plain text. Open the
**Metadata** tab in Properties to read available extended fields for one item independently of the visible columns.
The Properties header uses the file thumbnail when allowed by the thumbnail preferences.

In **Settings → Files & Folders → Metadata**, choose Local Filesystems Only (default), All Filesystems
or Never. The persistent cache and prefetch are enabled by default. The cache lives at
`$XDG_CACHE_HOME/nythera-files/metadata-v1.sqlite3` (under `~/.cache` when unset). The default 100 MiB
budget applies to cached data. Files evicts least recently used entries at the budget and expires entries
after 90 days of inactivity. **Settings → Advanced → Cache Management** applies budget changes live,
reports database and sidecar usage, and clears cached entries. **Clear All** covers Files thumbnails,
metadata and the dedicated ripgrep-all extraction cache. Ripgrep-all manages its own cache automatically.
Archive-member and
Administrator Mode listings do not extract extended metadata. GIO-only remote files may need a
temporary local copy for content extraction, limited to 64 MiB. Native paths, including mounted
network shares, are read directly when All Filesystems is selected.

## Appearance & Theming

Nythera Files shares the same general design language as Nythera Shell: dark surfaces, crimson accents, subtle effects and custom branding.

The interface uses native rendering through NytheraLib rather than depending on GTK or Qt for its application UI.

The aim is to make something visually distinctive without sacrificing the functionality expected from a file manager.

Files follows Nythera Shell’s appearance by default and uses NytheraLib’s built-in palette in a standalone session. A Files theme JSON file can replace the inherited palette, and individual colour overrides apply on top. Files also supports its own interface font, icon theme, animations, transparency and Haze preferences.

My colour scheme shouldn't have to be everyone else's 😁

## Files preferences and state

Files keeps sparse preferences in `$XDG_CONFIG_HOME/nythera/files/config.toml` and its theme settings in `$XDG_CONFIG_HOME/nythera/files/theme.toml`. Window geometry, the last window’s tab paths, pane sizes and sidebar expansion are runtime state in `$XDG_STATE_HOME/nythera/files/state.toml`. The existing `NYTHERA_CONFIG_HOME` and `NYTHERA_STATE_HOME` overrides take precedence over the XDG variables.

Open Preferences from Edit, the hamburger menu or Ctrl+,. General controls where Files starts, whether the last window’s tabs are restored, and what happens when a window closes with operations running. A directory argument takes precedence over tab restoration. An external directory request opens in a tab by default when Files already has a window. Use `--new-window` for a separate window.

Appearance can import or export a Nythera palette JSON file and apply colour overrides while Shell inheritance is enabled. Navigation controls tab placement, click activation, the address bar and Places visibility. Right-click Back or Forward to jump through the current tab’s history. Press Tab while editing a path for completion.

Under **Advanced**, **Logging** controls the minimum disk severity and applies immediately. The default is Debug. Files writes to `$XDG_STATE_HOME/nythera/files/files-YYYY-MM-DD.log` (under `~/.local/state` when unset). It keeps the current local calendar day and the previous six, with no per-file size limit. Console logging defaults to Info and honours `NYTHERA_LOG_LEVEL` independently. **Current log** opens the system text application, and **Log folder** opens a Files tab.

**Diagnostics** exports a local text report with application and library versions, Linux distribution, kernel version, compositor and optional dependency availability. **Locations** shows the resolved configuration, theme, runtime state and Files cache paths. The file actions use the system text editor, and the cache action opens a Files tab.

Recent activity is stored separately in `$XDG_STATE_HOME/nythera/files/recent_activity.json`. Files records normal file opens and directory visits, excluding Administrator Mode and refreshes. Disabling recording hides Recent and preserves history. Clearing history removes file and visit records while retaining pins and exclusions.

Files & Folders contains Configure View for global defaults and individual folders. Standard folders follow the configured XDG user directories. Linked standard folders use the same explicit configuration through the link and its target. Choose **Include subfolders** to let descendants inherit the properties configured for that folder. The nearest applicable configuration wins for each property, and a descendant can override individual properties.

**Automatically save folder views** remembers browsing changes such as column widths, sorting and view mode in Files runtime state. Remembered changes apply to that folder only and stay out of the Folder Views settings list. Explicit folder configuration takes precedence. Use **View → Save Folder View** to save the current view as explicit configuration and **View → Reset Folder View** to clear saved view choices for that folder.

**Integrations → Context Menus** has separate editors for file, folder, empty-area, Places and tab menus. Drag rows to reorder them, toggle actions to change their visibility, and add or remove separators. Context-menu custom actions appear in the file or folder editor according to their configured selection types. Use **Restore Defaults**, then **Save**, to reset a single menu. Saved layouts apply when a menu is next opened, and each action still follows the rules of the current selection and location.

In `config.toml`:

```toml
[files]
show_hidden = true
list_view_scale = 1.2
grid_view_scale = 1.0

[files.folder_views.downloads]
grid_view = true
grid_view_scale = 1.3

[files.saved_places."work"]
path = "/home/me/Work"
label = "Work"
```

Existing `files.view_scale` values remain the fallback for either scale when its separate key is absent. Set `files.readline_shortcuts` explicitly to override Shell's keyboard preference. In `theme.toml`, set `theme.transparency_mode` to `solid`, `soft`, or `glass` to override Shell's transparency. With these overrides omitted, Files uses the Shell configuration when available and falls back to built-in settings for standalone use.

Files loads TOML files in its config directory in filename order. The `files` array in an `[include]` table names files or directories that load before the including file. Setting `autoload = false` limits discovery to the opting-out roots and their includes. Keep the primary files within that load set if GUI edits should be able to create settings there.

GUI changes edit the winning definition or use the owning table's file for a new setting. New tables use the corresponding primary file. To restore a default manually, remove every definition of the setting. Invalid edits leave the last valid configuration active. Saved Places can use an optional nonnegative `order` value to retain their insertion order when there is no explicit sidebar ordering.

Existing installations need their legacy Files preferences and runtime geometry transferred from the shared state file before switching to this layout. The new runtime leaves the old state file in place.

## Select by Pattern

Use **Tools → Select by Pattern** or **Ctrl+S** to select files and folders in the current listing. It also works on search results as they arrive. The pattern matches the whole filename, including its extension. Wildcard accepts shell-style patterns such as `*.png` and `photo-[0-9]?.jpg`, while Regex accepts expressions such as `.*\.(png|jpg)`. Matching is case-insensitive by default.

**Replace** selects matching items, **Add** also keeps the starting selection, and **Deselect** removes matches from the starting selection. Manual selection is paused while the panel is open. Closing it keeps the resulting selection and restores manual selection. A tab remembers pattern settings for each folder until you close the tab. When you return to a folder, reopen the panel to reapply its pattern.

The status bar shows the logical size of the selected files and folders, using the same folder scan as Properties.

## Application shortcuts

Open **Settings → Shortcuts** to search actions by name or binding, expand a category, and record a primary or alternative key. Settings saves changes immediately, and **Help → Keyboard Shortcuts** shows the effective bindings when opened. Reassigning a key clears the conflicting slot in the same save. If a default is currently assigned elsewhere, clear that assignment before restoring the individual action or category. **Restore All Shortcuts** restores application bindings and leaves the Readline preference as set.

Files stores changed actions under `[files.shortcuts]`, using the stable action ID and two string slots. An empty string clears a slot. Omit an action to use its defaults. For example:

```toml
[files.shortcuts]
refresh = ["F7", "Ctrl+r"]
"custom:archive-selected" = ["Ctrl+Shift+j", ""]
```

Export writes a versioned TOML profile containing shortcut overrides. Import replaces the current overrides in a single validated save. A custom action binding uses the persistent custom action ID and becomes available when the corresponding action exists in Files. Profiles carry key assignments only. Text editing and focus navigation keep their existing handling. The shared recorder accepts Ctrl, Alt and Shift combinations. Files can detect conflicts between application bindings. Compositor-reserved combinations may never reach the recorder.

## Templates and custom actions

Under **Settings → Integrations**, use **Open Templates Folder** to add, rename, or remove user templates with normal file operations. Files uses the XDG Templates folder, or `~/Templates` when no location is configured. Visible regular files directly in that folder appear in **Create New** the next time it opens. Files uses the template filename as the initial name and adds a suffix if the name is occupied. The bundled OpenDocument templates stay available in Administrator Mode where creation is permitted. User templates are available in ordinary tabs.

Under **Custom Actions**, add, edit, or remove commands for selected files and folders. Every selected item must match the action's conditions. For files, MIME filters support exact types and wildcards such as `image/*` and are inferred from filenames. Filename patterns support shell-style globs and semicolon-separated alternatives. An action can appear in the item context menu, the **Tools** menu, or both. Actions use local paths in ordinary filesystem views, including accessible paths in Administrator Mode.

Files parses the command into arguments before expanding field codes. Use `%f` or `%F` for one path or the full selection and `%u` or `%U` for the corresponding file URLs. Each code must occupy its own argument. Without a code, Files appends the selection as separate path arguments. Use `%%` for a literal percent sign. Files starts the program directly with normal user permissions and uses the displayed directory as its working directory. It sets `NoNewPrivs` in the custom action child before execution.

Simple commands using those field codes can be copied from other file managers. The Desktop Entry specification defines the common field codes and application launcher actions. Dolphin service menus, Thunar custom actions, and DES-EMA profiles have different discovery, filtering, and execution rules. Files stores actions as `[files.custom_actions.<id>]` in TOML. Third-party definition files and shell fragments require manual adaptation. [Desktop Entry specification](https://specifications.freedesktop.org/desktop-entry/latest-single/) · [Dolphin service menus](https://develop.kde.org/docs/apps/dolphin/service-menus/) · [Thunar custom actions](https://docs.xfce.org/xfce/thunar/custom-actions) · [DES-EMA profiles](https://hellosystem.github.io/docs/developer/filer-context-menus)

## How It Fits Together

Nythera is split into three related projects:

- [Nythera Shell](https://github.com/Nythera-Dev/Nythera) — The desktop shell.
- [NytheraLib](https://github.com/Nythera-Dev/NytheraLib) — Shared rendering, Wayland and UI infrastructure.
- **Nythera Files** — The standalone file manager.

Files links dynamically against the independently installed NytheraLib library.

The applications are developed together, but Files does not need the Shell to be running.

## What's Next?

There's still quite a bit on the to-do list.

Some areas I'm working towards include improved search, independent theming, further sidebar refinements, additional filesystem integrations and continued UI polish.

The priority is making Files a reliable everyday application, not adding features simply for the sake of it.

You can follow development and report issues through the [GitHub issue tracker](https://github.com/Nythera-Dev/Nythera-Files/issues).

## Building & Installation

Nythera Files is currently experimental and primarily developed on **Arch Linux with Umbriel**.

It uses Meson, `just`, and C++23, and requires a compatible installed version of NytheraLib (`>=0.1.0, <0.2.0`).

For local development after building and installing NytheraLib:

```sh
just configure
just build
just test
```

The default `debug` mode uses `build-debug/` configured with Meson's `debugoptimized` build type and `--prefix /usr/local`. NytheraLib is expected in system `pkg-config` or at the user-local development prefix `$HOME/.local/opt/nythera-lib` (`libdir=lib`); when `nythera-lib` is not already resolvable via system `pkg-config` or an explicit `PKG_CONFIG_PATH`, `just` automatically falls back to `$HOME/.local/opt/nythera-lib/lib/pkgconfig` while keeping explicit paths and system installs prioritised. Shared Nythera fonts, Tabler glyph metadata, and library component translations are supplied by NytheraLib (`share/nythera-lib/assets/`), while `files-assets/` provides Files-specific templates, dialogue artwork, and icons.

During coordinated `0.1.x` development, always build and install `nythera-lib` before building `nythera-files`. Rebuild `nythera-files` whenever `nythera-lib` public headers, inline/template implementations, or ABI-affecting build options change, and restart running `nythera-file-manager` processes to load reinstalled `.cpp`-only library updates (see NytheraLib's `README.md`).

On Arch Linux and CachyOS, see the [AUR installation and update guide](https://github.com/Nythera-Dev/NytheraLib/blob/testing/packaging/aur/README.md) for `nythera-files-git` and `nythera-lib-git`, and the [testing patch notes](https://github.com/Nythera-Dev/Nythera-Files/tree/changelog) for user-facing changes in published testing snapshots.

### Runtime requirements

Arch packages require `gvfs`, `gvfs-afc`, `gvfs-dnssd`, `gvfs-gphoto2`, `gvfs-smb`, `gvfs-mtp`, `gvfs-nfs`, `udisks2`, `ffmpeg` and `poppler` in addition to the core application dependencies. For manual installations, install the equivalent runtime tools and services. **Settings → Advanced → Optional Dependencies** checks for `fzf`, `ripgrep`, `ripgrep-all`, `pandoc`, `7zip` and `ffmpegthumbnailer`.

Privileged operations require Polkit and an active authentication agent supplied by the desktop environment or configured by the user. No specific agent is required.

### Installation conventions (development, packaged, and unprivileged)

- **Development privileged helper installation (`/usr/local`):** The default `just` workflow configures `--prefix /usr/local` (`libexecdir=libexec`). Running `sudo just install debug` (or installing only the helpers and policies with `sudo meson install --no-rebuild -C build-debug --tags admin-helper,properties-helper`) installs `nythera-admin-helper` and `nythera-properties-helper` under `/usr/local/libexec/` and writes `dev.nythera.Files.*.policy` into `/usr/share/polkit-1/actions/` (via `polkit-gobject-1`'s `policydir`).
- **Package-managed installation (`packaging/arch/PKGBUILD` or `nythera-files-git`):** `arch-meson` configures `--prefix=/usr --libexecdir=lib`, installing helpers under `/usr/lib/` while also writing `dev.nythera.Files.*.policy` into `/usr/share/polkit-1/actions/`. Because both mechanisms share `/usr/share/polkit-1/actions/` and embed their configured helper paths into the binary and policy XML, never mix `/usr/local/libexec/` and `/usr/lib/` helper installations on one host; remove obsolete helpers and policy files from the unused prefix before switching.
- **Unprivileged user-prefix and staged installs:** Because `policydir` always resolves to `/usr/share/polkit-1/actions/`, an unprivileged `meson install` fails unless Polkit targets are excluded or `DESTDIR` is used. To install the unprivileged application and `files-assets/` into a user prefix without root or Polkit files:

```sh
just configure debug "$HOME/.local"
just build
meson install --no-rebuild -C build-debug --tags files,files-assets
```

To inspect a complete installation tree (including helpers and policy files) without modifying host paths, use `DESTDIR`:

```sh
DESTDIR=/path/to/stage meson install --no-rebuild -C build-debug
```

Polkit execution checks require root ownership and non-writable ancestors down to `/`, so elevated Properties and Administrator Mode actions remain disabled in unprivileged or staged installs. Other environments outside Arch Linux have not been extensively tested.

The optional [native archive backend](docs/FILE-MANAGER-ARCHIVES.md) is built with the standalone file manager. Use the Compress and Extract submenus in the context and Tools menus. Password-protected 7z operations use the optional 7-Zip executable.

### Transfer verification

Files checks the size of copied regular files before publishing them. In **Settings → Advanced → Transfer Verification**, enable checksum verification to compare staged content with the source as well. SHA-256 is the default algorithm. SHA-384, SHA-512, BLAKE3 and the non-cryptographic XXH3-128 are also available. The manual checksum dialogue additionally supports legacy MD5 and SHA-1. For a digest that could belong to two algorithms, choose the one used to create it or use a manifest with a recognised algorithm extension.

Same-filesystem moves use the existing rename path. A staged move checks source revisions before publication and again before source removal, including entries inside directories. A failed verification leaves the affected staging unit unpublished. A directory published as one unit is retried as one unit. During a merge, **Retry failed** targets the failed entries and their individual destinations.

Administrator Mode transfer verification requires the matching protocol-10 helper. The new helper still accepts protocol-9 clients without the new wire features. Files uses JobView for progress when available and the desktop notification service for completion actions.

There is no stable packaged release yet.

## Credits

Nythera Files grew out of Nythera Shell, itself a fork of [Noctalia](https://github.com/noctalia-dev/noctalia).

The underlying rendering and UI foundations owe a great deal to the original Noctalia developers and contributors. Recursive filename search adapts the GIO traversal and Unicode matching from [Luciole](https://github.com/noctalia-dev/luciole/tree/cb6375a5e046ae9ce3eaba7d12ba53a85e2c769a/src/fs) under the MIT licence.

Dolphin, Thunar, COSMIC Files and other Linux file managers have also provided plenty of inspiration.

Nythera Files is an independent project and is not affiliated with those applications or their developers.

## License

Nythera Files is licensed under the [MIT License](LICENSE).

---

I started this because I wanted a file manager that looked and behaved the way I imagined.

Somewhere along the way, that turned into building an entire application, a shared library and a small collection of repositories.

Apparently I have a problem with keeping projects small. 🤣

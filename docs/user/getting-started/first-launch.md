# First launch

Launch **Nythera Files** from your desktop's application menu. Nythera Shell does not need to be installed or running.

By default, Files opens your home folder. The Places sidebar groups personal locations, recent and frequent locations, mounted devices, and mounted network filesystems. Use the address bar to enter a path or follow its breadcrumbs. The [browsing guide](../guide/browsing.md) covers tabs, panes and Places.

Open **Edit → Preferences** (or press `Ctrl+,`) to choose a startup location, configure the appearance, and adjust navigation, views, search and shortcuts. Settings take effect as you change them. The [Preferences guide](../customisation/preferences.md) describes the available groups.

If an operation needs elevated access, Files uses the system authorisation prompt when the operation is supported and the privileged helper is correctly installed. Ordinary browsing and file operations do not require Administrator Mode.

## Set Nythera Files as the default file manager

- **KDE Plasma** · Open **System Settings → Default Applications**, set **File Manager** to **Nythera Files** or **Nythera Files (Dev)**, and apply the change. [KDE Default Applications handbook](https://docs.kde.org/stable_kf6/en/plasma-workspace/kcontrol/componentchooser/index.html)
- **GNOME** · Stock GNOME's **Settings → Apps → Default Apps** has no file-manager selector. Use the command below. [GNOME default apps discussion](https://discourse.gnome.org/t/why-doesnt-default-applications-have-file-manager/14167)
- **Umbriel, Hyprland, Niri, Sway and other standalone Wayland sessions** · Set the directory association with `xdg-mime` as your desktop user.

Run the command for the desktop entry you installed.

```sh
# AUR package
xdg-mime default dev.nythera.FileManager.desktop inode/directory

# Development launcher
xdg-mime default dev.nythera.Files.Dev.desktop inode/directory
```

Check that the reported desktop ID matches the one you chose.

```sh
xdg-mime query default inode/directory
```

### Check which app handles “Show in folder”

Some apps send **Show in folder** requests to `org.freedesktop.FileManager1`. The session bus delivers those requests to the process that currently owns that name. The directory association and the live D-Bus owner are independent. [D-Bus File Manager interface](https://wiki.freedesktop.org/Specifications/file-manager-interface/)

```sh
busctl --user status org.freedesktop.FileManager1
```

Check the `CommandLine` field for `nythera-file-manager`. Builds with file-reveal support request the name when Files starts as the default directory handler. If another file manager owns it, quit that app fully and reopen Nythera Files.

When the name has no owner, D-Bus can start a file manager using a registered `.service` file. Packaged builds with file-reveal support install this activation entry. A local development build on its own requires Files to be running for reveal requests.

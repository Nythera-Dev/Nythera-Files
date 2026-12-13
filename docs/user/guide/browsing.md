# Browsing and navigation

## Places

The sidebar provides personal locations, recent and frequent folders, Wastebin, devices and mounted network locations. Pin a folder to Places from its context menu or the File menu. Device entries can expose mount, unmount, eject and capacity actions when the filesystem and desktop services support them. Use Settings to hide sidebar groups or adjust the number of frequent locations.

## Paths and history

The address bar displays breadcrumbs by default. Click a breadcrumb to go to that directory. When a chevron is available, click it to list folders inside the directory immediately to its left. If the path does not fit, open the ellipsis menu to reach hidden ancestors.

Click unused space in the address bar or press `Ctrl+L` to edit the path. Press `Tab` to complete a folder name, `Enter` to open the entered path, or `Escape` to cancel. To keep the full path visible, choose **Full path** under **Settings → Navigation → Address bar**.

`Alt+Left` and `Alt+Right` move through directory history, while `Backspace` or `Alt+Up` opens the parent folder. The forward and back buttons also provide a history menu.

### Address bar styles

Choose a preset under **Settings → Navigation → Address bar style**. Each preset uses the same navigation and path editor.

![Precision address bar with boxed breadcrumbs and the current folder in crimson](../../assets/images/nythera-files-address-bar-precision.png)

**Precision** is the default. It shows a boxed breadcrumb row with a filesystem root icon, chevrons and a Primary accent on the current directory name.

![Chevron Segments address bar with separate chevron-shaped breadcrumbs](../../assets/images/nythera-files-address-bar-chevron-segments.png)

**Chevron Segments** gives each directory its own shape, with a small gap between segments. The current directory has a tinted background. Hover over an ancestor segment or focus its menu control to reveal the menu chevron when available.

![Pathline address bar with round directory markers below the breadcrumbs](../../assets/images/nythera-files-address-bar-pathline.png)

**Pathline** places round markers on a thin rail underneath the breadcrumbs. Click a marker or its label to reach the same directory. The current directory's marker and label use the Primary accent.

With animations enabled, Chevron Segments and Pathline reveal the added breadcrumbs when you go deeper, and retract the removed breadcrumbs when you return to an ancestor. Switching to another directory branch updates the path immediately.

## Tabs and panes

Press `Ctrl+T` for a new tab, `Ctrl+W` to close one, and `Ctrl+Shift+T` to reopen the most recently closed tab. `Ctrl+Tab` and `Ctrl+Shift+Tab` move between tabs; `Alt+1` through `Alt+8` select a numbered tab and `Alt+9` selects the last tab. Tabs can be reordered by dragging them.

Split the current tab from the View menu into up to four panes to browse related locations side by side. Use the divider to resize panes, the pane controls to focus or close one, or the split commands in the View menu.

![Two List view panes showing the Notes and Archive folders in one tab](../../assets/images/nythera-files-split-panes.png)

*A split tab with Notes on the left and Archive on the right. The crimson outline marks the active pane.*

## Mounts

Mounted volumes appear under Devices or Network. Use an entry's context menu to mount, unmount or eject it when those actions are available. Use **Browse Network** to discover devices and open available SMB or NFS destinations. See [Network locations](network.md).

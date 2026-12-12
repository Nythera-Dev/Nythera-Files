# Troubleshooting

## A device or network share is missing

For a missing device, open **Browse Network** and refresh. Check that the device is reachable from an active adapter and that optional discovery tools are available. Discovery can find a device even when it cannot find its shares.

For SMB, try the known server or share URL in the location bar, such as `smb://server/share`. If the hostname fails to resolve, try the server’s IP address. Check the GVfs backend and your credentials. For NFS, confirm the server permits access to the export and check for an existing mount under **Network → NFS**.

For a mounted share missing from Places, right-click the relevant mount group and enable **Show hidden mounts**. See [Network locations](../guide/network.md) for discovery and mounting.

## Search finds no content

Enter the term in the content filter and select **Search** or press **Enter** to apply it. In **Search filters**, choose **Plain text only**, **Extracted text only** or **All supported files**. Clear the main Search field if you want to search without a filename filter. Check that the selected scope includes the file and that no custom scope or global path exclusion removes it. For global searches, check that the relevant system, removable or network locations are included. Check **Show hidden items** and **Follow symbolic links** when appropriate.

Every file-content search mode requires `ripgrep`. Extracted text also requires `ripgrep-all` and its `rga-preproc` helper, with an adapter for the file format. Pandoc adds further document adapters. Basic filename search works independently of these tools. See [Optional dependencies](optional-dependencies.md).

## An archive action is unavailable

The build must include archive support. Password-protected 7z operations also need 7-Zip. Check the format and encryption limits in [Archives](../guide/archives.md).

## A thumbnail or preview is missing

Preview availability depends on file type, installed providers, file size limits and thumbnail policy. Check whether thumbnails are disabled or restricted to local filesystems. Video thumbnail decoration requires `ffmpegthumbnailer`.

## Administrator operations are unavailable

In **Edit → Preferences → Advanced**, check that **Enable Administrator Mode** is on. When starting a session, the desktop's Polkit authentication prompt must be available and authentication must succeed. Administrator Mode applies only to supported file operations and property changes; it does not elevate every Files action. See [Properties and permissions](../guide/properties.md) and [Custom actions and integrations](../customisation/integrations.md) for the supported scope.

## Find diagnostic information

Files stores logs under `~/.local/state/nythera/files/logs/` by default. The logging level is configurable in Preferences → Advanced. Logs contain operational paths and error details; review them before sharing.

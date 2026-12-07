# Troubleshooting

## A device or network share is missing

Confirm that the share is mounted. If you connect through GVfs, check that the relevant backend is installed and running in your desktop session. A mounted share can be hidden from Places. Right-click the Network or Devices heading and enable **Show hidden mounts** to reveal it. Where supported, Files can also unmount eligible locations through a systemd mount unit. Files lists mounted locations reported by GIO and the system. It does not discover arbitrary unmounted servers or enumerate their exports. See [Network locations](../guide/network.md).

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

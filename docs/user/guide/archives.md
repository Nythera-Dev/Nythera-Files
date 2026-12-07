# Archives

## Create and extract archives

When the native archive backend is included in the build, Files can create and extract ZIP, 7z, TAR, TAR.GZ, TAR.XZ, TAR.ZST, TAR.BZ2 and standalone gzip archives. Supported formats depend on the codecs enabled in libarchive. Choose **Compress To…** to select a format and options, or use the common ZIP and TAR.GZ actions. Extraction can target the current folder, a new folder or a chosen destination. Files stages extraction before publishing it and presents ordinary conflict choices.

![Compress To dialogue with a destination, archive name and TAR.GZ format selected](../../assets/images/nythera-files-archive-compress.png)

*The Archive folder is selected and ready to compress as `Project-Guides.tar.gz`.*

## Browse and export members

Double-click a supported archive to browse it read-only. If **Prefer external archive manager** is enabled in Preferences → Integrations and a suitable application is available, double-clicking can open the archive in that application instead.

![Project-Bundle.tar.gz open in Files, showing Assets, Guides and README.md](../../assets/images/nythera-files-archive-viewer.png)

*The archive appears in the address bar. Its folders and files appear in the file list.*

From inside an archive you can open a member, copy or extract selected members. Opening a member with another application uses a temporary exported copy. You can also drag selected members to a writable Place, another folder tab or window, or a Wayland application that accepts file URIs. Files extracts the selection to temporary storage for the drag; these transfers are copy-only and the exported files remain available after Files exits, subject to the system's temporary-file cleanup policy.

Password-protected ZIP and supported encrypted 7z archives use a password prompt. Encrypted ZIP creation uses AES-256. Encrypted 7z creation and extraction require the optional 7-Zip executable.

## Format limits

Unencrypted, single-volume RAR4 and RAR5 archives are read-only. Multipart and encrypted RAR are unsupported; encrypted 7z has restrictions for links and special files. If the archive backend was disabled when Files was built, archive commands are unavailable. See [Optional dependencies](../reference/optional-dependencies.md) and [Known limitations](../reference/limitations.md).

# Optional dependencies

The Arch package declares several integrations as optional. Install them only if you need the corresponding feature.

| Package | Enables |
|---|---|
| `7zip` | Password-protected 7z archive creation and extraction |
| `xdg-desktop-portal` | Use Nythera Files as the native XDG portal file picker |
| `fzf` | Enhanced filename matching, including fuzzy matching. Basic filename search works without it. |
| `ripgrep` | Required for all file-content search modes |
| `ripgrep-all` | Extracted text from supported documents and archives. Requires `ripgrep` and the `rga-preproc` helper. |
| `pandoc` | Additional document extraction adapters for ripgrep-all |
| `ffmpegthumbnailer` | Filmstrip decoration for video thumbnails |

The search tools and their coverage are described in [Search and selection](../guide/search.md). For network mounting, see [Network locations](../guide/network.md).

The AUR recipe lists other runtime packages, including GVfs and its SMB, NFS, MTP, AFC and DNS-SD backends, UDisks, FFmpeg and Poppler, as package dependencies. The desktop session and the relevant service must still be available for a given integration to work.

Archive support also depends on the build including libarchive, zlib and liblzma. A build configured without the archive backend has no native archive commands; see [Archives](../guide/archives.md) for the format and encryption boundaries, [Installation and updates](../getting-started/installation.md) and [Known limitations](limitations.md).

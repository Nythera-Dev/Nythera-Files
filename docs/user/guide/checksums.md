# Checksums

## Calculate and save a checksum

Select one regular file and choose **Checksum…** from its context menu or Tools menu. The dialog can calculate and copy a digest, save it as a sidecar or add it to a checksum manifest. When a checksum has previously been saved for that path and algorithm, Files can retrieve it from its database; see [Configuration and storage](../reference/configuration-storage.md).

Manual checksum choices include SHA-256, SHA-384, SHA-512, BLAKE3, XXH3-128, MD5 and SHA-1. MD5 and SHA-1 are labelled legacy; XXH3-128 is non-cryptographic. Use a cryptographic algorithm such as SHA-256 to check file integrity. A match confirms the bytes produce the same digest; it does not establish who created the file or whether the original digest is trustworthy.

![Checksum dialogue showing a calculated SHA-256 digest and the Copy, Save Checksum and Verify controls](../../assets/images/nythera-files-checksums.png)

*A successful SHA-256 calculation for `Project-Bundle.tar.gz`.*

## Verify files and transfers

Verify a file against a pasted digest or a selected manifest. Manifest verification uses the selected algorithm and matching file entry; keep the manifest with the files it describes, because renaming or moving files can require updating its paths.

Files can also verify data during operations that copy file contents, including copies, duplicates and cross-filesystem moves. Enable **Verify transfer checksums** in Preferences → Advanced and choose SHA-256, SHA-384, SHA-512, BLAKE3 or XXH3-128. Transfer verification is off by default and does not apply to same-filesystem rename or move operations that do not copy file contents. A mismatch or read error is reported as an operation result.

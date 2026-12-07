# Properties and permissions

## Item details

Open Properties with `Alt+Enter` or from an item's context menu. Properties show the selected item's name, type, size and timestamps, with additional metadata when available. Folder-size calculation scans the folder tree and may take time on large or remote locations; it can report partial results if items are unreadable or change during the scan. See [Managing files and folders](managing-files.md) for selection and file actions.

For multiple selected items, Properties summarises the selection and supports the operations available for that selection. Some fields, such as a single filename or application association, apply only to one item. Details vary by selection type.

![General tab in Properties showing an archive’s file type, location, size and timestamps](../../assets/images/nythera-files-properties.png)

*General shows the archive’s details and the default application for its file type.*

## Permissions

The Permissions tab shows owner, group and permission bits. In an ordinary Properties window, **Apply** can request Polkit authorisation for eligible protected ownership or permission changes. This works without an Administrator Mode session. [Administrator Mode](../customisation/integrations.md) is available for broader supported privileged file operations.

Recursive permission changes are supported for directories. Recursive execute changes affect directory traversal and preserve the existing execute bits of regular files. Ownership changes cannot be applied recursively. Permission changes affect access for other applications and users.

![Permissions tab showing ownership and the read, write and execute controls for four selected files](../../assets/images/nythera-files-permissions.png)

*With several files selected, permission changes apply to the selection.*

## Application associations and protected files

Files does not elevate Open With association changes. The selected application association applies to the file type, rather than only the current item; see [Custom actions and integrations](../customisation/integrations.md). Protected files may use temporary copies and a Save Back operation where supported.

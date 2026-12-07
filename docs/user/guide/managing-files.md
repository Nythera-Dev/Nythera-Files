# Managing files and folders

## Selection and file actions

Select items with the pointer or keyboard. Use `Ctrl+A` to select all, `Ctrl+Shift+A` to clear the selection, and `Ctrl+Shift+I` to invert it. For more targeted selection, use [Search and selection](search.md).

`Ctrl+C`, `Ctrl+X` and `Ctrl+V` copy, cut and paste. Create a folder with `Ctrl+Shift+N`; the File menu also provides new empty files and available document templates. Rename a selected item with `F2`. Duplicate, create symbolic links, open the containing folder, follow a link target, or open items with another application from the menus or context menu where applicable. [Properties](properties.md) shows item details and permissions; [Wastebin and deletion](wastebin.md) explains reversible and permanent deletion.

## Transfers and history

Drag selected items to another folder or pane to transfer them. When moving between filesystems, Files copies items before removing them from the source. Directory merges can move items one at a time. If a later item fails or the move is cancelled, earlier items may already have been moved. Skipped items and items the move has yet to reach stay at the source.

Long transfers run as background operations with progress and controls to pause, resume or cancel where supported. Conflicts offer choices such as replace, keep both, skip or merge compatible directories. Undo and redo are available for supported operations; Files keeps a bounded per-window operation history. A failed or cancelled operation can leave already completed items in place, so check its result before retrying.

![Files compressing Render-Cache.bin with 175 MiB processed in the status bar](../../assets/images/nythera-files-operation-progress.png)

*An active compression job shows how much data Files has processed in the status bar.*

For selecting by filename patterns, use **Tools → Select by Pattern** (`Ctrl+S`). Pattern selection and search are separate features; [Search and selection](search.md) covers both.

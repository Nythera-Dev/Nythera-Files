# Search and selection

Press `Ctrl+F` to open search. Choose a scope such as the current folder and its subfolders, the current folder only, Home, local drives, all drives or a saved custom search. Scope and inclusion settings determine which mounted locations are searched; global search can include internal, removable and network filesystems, while system directories are excluded by default. Configure default scope and inclusion options in [Preferences → Search](../customisation/preferences.md).

## Filename search

Filename matching offers contiguous and fuzzy modes, plus include, exclude and exact-match controls. When `fzf` is installed and enabled, it supplies additional fuzzy matching. Search results can be sorted and displayed separately from the current folder view. The search panel provides recent queries when history is enabled.

## Content search

Enter the text in the content filter and select **Search** or press **Enter** to apply it. If the main Search field also contains a filename query, the results must match that query as well.

Every file-content search mode requires `ripgrep`. `ripgrep-all` and its `rga-preproc` helper add extracted text from supported documents and archives. Pandoc adds further document adapters. Basic filename search works without these tools or `fzf`. Files reports unsupported or partially searched items where it can detect them. See [Optional dependencies](../reference/optional-dependencies.md).

### Example: Find a phrase in Markdown files

1. Open the Notes folder, press `Ctrl+F` and choose **Current folder & subfolders**.
2. Enter `.md` in the main Search field and use **Contains** to narrow the filename results.
3. Open **Search filters**, enter `release checklist` in **File contents** and select **Search** or press **Enter**.

![Search scoped to Notes, with a .md filename query and a release checklist content filter](../../assets/images/nythera-files-search.png)

*Both filters apply. `Meeting-Notes.md` and `Release-Plan.md` match. `Reminder.txt` contains the phrase but fails the filename filter, while `Installation.md` matches the filename filter but lacks the phrase.*

## Custom scopes and pattern selection

Custom searches can include or exclude paths and set hidden-file, symlink and mount options. Manage them from the search controls or **Preferences → Search**. Searches can include mounted network locations; see [Network locations](network.md). To select files by wildcard or regular-expression patterns without searching contents, use **Select by Pattern** (`Ctrl+S`). For operations on the resulting selection, see [Managing files and folders](managing-files.md).

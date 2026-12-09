# Wastebin and deletion

`Delete` moves selected items to the Wastebin when their location supports trashing. The Wastebin appears in Places. Select an item there and choose **Restore** to return it to its original location. Its original parent directory must still exist. Use **Restore to…** to choose another destination. Restoring a directory cannot merge it into an existing directory. See [Managing files and folders](managing-files.md) for the other file actions.

### Example: Restore a file when its original folder is gone

Suppose you sent `Release-Notes.md` to the Wastebin from a Drafts folder that no longer exists. Open **Wastebin** in Places, select the file and choose **Restore to…**. Choose an existing folder such as Downloads. Files restores the item there under its original name.

## Emptying the Wastebin

Choose **Empty Wastebin** from the Wastebin entry or its menu to permanently remove its contents. Files asks for confirmation by default. Emptying can report partial failures; items that could not be removed remain available.

## Permanent deletion and cleanup

For mounted drives and network shares, Files can move items into the Wastebin on that filesystem when the move is permitted. If the mount's Wastebin is unavailable, Files may offer **Move to Home Wastebin** and show the estimated transfer size and available space. If permissions prevent the move, **Unable to Move to Wastebin** identifies the affected location.

Use `Shift+Delete` to permanently delete selected items without sending them to Wastebin. Permanent deletion cannot be undone. The **Permanently Delete…** option in the **Wastebin Unavailable** dialog also removes the items without sending them to any Wastebin.

In Administrator Mode tabs, Wastebin actions are disabled; `Delete` permanently deletes the selection after confirmation. Wastebin cleanup can also run automatically after a chosen retention period; configure this in [Preferences](../customisation/preferences.md).

# Network locations

## Browse network locations

Files browses network filesystems exposed through GIO/GVfs and the system's mounted-filesystem list. Install the relevant [GVfs backend](../reference/optional-dependencies.md) and connect or mount the share through your desktop's network browser or system tools. Once mounted, the location appears under Network or Devices in Places and can be opened like another folder. If the backend exposes an unmounted volume, Files may offer its mount action.

SMB/CIFS and NFS mounts are supported through the installed backends. Other protocols depend on the GVfs services available on the system. Files can mount, unmount or eject locations when the backend advertises the corresponding operation. Capacity information may not be available for every remote filesystem.

## Discovery and search limits

Files does not discover unmounted servers or enumerate network exports. Network access and authentication prompts are handled through GIO/GVfs; use the desktop's network tools to discover servers and set up saved connections. [Search](search.md) can include or exclude mounted network locations, and thumbnail generation on remote filesystems is separately configurable.

If a share is missing, check its mount and GVfs service; see [Troubleshooting](../reference/troubleshooting.md).

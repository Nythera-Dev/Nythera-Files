# Network locations

## Browse network locations

Choose **Browse Network** in Places to find devices on your local network. Switch between **Map**, **Grid** and **List**, or use the refresh button to scan again. The Map centres on your computer, and adapter badges show which interfaces discovered each device.

- In Map, scroll to zoom around the pointer and click-drag to pan.
- In Grid and List, hold **Ctrl** while scrolling to zoom. Files remembers each view's zoom level separately across restarts.
- In List, click a column heading to sort and click again to reverse the order. Drag a heading's divider to resize its column.

Select a device to see its addresses and available destinations in Preview. Activating a device with one filesystem destination opens it directly. When there are several destinations, choose one in Preview. Recognised routers can offer **Open Management Page**.

Right-click a device and choose **Rename Device…** to give it a custom label in all three views. Files remembers the label by MAC address, or by IP address when a MAC address is unavailable. **Clear Custom Label** restores the discovered name or IP address.

Network filesystems use GIO/GVfs. Install the relevant [GVfs backend](../reference/optional-dependencies.md) for the share you want to open. Mounted locations also appear under Network or Devices in Places and can be opened like other folders.

SMB/CIFS and NFS mounts are supported through the installed backends. Other protocols depend on the GVfs services available on the system. Files can mount, unmount or eject locations when the backend advertises the corresponding operation. Capacity information may not be available for every remote filesystem.

## Discovery and search limits

Discovery coverage depends on the active network interfaces, the responses available on your LAN and the optional discovery tools installed. GIO/GVfs handles network access and authentication. [Search](search.md) can include or exclude mounted network locations, and thumbnail generation on remote filesystems is separately configurable.

If a share is missing, check its mount and GVfs service; see [Troubleshooting](../reference/troubleshooting.md).

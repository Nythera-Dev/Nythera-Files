# Network locations

Choose **Network → Browse Network** in Places to open Network Explorer. It shows devices observed on your local network and the share or management destinations Files knows about. Select a device to see what is available before connecting.

## Discovery

Files starts a scan on launch and refreshes when you open Network Explorer. The address bar expands as the file view, Search and Split View controls slide out of the main toolbar. To scan again, use **Refresh** next to the address bar or press **F5**. A refresh reuses a scan already in progress, and there is no continuous polling.

The status bar shows the device count and scan progress. During a refresh, devices from the previous scan stay visible and new devices appear as results arrive. Devices missing from the new results drop out when the scan finishes.

Files uses Linux neighbour and routing information, WS-Discovery and locations reported by GVfs. Optional [Nmap and Avahi tools](../reference/optional-dependencies.md#network-discovery) extend coverage. Nmap finds hosts without scanning service ports. Avahi adds mDNS/DNS-SD advertisements, including browseable services when a device advertises them. Discovery runs without elevated privileges. If either optional tool is missing, the status bar shows **Reduced scan coverage**. Check **Settings → Integrations → Optional Dependencies** for details.

Files groups observations that appear to describe the same device and retains the addresses and adapters it knows about. A device can appear with no browseable shares. Firewalls, network segmentation, tools that are missing or inactive, and devices that are asleep or silent can all limit coverage.

## Views and device controls

Switch between **Map**, **Grid** and **List** above the device area. All three views use the same discovery results.

### Map

Your computer sits at the centre. Adapter badges indicate which interfaces found a device. The layout describes discovery from your computer and does not reconstruct physical cabling or switch connections. Scroll to zoom around the pointer and drag the map background to pan.

![Network Explorer Map with the local computer at the centre, adapter badges, and a selected router in the Device pane](../../assets/images/nythera-files-network-map.png)

### Grid

Grid shows each device as a card with its name or address, adapter and any available status. Hold **Ctrl** while scrolling to change the card scale.

![Network Explorer Grid showing device cards and the selected device’s details](../../assets/images/nythera-files-network-grid.png)

### List

List shows devices in columns for **Device**, **Address**, **MAC Address**, **Type**, **Status** and **Adapter**. Click a heading to sort, then click it again to reverse the order. Drag the divider between headings to resize a column. Hold **Ctrl** while scrolling to change the list scale. Files remembers Grid and List scale separately across restarts.

![Network Explorer List showing device addresses, types, status and discovery adapters](../../assets/images/nythera-files-network-list.png)

### Inspect or open a device

- **Click** a device to open its details in the **Device** pane. It shows available addresses, hostnames, MAC addresses, adapters and destinations.
- **Double-click** a device with one filesystem destination to open it. If several destinations are available, select one in the Device pane. Devices without a filesystem destination show their details.
- Choose **Open Management Page** when Files offers it for recognised infrastructure. The page opens in your default browser. A web service alone does not identify a device as infrastructure.
- Right-click a device and choose **Rename Device…** to label it across all three views. Files remembers the label by MAC address, or by IP address when a MAC address is unavailable. **Clear Custom Label** restores the discovered name or address.

## Browse and mount shares

- **SMB.** Select a server destination to list its shares, then open the share you need. Some devices also offer **Browse SMB Shares** in the Device pane. If you already know the address, enter `smb://server/` or `smb://server/share` in the location bar. Files prompts for credentials when the server requires them.
- **NFS.** Select an advertised NFS destination, or open an existing mount under **Network → NFS**. Files can reuse a matching system mount. An unmounted export requires the NFS GVfs backend and access granted by the server. Discovery cannot provide a complete inventory of a server’s exports.

Files uses GIO/GVfs to browse and mount remote locations. Already-mounted SMB and NFS shares appear in separate collapsible groups under **Network**. Use a mount’s context menu for the actions it supports, such as unmounting. Capacity figures depend on the mounted filesystem.

Use **Settings → Navigation** to control whether Network and capacity indicators appear in Places. Right-click a mount group and choose **Show hidden mounts** if a mounted location is missing from the sidebar. Discovery does not expand file search to unmounted devices. See [Search and selection](search.md) for mounted network locations and [Views and previews](views.md) for remote thumbnails.

For backend requirements and connection failures, see [Optional dependencies](../reference/optional-dependencies.md#network-discovery) and [Troubleshooting](../reference/troubleshooting.md#a-device-or-network-share-is-missing).

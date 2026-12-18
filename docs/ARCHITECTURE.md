# Nythera Files Architecture

This document records the subsystem structure, ownership boundaries, and dependency rules established by Refactor IV.

## Source layout

`src/core/` holds build metadata (`build_info.*`). All application and subsystem sources live under `src/filemanager/`, organised into 25 subsystem directories with zero implementation files directly in `src/filemanager/`:

```text
src/
├── core/
└── filemanager/
    ├── admin/         Privileged sessions, protocol, protected copies and mode policy
    ├── app/           Composition, process lifecycle, activation and session coordination
    ├── archive/       Archive capabilities, browsing integration, staging and publication
    ├── checksum/      Checksum calculation integration and stored results
    ├── config/        Persistence, runtime state, locking and preference sources
    ├── dialogs/       Modal hosting and specialised dialog presentation
    ├── directory/     Enumeration, monitoring, entries, sorting and directory queries
    ├── integrations/  Launching, associations, templates and custom actions
    ├── interaction/   Selection, inline editing, patterns and input routing
    ├── menus/         Menu construction, presentation, ordering and dispatch
    ├── navigation/    Location intent, history controls and navigation policy
    ├── network/       Network presentation, matching, discovery coordination and remote opening
    ├── operations/    Execution, queues, conflicts, history, verification and reporting
    ├── picker/        Portal transport, caller policy, acceptance and picker window
    ├── places/        Sidebar model, bookmarks, mounts and capacity
    ├── preview/       Preview pane, Quick Look, providers and thumbnail presentation
    ├── properties/    Properties UI, model, folder scanning, permissions and property operations
    ├── search/        Queries, scopes, discovery, filtering and search results
    ├── settings/      Settings presentation, categories and editing
    ├── transfer/      Clipboard, payloads, Wayland DnD and destination validation
    ├── ui/            Files-specific reusable presentation primitives
    ├── views/         List, Grid, Column, visual metadata and view preferences
    ├── wastebin/      Wastebin implementation, fallback and maintenance
    ├── window/        Main surface, chrome, status and decorations
    └── workspace/     Tabs, pane topology, focus and visual bindings
```

## Subsystem ownership map

| Subsystem | Owns | Must delegate |
|---|---|---|
| `app` | Composition, process lifecycle, activation and session coordination | Feature behaviour |
| `window` | Main surface, chrome, status and decorations | File and directory operations |
| `workspace` | Tabs, pane topology, focus and visual bindings | Enumeration and operation execution |
| `navigation` | Location intent, history controls and navigation policy | Directory loading |
| `directory` | Enumeration, monitoring, entries, sorting, directory queries and folder icon associations | Window presentation |
| `places` | Sidebar model, bookmarks, mounts and capacity | Network discovery |
| `views` | List, Grid, Column, visual metadata and view preferences | Directory ownership |
| `interaction` | Selection, inline editing, patterns and input routing | Backend mutation |
| `menus` | Menu construction, presentation, ordering and dispatch | Feature execution |
| `integrations` | Launching, associations, templates and custom actions | Core browsing |
| `search` | Queries, scopes, discovery, filtering and search results | General directory navigation |
| `network` | Network presentation, matching, discovery coordination and remote opening | Generic LAN discovery infrastructure |
| `preview` | Preview pane, Quick Look, providers and thumbnail presentation | Protected-copy creation |
| `transfer` | Clipboard, payloads, Wayland DnD and destination validation | Actual file copying or moving |
| `operations` | Execution, queues, conflicts, history, verification and reporting | Widget construction |
| `archive` | Archive capabilities, browsing integration, staging and publication | General file operation scheduling |
| `wastebin` | Wastebin implementation, fallback and maintenance | Generic operation scheduling |
| `admin` | Privileged sessions, protocol, protected copies and mode policy | Duplicate operation engine |
| `properties` | Properties UI, model, folder scanning, permissions and property operations | General application lifecycle |
| `checksum` | Checksum calculation integration and stored results | Application-wide dialog hosting |
| `config` | Persistence, runtime state, locking and preference sources | Settings UI construction |
| `settings` | Settings presentation, categories and editing | Independent persistence implementations |
| `dialogs` | Modal hosting and specialised dialog presentation | Feature policy and backend execution |
| `picker` | Portal transport, caller policy, acceptance and picker window | Duplicate general browser infrastructure |
| `ui` | Files-specific reusable presentation primitives | Feature state and generic Lib infrastructure |

## Ownership by lifetime

| Lifetime | Appropriate owner |
|---|---|
| Process | Application composition, services and logging |
| Window | Workspace, menus, navigation controls, status, appearance |
| Logical tab | Split topology and tab presentation |
| Pane | Directory session, selection, browsing state, search and admin context |
| Operation | Request, progress, cancellation, conflict and result |
| Dialog | Form state, validation and temporary UI references |
| Asynchronous request | Origin identity, generation, cancellation and completion |

## Dependency rules

1. Subsystem controllers receive narrow dependencies and explicitly defined callbacks (or grouped command structs).
2. Extracted controllers must not retain a `FileManager&` merely to access unrelated application state.
3. Backend implementations (`operations/`, `archive/` backend, `wastebin/`, `admin/` protocol/helpers, `properties/property_operations.*`) must not depend on `ui/`, `render/`, or `wayland/` headers.
4. Asynchronous work must identify its originating owner and reject stale completions via generation/alive guards.
5. State and the behaviour responsible for maintaining it move together.
6. Menu and shortcut execution share feature-owned availability decisions.
7. Adding feature-specific state or new members to `FileManager` requires explicit maintainer approval and an application-wide ownership justification (see `AGENTS.md`).

## NytheraLib boundary

Nythera Files remains a standalone application with no build-time or mandatory runtime dependency on Nythera Shell. Generic Wayland, rendering, input, tooltip, metadata, thumbnail, and display-formatting infrastructure lives in **NytheraLib**. Application-specific navigation, File Picker policy, pane/workspace state, file operation semantics, Administrator Mode, configuration persistence, and Files-specific chrome/artwork remain in Files.

Files Properties and Settings consume NytheraLib’s detached window host. Files persists each role in its existing runtime state and owns the scene content, file mutations, tab and focus state and deferred close decisions.

Files browser infrastructure (`PlacesSidebarController`, `PickerWindow`, `FileListHeaderController`, `MainWindowController` / `PreviewController` dividers, `FilePreview`, and `NetworkDevicePreview`) delegates generic sidebar sections/navigation rows, sortable/resizable/reorderable table headers, split-pane dividers, view selection, and docked preview framing to NytheraLib `ui/views/*.h`, while keeping `VirtualGridView`, `PlacesModel`, `ViewColumns`, `ThumbnailService`, Quick Look, and portal policy in Files.

Files `SettingsWindow` and `settings_presentation.h` delegate two-pane framing, global Settings search, collapsible card disclosure, and navigation/scroll targeting to NytheraLib `ui/settings/*.h`, while keeping `SettingsCategory`, `filesConfigSchema()` resets, `FolderViewTarget` Configure View, and `FileManagerSettings` persistence in Files.

## Principal component ownership

The table below reflects the actual source layout under `src/filemanager/`. Where a component's physical location differs from the subsystem that logically owns or presents it, both are noted.

| Subsystem | Principal components (verified against `src/filemanager/`) |
|---|---|
| `app` | `FileManager`, `SessionController`, `FileManagerBus`, `InstanceCoordinator`, `GioPollSource` |
| `window` | `MainWindowController`, `StatusBarController`, `FilesAppearanceController`, `files_window_chrome`, `window_decorations` |
| `workspace` | `TabManager`, `WorkspaceController`, `TabBarController`, `BrowserTab`, `PaneViewAdapter`, `split_layout` |
| `navigation` | `NavigationController`, `AddressBarMenuController`, `address_bar`, `file_breadcrumbs`, `path_autocomplete` |
| `directory` | `DirectorySession`, `PathResolutionCache`, `file_entry_info`, `file_sort`, `folder_size`, `FolderIconStore`, `FolderIconService` |
| `places` | `PlacesSidebarController`, `PlacesModel`, `mount_backends` (`ManagedMount`), `mount_prompt_helper` (dialog UI physically in `dialogs/mount_prompt_dialog.*`) |
| `views` | `ViewPreferencesController`, `ColumnMetadataController`, `FileListHeaderController`, `FolderColumns`, `ViewColumns` |
| `interaction` | `FileSelectionController`, `InlineEditController`, `InputRouter`, `PatternSelection`, `application_shortcuts` |
| `menus` | `FileMenuController`, `menu_id` (`menu_ids.h`), `file_view_menu`, `context_menu_layout` |
| `integrations` | `FileLaunchController`, `custom_actions` (`CustomAction`), `document_templates`, `application_associations`, `external_tools` |
| `search` | `SearchController`, `SearchBarController`, `FileSearchSession`, `SearchHistoryStore`, `FzfSearch`, `RecursiveFileDiscovery`, `search_scope` (`OpenSearchPath`), `search_filters` |
| `network` | `NetworkBrowserController`, `NetworkDiscoveryController`, `GvfsShareOpener`, `NetworkExplorerView`, `NetworkRadialCanvas`, `NetworkDevicePreview` (physically in `network/`, presented via `preview`) |
| `preview` | `PreviewController`, `FilePreview`, `preview_content`, `thumbnail_provider`, `provider_process` (logically presents `network::NetworkDevicePreview` from `network/`) |
| `transfer` | `FileClipboardController`, `FileTransferController`, `DragPreviewRenderer`, `FileTransferPayload` |
| `operations` | `FileOperationManager`, `TransferReportController`, `OperationHistory`, `JobViewReporter`, `file_operation_engine`, `transfer_verification` (conflict & progress dialog UIs physically in `dialogs/conflict_dialog_controller.*` and `dialogs/progress_window.*`) |
| `archive` | `ArchiveController`, `archive_backend` (`archive::*`), `archive_operation_executor`, `file_archive_actions` |
| `wastebin` | `WastebinMaintenanceController`, `wastebin_operations` (`wastebin::Backend`, `wastebin::AutoCleanupBackend`), `wastebin_fallback` (fallback dialog UI physically in `dialogs/trash_fallback_dialog.*`) |
| `admin` | `AdminModeController`, `ProtectedFileManager`, `AdminSessionClient`, `admin_helper_session`, `admin_operation_executor`, `admin_protocol` |
| `properties` | `PropertiesWindow`, `PropertiesSessionController`, `PropertiesFolderScanner`, `PropertiesModel`, `PropertiesTabBuilder`, `property_operations`, `property_metadata`, `property_permissions` |
| `checksum` | `checksum` calculation helpers, `checksum_store` (`ManifestEntry`) (`ChecksumDialogController` physically in `dialogs/checksum_dialog.*`) |
| `config` | `FileManagerSettings`, `FilesRuntimeState`, `recent_activity_store`, `runtime_file_lock`, `configuration_notice` |
| `settings` | `SettingsWindow`, `settings_pages` (`SettingsPageContext`), `diagnostic_report`, `optional_dependencies`, `configure_view` |
| `dialogs` | `ModalDialogHost`, `HelpDialogController`, `CustomSearchDialogController`, `CompressionDialogController`, `SymlinkDialogController`, `IntegrationDialogController`, `CustomActionDialogController`, `ContextMenuDialogController`, plus dialog hosts for other subsystems (`ChecksumDialogController`, `ConflictDialogController`, `ProgressWindow`, `mount_prompt_dialog`, `trash_fallback_dialog`) |
| `picker` | `PickerWindow`, `FileChooserService`, `FileChooserCall`, `chooser_policy` (`SaveTargets`), `FileFilter` |
| `ui` | `standard_toggle` (`StandardToggleProps`), `byte_size_format` |

## Dependency direction

Dependencies generally flow from application composition towards subsystem controllers, domain models and backends. Subsystems may collaborate directly through narrow, explicitly declared dependencies while respecting ownership boundaries and avoiding circular dependencies.

The diagram below is an illustrative overview of typical dependency flow rather than a rigid layered architecture:

```text
app (FileManager composition root)
 │
 ▼  narrow interfaces, dependencies & grouped callbacks
controllers (window, workspace, navigation, interaction, menus, preview, search, dialogs, ...)
 │   (direct sibling collaboration via narrow, explicit dependencies)
 ├──▶ domain models & state (BrowserTab, DirectorySession, FileManagerSettings, PlacesModel, PropertiesModel)
 │
 ▼  narrow operation contexts & callbacks (no ui/, render/, wayland/ in backends)
backends (operations, archive backend, wastebin, admin protocol/helpers, property_operations)
```

- Controllers must depend on narrow interfaces and values rather than `FileManager`, and may collaborate directly with other subsystems only through explicitly declared narrow dependencies without introducing cycles.
- Backend families must remain independent of presentation (`ui/`, `render/`, `wayland/`).
- Minimise header dependencies through forward declarations and appropriate ownership mechanisms. Choose value or indirect ownership according to component lifetime, semantics and dependency requirements.

## Testing boundaries

- **Fixture isolation:** All filesystem and service tests must isolate `HOME`, `NYTHERA_{CONFIG,STATE,DATA}_HOME`, `XDG_{CONFIG,STATE,DATA,CACHE}_HOME`, set `GIO_USE_VFS=local`, and disable or privately isolate `DBUS_SESSION_BUS_ADDRESS`. Wastebin tests must use injected isolated `WastebinBackend` instances or fail-closed isolated Trash environments.
- **Component-first testing:** Prefer testing subsystem behaviour directly through the owning controller, model, or backend rather than adding new `FileManager`-rooted integration tests when an isolated component test suffices.
- **Test seams vs public API:** Only expose public methods when they represent cohesive domain behaviour or existing narrow configuration seams (such as `PathResolutionCache::clear()`, `PreviewController::dividerVisible()`, or `AdminModeController::setUnprivilegedDirectoryAccessibleHook()`). Do **not** add production-facing test-only mutators solely to eliminate `FileManagerTestAccess`; keep `FileManagerTestAccess` where tests require internal hook injection or private widget/timing state inspection, and justify any new friendship declaration.

## Related subsystem documentation

- [Conflicts](FILE-MANAGER-CONFLICTS.md)
- [Places](FILE-MANAGER-PLACES.md)
- [Properties](FILE-PROPERTIES.md)
- [Archives](FILE-MANAGER-ARCHIVES.md)
- [Native File Picker](FILE-PICKER.md)

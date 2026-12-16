# Nythera Files — Refactor IV architectural audit

**Audited revision:** `dev` · `aab09d4` · v0.4.0

**Scope:** Current implementation, repository history, predecessor Shell implementation, Knowledge Base, architectural guardrails, build system and automated tests.

The investigation was entirely read-only. I used three Luna Fast subagents for independent investigation and verified the significant findings against the source.

No files, documentation, branches or repository state were modified. No builds, tests or applications were launched.

---

## 1. Executive assessment

Nythera Files has a sound underlying architecture following its previous refactors. The main problem is that subsequent feature development has gradually returned responsibility to `FileManager`, while the physical organisation of the source tree has failed to keep pace with the application's growth.

**Refactor IV should address both problems together.**

| Area | Assessment | Priority |
|---|---|---|
| Source directory organisation | Substantially outgrown the current structure | Mandatory |
| `FileManager` responsibility | Excessive application and presentation ownership | Critical |
| Split-pane architecture | Good underlying model, excessively coupled presentation | Critical |
| Controller interfaces | Excessive callback dependency surfaces | High |
| Navigation ownership | Fragmented across unrelated implementations | High |
| View and preference management | Distributed across several owners | High |
| File operation architecture | Fundamentally sound, remaining orchestration congestion | Medium |
| File Picker | Good reuse with opportunities for further consolidation | Medium |
| Code duplication | Several concrete, worthwhile consolidation opportunities | Medium |
| Automated regression coverage | Extensive, with considerable internal coupling | High |
| NytheraLib boundary | Generally appropriate | Preserve |

I recommend a **behaviour-preserving architectural refactor**, with no visual redesign, filesystem semantics changes, configuration migration or mandatory NytheraLib changes.

The objective should be to make the next major feature straightforward to place, implement and test without expanding `FileManager` again.

---

## 2. Current implementation

### Source inventory

The current tracked `src/` tree contains:

| Metric | Current value |
|---|---:|
| Total tracked source-tree files | 292 |
| C++ source and header files | 290 |
| Physical C++ source/header lines | 89,039 |
| Files directly under `src/filemanager/` | 191 |
| Existing FileManager subsystem directories | 6 |
| Automated test source files | 64 |
| Configured Meson test cases | 71 |

Approximately **66% of the FileManager source tree remains in one directory**.

```text
src/
├── core/                       2
└── filemanager/              191
    ├── archive/               13
    ├── dialogs/               25
    ├── network/               17
    ├── picker/                10
    ├── preview/               10
    └── settings/              24
```

The existing subsystem directories demonstrate that the project has already adopted subsystem-based organisation in places. Refactor IV should complete that transition consistently.

### Largest implementation files

| File | Lines | Assessment |
|---|---:|---|
| `file_manager.cpp` | 5,947 | Multiple unrelated responsibilities |
| `properties_window.cpp` | 3,434 | UI, asynchronous work and operation coordination |
| `file_menu_controller.cpp` | 2,577 | Broad command and menu responsibility |
| `file_manager_settings.cpp` | 2,172 | Extensive but largely cohesive persistence |
| `file_operation_engine.cpp` | 2,116 | Multiple execution families |
| `picker/service.cpp` | 1,997 | Portal service and browser window implementation |
| `file_operation_manager.cpp` | 1,904 | Scheduling, execution coordination and completion |
| `admin_session_client.cpp` | 1,704 | Complex privileged session lifecycle |
| `admin_helper_session.cpp` | 1,550 | Privileged session implementation |
| `directory_session.cpp` | 1,529 | Multiple browsing backends |
| `admin_protocol.cpp` | 1,515 | Protocol implementation |
| `file_transfer_controller.cpp` | 1,509 | Drag-and-drop implementation |
| `wastebin_operations.cpp` | 1,370 | Dedicated operation family |
| `fs_compat.cpp` | 1,261 | Filesystem compatibility |
| `places_sidebar.cpp` | 1,200 | Sidebar and mount interaction |

File size is useful for identifying investigation targets. Ownership, dependency direction and lifecycle complexity determine whether extraction is justified.

---

## 3. Refactoring history and architectural drift

### Previous architectural work

I traced the implementation back into the predecessor Nythera Shell repository, including the period before Files became standalone.

| Revision | Architectural significance |
|---|---|
| `ceea83de7` | Asynchronous lifetime, atomic move and cross-filesystem recovery work |
| `5f600adce` | Removal of blocking filesystem queries from the UI thread |
| `926e8a6b5` | F-11 decomposition of `FileManager` into eight structural components |
| `ca8827fc9` | Tabs and Administrator Mode integration |
| `9d422a2ac` | Extraction of the shared operation engine |
| `801c8efd0` | Administrator operations routed through shared execution |
| `a7c7be3` | Standalone Nythera Files extraction |
| `528baf8` | Architectural guardrails documented |
| `60bb124` / `c144092` | Architectural cleanup roadmap, Stages 0–10 |
| `b5cbaeb` | Breadcrumb menu controller extraction |
| `c370e07` | Shared address bar adopted by the File Picker |

The two Stages 0–10 commits represent reconciled repository histories. Their `src/` trees are identical.

The [original architectural cleanup issue #21](https://github.com/Nythera-Dev/Nythera-Files/issues/21) records the completion of Stages 0–10, including selection, clipboard, launch, menu, search and dialog controllers, operation history, JobView reporting and path resolution.

It also records two important qualifications:

- The original Stage 11 Lib ownership review and coordinated compatibility validation were not independently verified.
- Properties model and asynchronous extraction remained deliberately deferred.

I found evidence of these architectural milestones, although the repository history does not consistently label them Refactor I, II and III. I have therefore used the identifiable commits as the historical baseline.

### Quantifying the regrowth of FileManager

The original F-11 refactor reduced the predecessor `file_manager.cpp` from **8,727 to 2,971 lines**.

The subsequent standalone cleanup also achieved a substantial reduction.

I measured the current implementation and historical revisions using the same method, counting the implementation files containing `FileManager::` definitions.

| Revision | Main `.cpp` | Header | Implementation units | Combined implementation lines |
|---|---:|---:|---:|---:|
| Before Stages 0–10 | 5,599 | 679 | 11 | 8,356 |
| After Stages 0–10 | 4,365 | 757 | 6 | 5,586 |
| Stage 6D settings | 5,156 | 939 | 8 | 6,953 |
| Split panes | 5,436 | 991 | 9 | 8,047 |
| Column View | 5,535 | 997 | 9 | 8,164 |
| Native File Picker | 5,392 | 1,006 | 9 | 8,198 |
| Network Explorer | 5,820 | 1,086 | 9 | 8,773 |
| **Current** | **5,947** | **1,098** | **10** | **8,954** |

Since the architectural cleanup:

- Main implementation size increased **36%**.
- Header size increased **45%**.
- Combined implementation size increased **60%**.
- Distinct `m_` identifiers referenced in the header increased from 113 to 182.

The combined implementation is now larger than immediately before the previous cleanup.

This is particularly significant because the existing architectural guardrails already explicitly address this problem.

> Splitting member definitions across translation units leaves ownership with `FileManager`.

[AGENTS.md, lines 23–29](AGENTS.md#L23-L29)

### Why the drift occurred

The recent features generally have sensible lower-level implementations. Their integration has repeatedly introduced additional state, UI references, event handling and policy into the application coordinator.

Examples include:

- Split panes introduced a workspace implementation owned by `FileManager`.
- Network Explorer introduced window-wide device selection and asynchronous SMB presentation state.
- Settings introduced substantial preference application and persistence logic.
- Archive support introduced a specialised compression dialog inside a `FileManager` implementation unit.
- Column View introduced further active-pane and view-state coordination.
- Transfer improvements introduced status presentation and throttling state.

The architectural guardrails describe the desired outcome well. The missing element is an explicit ownership map that tells developers where those new responsibilities belong.

---

## 4. FileManager responsibility audit

### Current ownership

`FileManager` currently spans ten implementation units.

| Implementation | Lines | Actual responsibility |
|---|---:|---|
| `file_manager.cpp` | 5,947 | Application, window, input, navigation, operations, presentation |
| `file_manager_split.cpp` | 970 | Workspace construction, layout and interaction |
| `file_manager_archive.cpp` | 665 | Archive navigation, export, actions and compression dialog |
| `file_manager_preferences.cpp` | 501 | Startup, session persistence, activation, history, shutdown |
| `file_manager_search.cpp` | 278 | Search lifecycle, policy, selection and thumbnails |
| `file_manager_preview.cpp` | 198 | Preview selection, thumbnail policy and cache |
| `file_manager_preview_pane.cpp` | 137 | Preview layout and resizing |
| `file_manager_quick_look.cpp` | 120 | Quick Look workflow |
| `file_manager_transfer_report.cpp` | 91 | Transfer report actions and retries |
| `file_manager_address_bar.cpp` | 47 | Address bar integration |

Several filenames no longer accurately describe their contents. For example, `file_manager_preferences.cpp` owns external activation and application shutdown, while `file_manager_archive.cpp` implements ordinary Back, Forward and Up navigation.

### Dependency surface

Static inspection found:

| Dependency measure | Count |
|---|---:|
| Direct FileManager-local header includes in `file_manager.h` | 52 |
| Transitively reachable FileManager headers | 95 |
| `FileMenuController::Callbacks` function declarations | 81 |
| `TabManager::Callbacks` function declarations | 34 |
| Production headers granting `FileManagerTestAccess` friendship | 22 |
| Test files defining `FileManagerTestAccess` | 24 |

The local header dependency graph contains no include cycles. The major problem is the breadth of dependencies and behavioural coupling through callbacks.

The [FileMenuController constructor](src/filemanager/menus/file_menu_controller.h#L132-L139) additionally accepts fifteen direct service/controller references alongside its callback structure.

This demonstrates that controller extraction alone has not consistently resulted in encapsulation.

### Responsibilities that should remain

`FileManager` should ultimately own:

- Application composition and dependency construction.
- Main event-loop coordination.
- Application-wide startup and shutdown sequencing.
- Registration and removal of global integration hooks.
- High-level coordination between independently owned subsystems.

Everything else should have a clearly identified reason to reside there.

---

## 5. Recommended controller changes

### 5.1 WorkspaceController — highest priority

**Extract from `FileManager`.**

The existing `TabManager`, `BrowserTab`, `DirectorySession` and `SplitLayout` provide a strong foundation.

The remaining problem is presentation ownership.

[FileManager header, lines 770–849](src/filemanager/app/file_manager.h#L770-L849) contains:

- `PaneSlot`
- `SplitDividerSlot`
- `ActiveSplitResize`
- `SplitDividerClick`
- Active pane slot and hover state
- Pane adapters and header associations
- Divider geometry and animation state
- Split workspace construction and interaction methods

[FileManager split implementation](src/filemanager/workspace/file_manager_split.cpp#L146) owns almost the entire visual workspace.

The nested [FileManager::Adapter](src/filemanager/app/file_manager.cpp#L165-L355) also retains a reference to the complete application coordinator and accesses numerous unrelated members.

**Proposed ownership**

| Component | Responsibility |
|---|---|
| `TabManager` | Logical tabs, pane topology, activation and closed-tab history |
| `BrowserTab` | Individual browsing context and per-pane state |
| `DirectorySession` | Directory contents, navigation history and enumeration |
| `SplitLayout` | Geometry and split-tree calculations |
| `WorkspaceController` | Pane slots, bindings, layout, focus and divider interaction |
| `PaneViewAdapter` | Rendering and binding listing items |

The workspace should supply an explicit active-pane interface to consumers.

At present, slot zero receives special treatment through `m_listHeader`, while `m_grid` is reassigned according to the active pane. Menu and search controllers also retain fallback header references.

See [split bindings](src/filemanager/workspace/file_manager_split.cpp#L665-L697), [menu header access](src/filemanager/menus/file_menu_controller.h#L235-L239) and [search header access](src/filemanager/search/search_bar_controller.h#L131-L135).

Removing these parallel access paths would substantially improve clarity.

Preserve all existing four-pane, independent navigation, Administrator Mode, Column View and cross-pane operation semantics.

### 5.2 NavigationController

**Consolidate fragmented navigation policy.**

Navigation currently resides in:

- [Inline navigation in `file_manager.h`](src/filemanager/app/file_manager.h#L137-L155)
- [Archive implementation](src/filemanager/archive/file_manager_archive.cpp#L99-L128)
- [History and autocomplete in preferences](src/filemanager/app/file_manager_preferences.cpp#L435-L501)
- [Location editing and clipboard handling](src/filemanager/app/file_manager.cpp#L4191-L4270)
- [Address bar integration](src/filemanager/navigation/file_manager_address_bar.cpp)
- Network destination handling
- Tab callbacks and external activation

The existing `AddressBar` and `AddressBarMenuController` are good examples of appropriately extracted components. Retain them.

A new navigation controller should own:

- Navigation eligibility and special-location policy.
- Back, Forward, Up and history menus.
- Location edit lifecycle and autocomplete.
- Location clipboard request generations.
- Address bar context and destination routing.

`DirectorySession` should retain actual navigation history and enumeration.

The distinction matters because the main browser and File Picker share controls while retaining different navigation policies.

### 5.3 ViewPreferencesController

**Extract the application of view preferences.**

[FileManager, lines 2566–3076](src/filemanager/app/file_manager.cpp#L2566-L3076) contains substantial preference application, directory overrides, persistence and view restoration.

Further logic appears in [view mode and scaling](src/filemanager/app/file_manager.cpp#L4083-L4190).

The proposed controller should own:

- Applying view defaults.
- Directory-specific preferences.
- List, Grid and Column transitions.
- Search-specific view presentation.
- Zoom, sorting and column persistence.
- Preference changes affecting existing panes.

Keep TOML parsing and storage in `FileManagerSettings`.

The [agreed Column View behaviour](../nythera-knowledge-base/files/decisions.md#column-view-per-directory-view-preferences--agreed-9-december-2026) is particularly important. Single-click browsing must retain Column View without overwriting stored directory preferences.

### 5.4 PreviewController

**Consolidate existing preview orchestration.**

Three separate implementations provide approximately 455 lines of `FileManager` preview behaviour.

Move their state and coordination into a controller owning:

- Preview pane attachment and resizing.
- Selection preview synchronisation.
- Quick Look lifecycle.
- Preview mode transitions.
- Thumbnail subscription lifecycle.
- File versus network preview presentation.

Retain `FilePreview`, `NetworkDevicePreview` and provider implementations as specialised components.

Cache inspection and maintenance belong with settings/cache services rather than visual preview ownership.

Preserve protected-copy handling and persistent-cache restrictions.

### 5.5 StatusBarController

**Extract status presentation and transfer feedback.**

Relevant implementation:

- [Status calculation and layout](src/filemanager/app/file_manager.cpp#L3268-L3591)
- [Status row construction](src/filemanager/app/file_manager.cpp#L4277-L4368)
- [Transfer throttling state](src/filemanager/app/file_manager.h#L899-L921)

This controller should own:

- Status messages and expiry.
- Selection summaries.
- Capacity presentation.
- Network coverage presentation.
- Transfer progress, rate, verification and throttling.

Reuse `StatusSelectionSize`, `TransferRates` and the existing operation manager.

The secondary `ProgressWindow` should remain independent because its window lifecycle differs.

### 5.6 ArchiveController and CompressionDialogController

**Separate archive workflow from specialised dialog construction.**

[FileManager archive implementation](src/filemanager/archive/file_manager_archive.cpp#L129-L665) currently combines temporary materialisation, member activation, clipboard export, compression, extraction and dialog layout.

The compression dialog alone occupies approximately 330 lines.

Introduce:

- `ArchiveController` for browser-facing archive workflows, temporary resources, action dispatch and request generations.
- `CompressionDialogController` for form state, validation, controls and `ModalDialogHost::CustomContent`.

The existing archive backend remains responsible for validation, staging, codec handling and publication.

This directly implements the existing specialised-dialog guardrail.

### 5.7 NetworkBrowserController

**Consolidate Network Explorer interaction state.**

The `network/` subsystem already contains useful separation between discovery, presentation, matching, radial layout and share opening.

However, `FileManager` retains network selection, labels, preview status, enumeration flags, zoom and device activation.

See [network interaction](src/filemanager/app/file_manager.cpp#L5756-L5947) and [network state](src/filemanager/app/file_manager.h#L873-L881).

A browser-facing controller should coordinate these components while preserving `NetworkDiscoveryController` as the discovery owner.

#### Specific asynchronous risk

The SMB share completion callback updates `m_enumeratingNetworkSmb` and `m_networkPreviewStatus` before checking whether the selected device still matches the original request.

[SMB enumeration callback](src/filemanager/app/file_manager.cpp#L5912-L5941)

Additionally, destination opening navigates through whichever browsing context is active when the asynchronous callback completes.

[Network destination opening](src/filemanager/app/file_manager.cpp#L5876-L5894)

These are credible stale-completion risks. I have not reproduced a runtime failure.

Refactor IV should establish request identity using the originating pane, navigation generation and selected device where applicable.

Preserve the existing progressive discovery behaviour that retains completed results until refresh completion.

### 5.8 InlineEditController

**Consolidate creation and rename presentation.**

Current ownership includes:

- [Inline rename](src/filemanager/app/file_manager.cpp#L1394-L1557)
- [New-item creation](src/filemanager/app/file_manager.cpp#L2364-L2445)
- Pending create requests.
- Rename targets.
- Deferred refresh.
- Editor input areas and cancellation.

This is a cohesive asynchronous state machine that currently spans `FileManager` state, operation callbacks and tab switching.

Keep filename validation and mutation execution in their existing dedicated implementations.

### 5.9 WindowController and SessionController

Separate two currently intertwined lifecycles.

| Controller | Ownership |
|---|---|
| `MainWindowController` | Main surface, decoration policy, chrome, movement, resizing and window controls |
| `SessionController` | Startup locations, session restoration, external activation, recent activity and close policy |

Relevant source includes [window construction and decorations](src/filemanager/app/file_manager.cpp#L3599-L3813) and [preferences/session implementation](src/filemanager/app/file_manager_preferences.cpp#L31-L404).

The application event loop and final shutdown coordination should remain in `FileManager`.

### 5.10 Input and command routing

[Pointer dispatch](src/filemanager/app/file_manager.cpp#L4829-L5202) and [keyboard and shortcut dispatch](src/filemanager/app/file_manager.cpp#L5281-L5682) together contain hundreds of lines of cross-subsystem decisions.

Introduce a focused input router after workspace and navigation ownership have stabilised.

It should coordinate event precedence and delegate actions to the responsible owners.

Do not introduce a universal command bus. The existing shortcut definitions, menu IDs and controller methods already provide most of the necessary infrastructure.

---

## 6. Existing controllers worth consolidating

### FileMenuController

The current controller should continue owning popup lifecycle, menu construction and interaction.

Its command dependency surface needs reducing.

I recommend grouping behaviour into focused command interfaces covering:

- Navigation and tabs.
- Selection and file actions.
- View actions.
- Archive actions.
- Window and application actions.

Menu construction should consume the same availability and execution decisions as keyboard shortcuts where their semantics match.

Preserve the existing persistent menu IDs, custom action identifiers, disabled states and user-configured ordering.

### SearchBarController

The search bar currently owns its visual interaction while much of search coordination remains in [file_manager_search.cpp](src/filemanager/search/file_manager_search.cpp).

Move search activation, query lifecycle, scope changes, search-specific selection restoration and thumbnail orchestration into a coherent search controller.

Retain separate responsibility for:

- Search bar UI.
- `FileSearchSession` execution.
- Search scope planning.
- Content extraction.
- Search history.
- Search settings persistence.

Select by Pattern should remain a separate selection feature.

### Clipboard and drag-and-drop

Keep `FileClipboardController` and `FileTransferController` separate.

Their asynchronous interactions and Wayland lifecycles differ significantly. Shared payload, path and destination policy should be consolidated underneath them.

### Administrator Mode

`ProtectedFileManager` currently owns protected copies and thumbnails. Administrator Mode entry, exit and presentation remain in [FileManager](src/filemanager/app/file_manager.cpp#L3814-L4048).

Introduce an `AdminModeController` for session transitions, navigation restrictions, expiry handling and application-facing state.

Preserve the existing session client, protocol, helper and shared engine architecture.

### PropertiesWindow

The previous cleanup deliberately deferred this area.

The current implementation contains independently identifiable work involving [folder scanning](src/filemanager/properties/properties_window.cpp#L493-L794), asynchronous metadata, permissions, account choices and ownership operations.

Properties refactoring is approved for Phase 8. Extract scanning and asynchronous model ownership separately from the core `FileManager` work because the Properties window has its own lifecycle and regression risks.

---

## 7. Code duplication and shared functionality

I compared repeated implementation sequences and examined their surrounding behaviour.

| Duplication | Evidence | Recommendation |
|---|---|---|
| Directory path normalisation | [Clipboard:14](src/filemanager/transfer/file_clipboard_controller.cpp#L14-L24), [Transfer:28](src/filemanager/transfer/file_transfer_controller.cpp#L28-L38) | Extract a single transfer path helper |
| Pane invalidation loops | [Header:937](src/filemanager/app/file_manager.h#L937-L948), [Header:1011](src/filemanager/app/file_manager.h#L1011-L1024) | Centralise in `WorkspaceController` |
| Active list-header fallback | [Menu:237](src/filemanager/menus/file_menu_controller.h#L237), [Search:133](src/filemanager/search/search_bar_controller.h#L133) | Supply a single active-pane accessor |
| Mount prompt conversion | [Places:626](src/filemanager/app/file_manager.h#L626-L648), [Network:738](src/filemanager/app/file_manager.h#L738-L751) | Share provider-to-dialog conversion while preserving action styles |
| Network ASCII folding | [Mount matching:12](src/filemanager/network/network_mount_matching.cpp#L12-L18), [Share opener:9](src/filemanager/network/gvfs_share_opener.cpp#L9-L15) | Reuse a network text helper |
| Locked history updates | [Recent activity:137](src/filemanager/config/recent_activity_store.cpp#L137-L146), [Search history:113](src/filemanager/search/search_history_store.cpp#L113-L122) | Share lock/reload/mutate/save sequencing |
| Window event forwarding | Main, progress, modal, settings and picker windows | Review reusable forwarding primitives |
| Resize cursors and geometry | [Properties:3023](src/filemanager/properties/properties_window.cpp#L3023), [Modal host:1027](src/filemanager/dialogs/modal_dialog_host.cpp#L1027) | Consolidate compatible window utilities |

### Duplication requiring restraint

The following should not automatically be merged:

- Recursive measurement, deletion and copying.
- Normal and Administrator Mode transport.
- Wastebin maintenance and interactive Wastebin operations.
- Browser and File Picker acceptance logic.
- Search selection and ordinary browsing selection.
- Archive publication and normal file replacement.

These implementations have materially different cancellation, error, safety or persistence semantics.

For example, `measureTree`, `removeTree` and `copyTreeImpl` in [file_operation_engine.cpp](src/filemanager/operations/file_operation_engine.cpp#L282) share traversal concepts, but their execution requirements differ. Extract common enumeration mechanics only where equivalence is demonstrated.

---

## 8. File operation and backend architecture

This is one of the strongest parts of the current architecture.

The previous work established a shared execution engine, privileged session transport, dedicated archive implementation, filesystem compatibility layer and Wastebin operation family.

Preserve that structure.

The remaining concentration is [FileOperationManager::worker](src/filemanager/operations/file_operation_manager.cpp#L1127-L1599), which coordinates:

- Properties operations.
- History replay.
- Administrator protocol events.
- Archive compression and extraction.
- Local execution.
- Wastebin maintenance.
- Interactive Wastebin operations.

`FileOperationManager` should retain scheduling, cancellation, queues, lifecycle, worker ownership and completion publication.

Family-specific execution can progressively move behind narrow backend interfaces.

### Concrete dependency improvement

[FileOperationManager](src/filemanager/operations/file_operation_manager.h#L4-L12) includes `tab_presentation.h` to obtain `TabId`.

[tab_presentation.h](src/filemanager/workspace/tab_presentation.h#L3-L22) also brings presentation types, palette, styling, breadcrumbs and view columns into that dependency path.

Extract a small `tab_id.h` containing the identity type and invalid sentinel.

This would remove an unnecessary presentation dependency without altering the operation contract.

### Existing safeguards to preserve

The Knowledge Base records several important accepted decisions:

- One normal/admin operation engine.
- Staged archive publication.
- Existing overwrite and replacement semantics.
- The accepted filesystem compatibility fallback race.
- Per-mount Wastebin behaviour.
- The known SMB directory-symlink limitation.

See [Files decisions](../nythera-knowledge-base/files/decisions.md) and [Files operations](../nythera-knowledge-base/files/operations.md).

Refactor IV should preserve these contracts. In particular, the documented SMB limitation should remain explicitly distinguished from architectural regression work.

---

## 9. Proposed target source structure

I recommend retaining `src/filemanager/` as the application namespace and reorganising everything beneath it.

This preserves the existing `filemanager/...` include convention and avoids unnecessary changes to the application's identity.

```text
src/
├── core/
│   └── build_info.*
│
└── filemanager/
    ├── app/
    ├── window/
    ├── workspace/
    ├── navigation/
    ├── directory/
    ├── places/
    ├── views/
    ├── interaction/
    ├── menus/
    ├── integrations/
    ├── search/
    ├── network/
    ├── preview/
    ├── transfer/
    ├── operations/
    ├── archive/
    ├── wastebin/
    ├── admin/
    ├── properties/
    ├── checksum/
    ├── config/
    ├── settings/
    ├── dialogs/
    ├── picker/
    └── ui/
```

**25 subsystem directories, including the six existing directories.**

Every current source file receives an explicit destination. The `src/filemanager/` root should ultimately contain no implementation files.

The proposed structure deliberately avoids generic `misc/`, `helpers/`, `controllers/` or `utils/` directories. Each helper belongs to the subsystem responsible for its behaviour.

---

## 10. Complete file relocation map

The following inventory accounts for all **191 existing files directly under `src/filemanager/`**.

Each basename includes every existing `.h` and `.cpp` counterpart. Header-only and implementation-only files move individually.

The destinations below describe physical relocation. Subsequent controller extraction will replace the temporary `file_manager_*` implementation units with independently owned components.

### Application and window

| Destination | Existing basenames |
|---|---|
| `app/` | `main`, `file_manager`, `file_manager_preferences`, `file_manager_bus`, `instance_coordinator`, `gio_poll_source`, `startup_path` |
| `window/` | `files_window_chrome`, `window_decorations`, `window_move_area`, `files_appearance_controller` |
| `workspace/` | `browser_tab`, `tab_manager`, `tab_bar_controller`, `tab_presentation`, `split_layout`, `file_manager_split` |
| `navigation/` | `address_bar`, `address_bar_menu_controller`, `address_bar_segments`, `file_breadcrumbs`, `file_manager_address_bar`, `path_autocomplete` |

### Browsing and presentation

| Destination | Existing basenames |
|---|---|
| `directory/` | `directory_session`, `directory_children`, `path_resolution_cache`, `file_entry_info`, `file_sort`, `folder_size` |
| `places/` | `place_metadata`, `places_model`, `places_sidebar`, `mount_backends`, `mount_prompt_helper` |
| `views/` | `column_metadata`, `column_metadata_controller`, `file_column_serialization`, `file_list_columns`, `file_list_header`, `file_view_items`, `file_view_zoom`, `folder_columns`, `view_columns` |
| `interaction/` | `file_interaction`, `file_selection_colors`, `file_selection_controller`, `pattern_selection`, `pattern_selection_bar`, `status_selection_size`, `application_shortcuts` |
| `menus/` | `context_menu_layout`, `file_menu_controller`, `file_view_menu`, `menu_ids` |
| `integrations/` | `application_associations`, `custom_actions`, `document_templates`, `external_tools`, `file_launch_controller`, `integration_preferences` |

### Search and preview

| Destination | Existing basenames |
|---|---|
| `search/` | `custom_search_editor_state`, `file_manager_search`, `file_search_match`, `file_search_session`, `fzf_search`, `recursive_file_discovery`, `search_bar_controller`, `search_content`, `search_dropdown`, `search_filters`, `search_history_store`, `search_scope`, `search_thumbnails` |
| `preview/` | `file_manager_preview`, `file_manager_preview_pane`, `file_manager_quick_look` |

`file_manager_search_settings.cpp` belongs in `config/` because it implements `FileManagerSettings` persistence methods.

### Transfers and operations

| Destination | Existing basenames |
|---|---|
| `transfer/` | `drag_preview_renderer`, `file_clipboard_controller`, `file_transfer_controller`, `file_transfer_payload` |
| `operations/` | `file_creation`, `file_manager_transfer_report`, `file_operation_engine`, `file_operation_kind`, `file_operation_manager`, `fs_compat`, `job_view_reporter`, `operation_history`, `permanent_delete_prompt`, `transfer_rates`, `transfer_verification` |
| `archive/` | `file_archive_actions`, `file_manager_archive` |
| `wastebin/` | `wastebin_fallback`, `wastebin_maintenance_controller`, `wastebin_operations` |

### Privileged operations and metadata

| Destination | Existing basenames |
|---|---|
| `admin/` | `admin_helper_main`, `admin_helper_session`, `admin_protocol`, `admin_session_client`, `polkit_helper_launch`, `protected_file_manager`, `protected_file_operations` |
| `properties/` | `properties_window`, `property_helper_main`, `property_metadata`, `property_operation_client`, `property_operations`, `property_permissions`, `property_scan_presentation` |
| `checksum/` | `checksum`, `checksum_store` |

### Configuration and shared presentation

| Destination | Existing basenames |
|---|---|
| `config/` | `configuration_notice`, `file_manager_settings`, `file_manager_search_settings`, `files_runtime_state`, `performance_policy`, `recent_activity_store`, `runtime_file_lock` |
| `ui/` | `byte_size_format`, `standard_toggle` |

### Existing subsystem directories

These retain all their current contents, including licence files.

| Directory | Existing files | Proposed treatment |
|---|---:|---|
| `archive/` | 13 | Retain backend, add archive workflow |
| `dialogs/` | 25 | Retain, add specialised dialog controllers |
| `network/` | 17 | Retain, add browser-facing coordination |
| `picker/` | 10 | Retain, separate picker window from service |
| `preview/` | 10 | Retain, add preview orchestration |
| `settings/` | 24 | Retain settings window and pages |
| `src/core/` | 2 | Retain build information |

**Inventory reconciliation:** 191 relocated files + 99 existing subsystem files + 2 core files = **292 files accounted for**.

No source files need deleting simply to achieve the reorganisation.

---

## 11. Proposed new and replacement components

After mechanical relocation, the following components represent the recommended ownership changes.

| Proposed file | Replaces or absorbs |
|---|---|
| `workspace/workspace_controller.*` | `file_manager_split.cpp`, pane slots and workspace bindings |
| `workspace/pane_view_adapter.*` | Nested `FileManager::Adapter` |
| `workspace/tab_id.h` | Identity definitions from `tab_presentation.h` |
| `navigation/navigation_controller.*` | Navigation, history, autocomplete and location editing |
| `views/view_preferences_controller.*` | View application, restoration and persistence coordination |
| `window/main_window_controller.*` | Chrome, decorations and main-window controls |
| `window/status_bar_controller.*` | Status widgets, summaries and transfer feedback |
| `app/session_controller.*` | Startup, restore, external activation and close policy |
| `interaction/inline_edit_controller.*` | Creation, rename and deferred refresh |
| `interaction/input_router.*` | Input precedence and delegation |
| `preview/preview_controller.*` | Three preview-related FileManager implementations |
| `archive/archive_controller.*` | Archive actions, materialisation and temporary ownership |
| `dialogs/compression_dialog_controller.*` | Compression dialog form and presentation |
| `network/network_browser_controller.*` | Device selection, activation and SMB request state |
| `admin/admin_mode_controller.*` | Administrator Mode transitions and policy |
| `search/search_controller.*` | Search lifecycle currently owned by FileManager |
| `operations/transfer_report_controller.*` | Report actions and retry coordination |
| `picker/picker_window.*` | `PickerWindow` currently embedded in `service.cpp` |

Where an existing controller can naturally absorb the responsibility, extending it is preferable to creating another controller.

The names above are proposed architectural destinations, not a requirement to instantiate eighteen additional classes regardless of the implementation findings.

---

## 12. Subsystem responsibility and ownership map

This should become the primary reference for future development.

| Subsystem | Owns | Must delegate |
|---|---|---|
| `app` | Composition, process lifecycle, activation and session coordination | Feature behaviour |
| `window` | Main surface, chrome, status and decorations | File and directory operations |
| `workspace` | Tabs, pane topology, focus and visual bindings | Enumeration and operation execution |
| `navigation` | Location intent, history controls and navigation policy | Directory loading |
| `directory` | Enumeration, monitoring, entries, sorting and directory queries | Window presentation |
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
| `properties` | Properties UI, metadata, permissions and property operations | General application lifecycle |
| `checksum` | Checksum calculation integration and stored results | Application-wide dialog hosting |
| `config` | Persistence, runtime state, locking and preference sources | Settings UI construction |
| `settings` | Settings presentation, categories and editing | Independent persistence implementations |
| `dialogs` | Modal hosting and specialised dialog presentation | Feature policy and backend execution |
| `picker` | Portal transport, caller policy, acceptance and picker window | Duplicate general browser infrastructure |
| `ui` | Files-specific reusable presentation primitives | Feature state and generic Lib infrastructure |

### Ownership by lifetime

A second distinction is equally important.

| Lifetime | Appropriate owner |
|---|---|
| Process | Application composition, services and logging |
| Window | Workspace, menus, navigation controls, status, appearance |
| Logical tab | Split topology and tab presentation |
| Pane | Directory session, selection, browsing state, search and admin context |
| Operation | Request, progress, cancellation, conflict and result |
| Dialog | Form state, validation and temporary UI references |
| Asynchronous request | Origin identity, generation, cancellation and completion |

The existing `BrowserTab` already represents much of the individual pane context. Preserve its compatibility during extraction. Renaming it can be considered separately if the terminology continues to cause confusion.

---

## 13. Proposed dependency architecture

```text
                         FileManager
                    Application composition
                              │
          ┌───────────────────┼───────────────────┐
          │                   │                   │
    Main window           Workspace           Session
    Input routing         Tab manager         Activation
    Status bar            Pane views          Persistence
          │                   │                   │
          └───────────────────┼───────────────────┘
                              │
                  Feature controllers
                              │
       ┌─────────┬────────────┼────────────┬─────────┐
       │         │            │            │         │
   Navigation  Search      Preview      Transfer   Network
       │         │            │            │         │
       └─────────┴────────────┼────────────┴─────────┘
                              │
                  Models and application services
                              │
             ┌────────────────┼────────────────┐
             │                │                │
       DirectorySession   OperationManager   Configuration
                              │
                ┌─────────────┼─────────────┐
                │             │             │
             Engine        Archive       Wastebin
                │
          Admin transport
          and shared execution
```

NytheraLib supplies application-independent infrastructure across these layers.

### Dependency rules

1. Subsystem controllers should receive narrow dependencies and explicitly defined callbacks.
2. New controllers should not retain a `FileManager&` merely to access unrelated application state.
3. Backend implementations should not depend on widget, surface or renderer objects.
4. Asynchronous work must identify the original owner and reject stale completions.
5. State and the behaviour responsible for maintaining it should move together.
6. Menu and shortcut execution should share feature-owned availability decisions.
7. A new FileManager member should require a genuine application-wide lifecycle justification.

These rules would make the existing architectural guardrails considerably easier to apply in practice.

---

## 14. Native File Picker and NytheraLib

### File Picker

The picker already shares more functionality with the main browser than the Knowledge Base suggests.

[PickerWindow](src/filemanager/picker/service.cpp#L172-L279) uses existing browser components including:

- `BrowserTab`
- `DirectorySession`
- `AddressBar`
- `AddressBarMenuController`
- `FileListHeaderController`
- Folder columns
- Preview components

The latest Knowledge Base `dev` address bar decision, `a78e4ad`, still describes shared picker adoption as future work. The Files source at `c370e07` supersedes that statement.

This is documentation drift rather than missing implementation.

Refactor IV should separate `PickerWindow` from portal service orchestration and reuse extracted browser primitives where appropriate.

The picker should retain its distinct filtering, save validation, overwrite confirmation, response handling and foreign-parent lifecycle.

### NytheraLib

I do not recommend making Refactor IV dependent on a coordinated Lib release.

Potential future Lib candidates include genuinely application-independent window event forwarding, reusable resize handling and common presentation infrastructure.

The following should remain in Files:

- Navigation semantics.
- File Picker policy.
- Browser and pane state.
- File operation semantics.
- Administrator Mode.
- Files configuration and serialization.
- Network Explorer presentation and destination policy.

This follows [Knowledge Base architecture ownership](../nythera-knowledge-base/files/architecture.md#important-ownership) and the existing standalone application requirement.

---

## 15. Build-system and relocation implications

The directory reorganisation is a substantial mechanical change.

I identified:

- **660 direct include references** to currently flat FileManager headers.
- **237 source and test files** containing those references.
- **94 direct flat implementation path occurrences** in `meson.build`.

The relocation must account for several independently constructed targets.

| Target | Evidence |
|---|---|
| Main Files implementation library | [meson.build:121](meson.build#L121) |
| Operation engine library | [meson.build:172](meson.build#L172) |
| Archive backend | [meson.build:195](meson.build#L195) |
| Application library and test dependency | [meson.build:213](meson.build#L213) |
| Properties helper | [meson.build:239](meson.build#L239) |
| Administrator helper | [meson.build:255](meson.build#L255) |
| Main executable and portal sources | [meson.build:275](meson.build#L275) |
| Individual test targets | [meson.build:302](meson.build#L302) |

### Recommended Meson organisation

Move source manifests into subsystem `meson.build` files while retaining target construction and dependency policy centrally.

For example:

```text
meson.build
src/filemanager/
├── meson.build
├── app/meson.build
├── workspace/meson.build
├── operations/meson.build
├── archive/meson.build
└── ...
```

Subsystem manifests should contribute explicit source lists to the appropriate existing targets.

There is no demonstrated need for 25 separate static libraries.

Preserve the existing engine and archive library boundaries, separate helper executables, generated protocol sources, conditional dependencies and test linkage.

### Relocation requirements

- Preserve the existing `src` include root.
- Use explicit `filemanager/<subsystem>/<header>.h` paths.
- Update tests and their independently compiled source lists.
- Preserve existing filenames during the mechanical move.
- Refresh Meson-generated source and dependency information.
- Check technical documentation references.
- Preserve licence notices and adapted-source attribution.
- Avoid permanent forwarding headers.

The changed-file validator relies on the compilation database and Ninja dependency records. [tools/validate-changes.py:40–79](tools/validate-changes.py#L40-L79)

A large relocation therefore needs a successful build before changed-header validation can be trusted.

---

## 16. Regression testing assessment

The existing test suite is substantial. The configured development build records **71 test cases from 64 test source files**, including parameterised invocations.

This is source and configuration evidence. I did not execute the tests during this audit.

### Existing coverage

| Area | Existing evidence | Assessment |
|---|---|---|
| Tabs and split panes | [Tabs](tests/file_manager_tabs_test.cpp), [Split](tests/file_manager_split_test.cpp) | Strong |
| Delayed filesystem callbacks | [Async filesystem](tests/file_manager_async_fs_test.cpp) | Strong |
| Clipboard and paste | [Paste selection](tests/file_manager_paste_selection_test.cpp) | Strong |
| Selection and input | [Interaction](tests/file_interaction_test.cpp), [Keyboard](tests/file_manager_keyboard_audit_test.cpp) | Good |
| Navigation and address bar | [Tabs parameterised tests](meson.build#L798-L800) | Good |
| Search | [Search](tests/file_manager_search_test.cpp), [Filters](tests/file_manager_search_filters_test.cpp), [Scope](tests/search_scope_test.cpp) | Good |
| Preferences | Settings stages, folder preferences and window tests | Strong |
| Normal operations | [Operation manager](tests/file_operation_manager_test.cpp) | Strong |
| Transfer safety | Free-space, verification, pause and payload tests | Strong |
| Administrator Mode | Stage 1–3 tests and settings invocation | Good |
| Archive | [Backend](tests/archive_backend_test.cpp), [Compression dialog](tests/file_manager_help_menu_test.cpp#L268-L286) | Good |
| Wastebin | Manager and isolated operation tests | Good |
| Network | [Plumbing](tests/network_plumbing_test.cpp), [Explorer](tests/network_explorer_test.cpp) | Good |
| Preview | [File preview](tests/file_preview_test.cpp) | Good backend coverage |
| Picker | [Portal](tests/picker_portal_test.cpp), [Policy](tests/picker_policy_test.cpp) | Good policy coverage |
| Properties | Metadata, operations, permissions and presentation tests | Good component coverage |

Particularly valuable existing regression tests cover:

- [Stale asynchronous completions and destruction](tests/file_manager_async_fs_test.cpp#L104-L238).
- [Drag-and-drop validation cancellation](tests/file_manager_async_fs_test.cpp#L354-L460).
- [Independent pane navigation and persistence](tests/file_manager_split_test.cpp#L94-L119).
- [Partial cross-filesystem move recovery](tests/file_manager_paste_selection_test.cpp#L753-L815).
- [Preserving network results during refresh](tests/network_plumbing_test.cpp#L418-L464).

### Architectural testing weakness

Many tests directly inspect `FileManager` internals through friendship.

This has enabled detailed regression coverage, but it makes controller extraction expensive. A purely internal ownership change can require widespread test rewrites.

Refactor IV should retain these tests initially and progressively introduce narrower test access for extracted controllers.

Avoid simultaneously removing existing integration coverage and changing implementation ownership.

### Additional regression coverage required

| Priority | Scenario |
|---|---|
| Critical | Pane closes or switches during asynchronous navigation |
| Critical | SMB enumeration for device A completes after device B is selected |
| Critical | Remote mount completes after originating pane changes |
| Critical | Administrator session expires during a pending operation or retry |
| Critical | Application teardown with pending worker and controller callbacks |
| High | Workspace rebinding with active rename, drag, selection and search |
| High | Simultaneous network panes with shared presentation state |
| High | Preserving resize and active-header state through pane removal |
| High | Settings reload during address editing and pending popups |
| High | Preview and Quick Look transitions involving protected entries |
| High | Archive materialisation completes after tab closure |
| High | Menu and shortcut action eligibility remain equivalent |
| Medium | Browser and picker shared-control behaviour |
| Medium | Status throttling, terminal updates and transfer completion |
| Medium | Header dependency and backend/UI separation checks |

### Validation isolation

All implementation testing must continue following the existing isolation requirements in [AGENTS.md](AGENTS.md) and [test_isolation.h](tests/test_isolation.h#L250).

No live Wastebin, personal files, real mounts, privileged installations or live session-bus interaction should be required.

Visual acceptance remains maintainer-owned.

---

## 17. Recommended phased implementation plan

### Phase 0 — Baseline and regression protection

**Risk:** Low

- Establish the accepted implementation revision.
- Record source inventory and current test registrations.
- Establish a passing isolated regression baseline.
- Add focused coverage for stale asynchronous requests and ownership transitions.
- Record existing accepted behaviours and known limitations.
- Establish the subsystem ownership map.

**Exit criterion:** The existing implementation has a reproducible baseline against which subsequent stages can be compared.

#### Baseline record, 13 December 2026

The approved starting revision is `aab09d480784c38a99ac982249a7f0921c2f27a0` on `dev`. Implementation is on `refactor-iv`. The source inventory in section 2 and the ownership map in section 12 apply to this baseline. The historical audit describes the pre-move tree. Source links follow the relocated files.

The development build used Meson `debugoptimized`, C++23, tests on auto, and privately staged NytheraLib 0.7.0 (`fe3086f`). The configured graph contained 83 targets, including 67 executables (64 tests, Files and both helpers), four static libraries, eleven custom targets and one alias. Use the test and target records from Meson introspection to compare source membership, test arguments, environment, dependencies, timeouts and install destinations across the move.

The unchanged suite passed 69 of 71 tests. Two Administrator Mode tests still expected a warning-coloured label after `71ee3ec` moved the warning indication to the shield. Phase 0 checks the visible warning shield and the active Primary or inactive white label. A subsequent run exposed an independent race in the column resize test. Its readiness condition now includes the root grid used by the drag assertions. The split test passed five repeated runs and all 71 registrations passed before relocation.

The added regression cases keep a pending directory query with its pane when moving a tab into a split, reject a late result after pane replacement at the same path, and reject menu activation after a pane switch or request replacement. These use existing test executables and synthetic callbacks. The SMB completion risks in section 5.7 remain open. The accepted filesystem and Wastebin limitations in section 8 still apply. Automated checks use isolated home, configuration, state, data, cache and runtime directories, local GIO, disabled or private D-Bus, and production Wastebin guards. Live mounts and visual acceptance are outside this baseline.

<details>
<summary>71 registered Meson tests in baseline order</summary>

```text
picker_policy
picker_portal
archive_backend
file_inline_rename
file_manager_keyboard_audit
file_preview
file_manager_search
file_manager_search_filters
search_scope
fzf_search
file_sort
checksum
transfer_verification
directory_metadata
folder_size
property_metadata
property_operations
property_permissions
file_interaction
file_manager_bus
configuration_notice
file_manager_settings
window_decorations
folder_view_preferences
file_manager_settings_window
stage6c_cache_settings
stage6c_optional_dependencies
stage6d_logging_and_diagnostics
stage2_settings_behaviour
stage3b_settings_behaviour
stage3c_settings_behaviour
stage4a_integrations
stage4b_integrations
stage4c_context_menus
file_manager_sort
properties_extended_metadata
property_scan_presentation
file_columns
file_artwork
places_model
network_plumbing
network_explorer
mount_backends
performance_management
file_operation_manager
destination_free_space
file_transfer_pause
file_wastebin_operation
file_manager_wastebin
file_transfer_payload
transfer_rates
file_manager_startup
file_manager_paste_selection
file_manager_drag_scroll
file_manager_async_fs
file_manager_conflict_dialog
file_manager_checksum_dialog
symlink_target_picker
file_manager_help_menu
file_manager_tabs
precision_address_bar
picker_address_bar
network_status
file_manager_split
admin_session_stage1
admin_mode_stage2
admin_mode_settings
admin_mode_stage3
permanent_delete_prompt
gio_poll_source
test_isolation
```

</details>

### Phase 1 — Mandatory source reorganisation

**Risk:** Medium, primarily mechanical

Complete the proposed 25-directory structure.

Recommended batches:

1. Configuration, UI, checksums and integrations.
2. Directory, navigation, views and Places.
3. Workspace, interaction, menus and window.
4. Transfer, operations, Wastebin, properties and admin.
5. Search, preview, archive and application entry points.

Update includes, Meson manifests and test paths together in each batch.

Keep implementation behaviour unchanged.

**Exit criterion:** Every tracked source file has a subsystem destination, every existing target builds, all applicable tests remain registered, and obsolete source paths are eliminated.

#### Phase 1 review record, 13 December 2026

All 191 flat files moved to the destinations in section 10. The 25 subsystem directories contain all 290 original FileManager files. The two build information files remain under `src/core/`. The [subsystem manifest](src/filemanager/meson.build) loads 24 source lists. The header-only `ui/` directory needs no source list. NytheraLib still supplies `filemanager/directory_metadata.h` and `filemanager/file_columns.h`.

The before-and-after comparison matched all 71 test registrations and 19 install mappings exactly. All 83 target records matched after accounting for moved paths, source list order, Meson's generated build-tree include directory and regenerated anonymous dependency identifiers. The source comparison against Phase 0 found only include changes and one formatter-only initializer change. The development build, helpers, all 71 tests and formatting checks passed. The existing GCC `-Wfree-nonheap-object` warning appeared on both builds.

Initial validation used a private NytheraLib 0.7.0 installation. After the shared development prefix was upgraded to 0.7.0, Files and Shell were rebuilt against it. All 71 Files tests passed again. The maintainer completed visual acceptance and approved Phases 0 and 1.

### Phase 2 — Shared primitives and dependency cleanup

**Risk:** Low to medium

- Extract `TabId`.
- Consolidate transfer path normalisation.
- Consolidate shared pane invalidation.
- Unify compatible mount prompt conversion.
- Remove unnecessary presentation dependencies from backend interfaces.
- Establish narrow controller-facing context types.

**Exit criterion:** The subsequent controller extractions can use stable, focused dependencies.

### Phase 3 — Workspace and pane ownership

**Risk:** Very high

- Extract `WorkspaceController`.
- Extract `PaneViewAdapter`.
- Transfer pane, divider and resize state.
- Centralise active-pane access.
- Remove duplicate fallback access paths.
- Preserve logical `TabManager` ownership.

**Exit criterion:** `FileManager` no longer owns pane slots, divider interaction, adapter implementation or split layout presentation.

This is the most important architectural stage.

### Phase 4 — Navigation and view management

**Risk:** High

- Extract `NavigationController`.
- Extract `ViewPreferencesController`.
- Consolidate navigation policy and history actions.
- Centralise List, Grid and Column transitions.
- Preserve per-directory and search view state.
- Integrate the existing shared address bar.

**Exit criterion:** `FileManager` delegates navigation and view decisions through stable subsystem interfaces.

### Phase 5 — Window presentation and interaction

**Risk:** High

- Extract main-window chrome ownership.
- Extract `StatusBarController`.
- Extract preview and Quick Look coordination.
- Extract inline editing.
- Consolidate input dispatch after the relevant owners exist.

**Exit criterion:** Most widget pointers, presentation timers, editor state and visual interaction state have left `FileManager`.

### Phase 6 — Feature workflow ownership

**Risk:** Medium to high

- Extract archive workflow and compression dialog.
- Consolidate search lifecycle.
- Extract network browser interaction.
- Extract Administrator Mode coordination.
- Extract transfer report actions.

These can be implemented and accepted as independently reviewable stages.

**Exit criterion:** Feature-specific asynchronous requests and state belong to their respective subsystem controllers.

### Phase 7 — Application and command coordination

**Risk:** High

- Extract startup and session policy.
- Reduce `TabManager` callback breadth.
- Reduce `FileMenuController` dependency breadth.
- Consolidate shared shortcut and menu action eligibility.
- Simplify construction and shutdown sequencing.

**Exit criterion:** `FileManager` functions primarily as the application composition and lifecycle coordinator.

### Phase 8 — Remaining subsystem consolidation

**Risk:** Medium to high

- Separate picker service transport and picker window ownership.
- Review shared picker/browser presentation.
- Refactor Properties, including its model, scanning and asynchronous request lifecycle.
- Separate remaining backend operation-family orchestration where justified.
- Complete the outstanding Lib ownership assessment.

**Exit criterion:** Remaining large implementations have demonstrably cohesive ownership or an explicitly recorded reason for retention.

### Phase 9 — Architectural verification and closeout

**Risk:** Low implementation risk, extensive validation required

- Review the final dependency graph.
- Verify source placement and subsystem ownership.
- Run the complete isolated automated regression suite.
- Validate application and helper builds.
- Check for stale paths and duplicated implementations.
- Complete formatting and lint validation at the appropriate acceptance stage.
- Conduct maintainer visual and manual acceptance.
- Update accepted technical documentation and architectural guidance under the applicable authorisation.

**Exit criterion:** Measurable ownership improvement with existing behaviour, appearance and runtime contracts preserved.

### Phase 10 — Remaining architectural improvements

**Risk:** Medium

- Review `FileManager`'s remaining members, methods and responsibilities. Transfer feature-specific ownership to the appropriate subsystems.
- Resolve the remaining `FileManager` implementations in `file_manager_preferences.cpp` and `file_manager_preview.cpp`.
- Reduce `FileManager` header dependencies and compile-time coupling through appropriate forward declarations, ownership boundaries and narrow interfaces.
- Reduce `FileManagerTestAccess` friendship declarations by testing behaviour directly through the owning components. Justify any remaining declarations.
- Work towards the original architectural targets without artificial file splitting or sacrificing cohesion.

**Exit criterion:** `FileManager` resides in a single focused application unit under `app/` with reduced header fan-out, dead state removed, and unnecessary test friendships eliminated.

### Phase 11 — Final verification and architectural guardrails

**Risk:** Low implementation risk, documentation and review required

- Repeat the architectural assessment against the original baseline and objectives.
- Strengthen `AGENTS.md` to make subsystem ownership and narrow controller dependencies mandatory. Exceptions to `FileManager` ownership rules require maintainer approval.
- Apply ownership rules to both new features and extensions to existing features.
- Establish expectations for header dependencies, subsystem-level testing and architectural review.
- Extend `ARCHITECTURE.md` with principal component ownership, dependency direction and testing boundaries.

**Exit criterion:** Final architectural metrics, documentation, and mandatory guardrails are verified and accepted.

---

## 18. Dependency and regression risk order

```text
Baseline
   │
   ▼
Source reorganisation
   │
   ▼
Shared primitives
   │
   ▼
Workspace and pane ownership
   │
   ├─────────────┐
   ▼             ▼
Navigation     View preferences
   │             │
   └──────┬──────┘
          ▼
Window, status, preview and editing
          │
          ▼
Search, network, archive and admin workflows
          │
          ▼
Session, menus and command coordination
          │
          ▼
Picker, Properties and backend consolidation
          │
          ▼
Final architectural verification
```

The workspace must precede most advanced extractions because existing controllers rely on active grid, pane, header, selection and session access.

Extracting those dependent controllers first would risk designing interfaces around the current `FileManager` coupling.

### Highest regression risks

| Risk | Protection |
|---|---|
| Callback lifetime and destruction order | Explicit shutdown ownership, cancellation and late-completion tests |
| Pane identity confusion | Stable pane IDs and navigation generations |
| Administrator privilege context | Preserve origin and session generation checks |
| Data loss during transfer refactoring | Preserve existing shared execution and publication contracts |
| Configuration regression | Keep sparse TOML and runtime state semantics unchanged |
| Wayland interaction regression | Preserve serials, grabs, focus and event precedence |
| Picker divergence | Shared controls with independent portal policy |
| Build and packaging regression | Preserve helper targets, installed paths and asset ownership |

The current [FileManager destructor](src/filemanager/app/file_manager.cpp#L1611-L1658) deserves particular attention. Its explicit shutdown sequence represents important lifecycle knowledge that must survive controller extraction.

---

## 19. Proposed success criteria

Refactor IV should be judged primarily by ownership and regression results.

| Measure | Current | Proposed direction |
|---|---:|---|
| Flat files under `src/filemanager/` | 191 | **0** |
| Subsystem directories | 6 | **25** |
| `FileManager` implementation units | 10 | 1–2 focused units |
| Combined implementation lines | 8,954 | Approximately 1,500–2,500 |
| `FileManager` header lines | 1,098 | Approximately 250–400 |
| Direct local header dependencies | 52 | Substantial reduction |
| Menu callback declarations | 81 | Replace broad dependencies with focused interfaces |
| Existing configured test cases | 71 | Preserve and expand |
| Backend dependency on application UI | Present in some dependency paths | Eliminate where unnecessary |
| Mandatory Shell dependency | None | None |
| Configuration migration | None required | None |
| User-visible behavioural changes | — | None intended |

The suggested line counts are review indicators, not mandatory numerical limits. Moving code into additional `FileManager` translation units simply to meet those targets would fail the architectural objective.

---

## 20. Preventing another cycle of architectural drift

The existing guardrails should be retained. I recommend supplementing them with the ownership map and a short set of review expectations once the architecture has been accepted.

**Proposed destination:** `AGENTS.md`, under `Architectural guardrails`, supported by a dedicated Files architecture document in `docs/`.

Proposed wording:

> Place implementation files in their owning subsystem directory. Keep subsystem-specific state, lifecycle and behaviour together. New application features should extend their owning subsystem or introduce a cohesive controller where existing ownership is insufficient.
>
> `FileManager` owns application composition, event-loop coordination and application-wide lifecycle. Adding feature-specific widget state, asynchronous request state or behavioural policy requires an explicit ownership justification.
>
> Controllers should depend on narrow interfaces and values. Avoid passing the complete application coordinator to extracted components. Keep backend dependencies independent of application presentation.
>
> When introducing a new feature, identify its owning subsystem, state lifetime, asynchronous cancellation requirements and applicable regression tests.

This recommendation follows the measured regrowth since Stages 0–10. No instructions or architectural documentation have been edited.

---

## Final recommendation

I would approve Refactor IV as a **full source reorganisation and application ownership refactor**, retaining the architecture already proven by the previous work.

The five most important outcomes are:

1. **Complete the mandatory subsystem directory reorganisation.**
2. **Transfer split workspace and pane presentation ownership out of `FileManager`.**
3. **Consolidate navigation, view preferences and feature-specific state into their respective controllers.**
4. **Reduce oversized callback interfaces and duplicated functionality.**
5. **Establish a durable ownership map and regression framework for future development.**

The existing operation engine, privileged helpers, archive safety model, configuration persistence and standalone NytheraLib relationship should remain intact.

The fundamental issue is that Nythera Files has grown considerably faster than its application coordination architecture. Refactor IV is an appropriate opportunity to correct that imbalance before further major features compound it.

**Audit status:** Complete. No implementation undertaken. At the time of the audit, the Files checkout was clean at `aab09d4`. Existing uncommitted Knowledge Base changes were preserved. Runtime and visual behaviour were not evaluated during this read-only investigation.

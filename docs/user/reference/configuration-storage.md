# Configuration and storage

Files follows the XDG base-directory environment variables and keeps its settings and runtime state separate from Nythera Shell.

| Purpose | Default location |
|---|---|
| Preferences and Files appearance settings | `~/.config/nythera/files/config.toml` |
| Files theme overrides | `~/.config/nythera/files/theme.toml` |
| Custom search scopes, global exclusions and standard search options | `~/.config/nythera/files/search/config.toml` |
| Window, tab and folder-view state | `~/.local/state/nythera/files/state.toml` |
| Search history and recent activity | `~/.local/state/nythera/files/history/` |
| Saved checksums ([Checksums guide](../guide/checksums.md)) | `~/.local/state/nythera/files/databases/checksums.sqlite3` |
| Logs | `~/.local/state/nythera/files/logs/` |
| Locks and coordination files | `~/.local/state/nythera/files/locks/` |
| Generated thumbnails | `$XDG_CACHE_HOME/thumbnails/` (normally `~/.cache/thumbnails/`) |

For configuration and state, Files appends `/nythera/files` to the selected base directory. `NYTHERA_CONFIG_HOME` and `NYTHERA_STATE_HOME` take precedence over `XDG_CONFIG_HOME` and `XDG_STATE_HOME` respectively. Metadata and search extraction caches use `$XDG_CACHE_HOME/nythera-files/` (normally `~/.cache/nythera-files/`).

Preferences are edited through **Edit → Preferences**. Files writes app-specific changes to `config.toml` and theme overrides to `theme.toml`; a separately selected theme file can live elsewhere. Avoid hand-editing while Files is running because the application may reload or save its settings. Back up the Files configuration and state directories before moving them between systems.

State data includes saved views and window state, recent and search history, checksum records, and diagnostic logs. Clearing history or cache data removes convenience data; removing the configuration resets preferences. Do not delete the entire state directory while Files is open.

Files migrates recognised data from its older flat state layout into the `databases/`, `history/`, `locks/` and `logs/` subdirectories when it detects that legacy layout.

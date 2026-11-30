# Stage 6D manual acceptance

Run the following in a **new Bash terminal** in the Wayland session. It uses the installed Files test launcher with disposable settings, state, cache and runtime directories and a private session bus. The text editor association is copied into the fixture. Use only the fixture's work directory for file operations.

```bash
files_bin="$HOME/.local/bin/nythera-file-manager"
editor_id=$(xdg-mime query default text/plain)
user_apps="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
display_socket="${WAYLAND_DISPLAY:?Run this in the Wayland session}"
if [[ "$display_socket" != /* ]]; then
    display_socket="${XDG_RUNTIME_DIR:?}/$display_socket"
fi

[[ -x "$files_bin" && -S "$display_socket" ]] || exit 1
stage6d_root=$(mktemp -d) || exit 1
trap 'rm -rf -- "$stage6d_root"' EXIT
export stage6d_root files_bin
mkdir -p "$stage6d_root"/{home,config/nythera/files,state/nythera/files,cache,data/applications,runtime,work}
chmod 700 "$stage6d_root/runtime"
ln -s "$display_socket" "$stage6d_root/runtime/wayland-test"

export HOME="$stage6d_root/home" XDG_RUNTIME_DIR="$stage6d_root/runtime" WAYLAND_DISPLAY=wayland-test
export XDG_CONFIG_HOME="$stage6d_root/config" NYTHERA_CONFIG_HOME="$stage6d_root/config"
export XDG_STATE_HOME="$stage6d_root/state" NYTHERA_STATE_HOME="$stage6d_root/state"
export XDG_DATA_HOME="$stage6d_root/data" NYTHERA_DATA_HOME="$stage6d_root/data"
export XDG_CACHE_HOME="$stage6d_root/cache"
export XDG_CONFIG_DIRS="$XDG_CONFIG_HOME" XDG_DATA_DIRS=/usr/local/share:/usr/share
export GIO_USE_VFS=local GVFS_DISABLE_FUSE=1
export DBUS_SYSTEM_BUS_ADDRESS="unix:path=$XDG_RUNTIME_DIR/disabled-system-bus"
export NYTHERA_TEST_FORBID_PRODUCTION_WASTEBIN=1
export NYTHERA_TEST_FIXTURE_ROOT="$stage6d_root" NYTHERA_TEST_ISOLATED_TRASH_ROOT="$XDG_DATA_HOME"
unset NYTHERA_ASSETS_DIR NYTHERA_LIB_ASSETS_DIR NYTHERA_CONFIG_SCHEMAS_DIR
export NYTHERA_LOG_LEVEL=debug

if [[ -n "$editor_id" ]]; then
    if [[ -f "$user_apps/$editor_id" ]]; then
        cp -- "$user_apps/$editor_id" "$XDG_DATA_HOME/applications/"
    fi
    printf '[Default Applications]\ntext/plain=%s;\n' "$editor_id" > "$XDG_CONFIG_HOME/mimeapps.list"
fi

printf '[files]\n' > "$XDG_CONFIG_HOME/nythera/files/config.toml"
printf '[theme]\n' > "$XDG_CONFIG_HOME/nythera/files/theme.toml"
printf '[files]\n' > "$XDG_STATE_HOME/nythera/files/state.toml"
touch "$XDG_STATE_HOME/nythera/files/files-$(date -d '6 days ago' +%F).log"
touch "$XDG_STATE_HOME/nythera/files/files-$(date -d '7 days ago' +%F).log"
printf 'Stage 6D fixture: %s\n' "$stage6d_root"
dbus-run-session -- bash --noprofile --norc
```

Inside the private session, start two Files instances.

```bash
"$files_bin" --new-window "$stage6d_root/work" 2>"$stage6d_root/console-a.txt" &
"$files_bin" --new-window "$stage6d_root/work" 2>"$stage6d_root/console-b.txt" &
```

1. Open **Preferences → Advanced**. Check that **Logging level** starts at Debug. Open **Current log** and **Log folder**. Verify both instances append to the same dated log. The six-day-old file should remain and the seven-day-old file should be gone.
2. Select Warn. In the fixture's work directory, create a new folder and compare the debug completion line in the corresponding console capture with the dated log, which should omit it. Verify that the second window picks up the change and that a new instance still shows Warn.
3. Try the row, page and global reset actions, selecting Warn again before each reset. Each reset should restore Debug and allow new debug records on disk. The console should continue at the startup level throughout.
4. Open **Export Diagnostic Report** and cancel once. Export on the second attempt and inspect the saved text. Check the five system and version fields and optional dependency availability. The report should contain no log lines, configuration contents, personal paths or environment dump.
5. Open the configuration, theme and state files individually from **Locations**. The text editor should receive the displayed fixture paths. Open the cache directory and verify it appears in a Files tab.
6. Close all Files windows and any editor windows opened for the fixture. Exit the private Bash session, then exit the original Bash terminal to remove the fixture.

The NytheraLib `log` regression test exercises the midnight boundary with local timezone offsets, both rotation policies, concurrent writers, XDG and home fallback paths and sink filtering without changing the system clock.

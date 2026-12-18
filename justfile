set positional-arguments

mode := "debug"
debug-buildtype := "debugoptimized"
build-dir := "build-" + mode
prefix := "/usr/local"
cpp-std := "c++23"
nythera-lib-pkgconfig := env("HOME") + "/.local/opt/nythera-lib/lib/pkgconfig"

default:
    @just --list

# Run an explicitly authorised release and synchronise the released checkouts.
release +projects:
    #!/usr/bin/env bash
    exec python3 "${NYTHERA_LIB_DIR:-../nythera-lib}/packaging/aur/local_release.py" -- "$@"

_validate-mode m:
    #!/usr/bin/env bash
    set -euo pipefail
    case "{{m}}" in
        debug|release|asan) ;;
        *)
            echo "error: invalid build mode '{{m}}' (expected: debug, release, or asan)" >&2
            exit 1
            ;;
    esac

_resolve-pkg-config-path local_pc_dir=nythera-lib-pkgconfig:
    #!/usr/bin/env bash
    set -euo pipefail
    modules=(nythera-{core,config,filesystem,network,imaging,theme,gui,widgets,filedialogs})
    modules+=(nythera-discovery nythera-metadata-{core,documents,media,images} nythera-checksum)
    if pkg-config --atleast-version=0.7.0 "${modules[@]}" 2>/dev/null; then
        printf '%s\n' "${PKG_CONFIG_PATH:-}"
        exit 0
    fi
    # Only fall back to a complete local set. A partial prefix could mix different builds.
    for module in "${modules[@]}"; do
        if [[ ! -f "{{local_pc_dir}}/$module.pc" ]]; then
            printf '%s\n' "${PKG_CONFIG_PATH:-}"
            exit 0
        fi
    done
    printf '%s\n' "{{local_pc_dir}}${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"

configure m=mode install_prefix=prefix tests="auto": (_validate-mode m)
    #!/usr/bin/env bash
    set -euo pipefail
    resolved_pkg_config_path="$(just _resolve-pkg-config-path "{{nythera-lib-pkgconfig}}")"
    if [[ -n "$resolved_pkg_config_path" ]]; then
        export PKG_CONFIG_PATH="$resolved_pkg_config_path"
    fi
    args=(--buildtype={{ if m == "release" { "release" } else if m == "asan" { "debug" } else { debug-buildtype } }} -Dcpp_std={{cpp-std}} -Dtests={{tests}})
    resolver="${NYTHERA_LIB_DIR:-../nythera-lib}/tools/dev-pkg-config.py"
    if [[ "{{m}}" == debug && -f "$resolver" && -f "${resolver%/tools/*}/build-debug/build.ninja" ]]; then
        shared_pc="$(python3 "$resolver" "build-{{m}}")"
        if [[ -n "$shared_pc" ]]; then
            args+=("-Dpkg_config_path=$shared_pc")
            [[ ! -f "build-{{m}}/build.ninja" ]] || args+=(--clearcache)
        fi
    fi
    [[ "{{m}}" == "release" ]] && args+=(-Db_lto=true)
    [[ "{{m}}" == "asan"    ]] && args+=(-Db_sanitize=address,undefined)
    if [[ -d "build-{{m}}" ]]; then
        meson setup "build-{{m}}" "${args[@]}" --prefix "{{install_prefix}}" --reconfigure
    else
        export CC=clang CXX=clang++
        if [[ "{{m}}" == "release" ]]; then
            export CC_LD=lld CXX_LD=lld
        fi
        meson setup "build-{{m}}" "${args[@]}" --prefix "{{install_prefix}}"
    fi
    ln -sfn "build-{{m}}/compile_commands.json" compile_commands.json

build m=mode: (_ensure-configured m)
    #!/usr/bin/env bash
    set -euo pipefail
    resolved_pkg_config_path="$(just _resolve-pkg-config-path "{{nythera-lib-pkgconfig}}")"
    if [[ -n "$resolved_pkg_config_path" ]]; then
        export PKG_CONFIG_PATH="$resolved_pkg_config_path"
    fi
    meson compile -C "build-{{m}}" nythera-file-manager nythera-properties-helper nythera-admin-helper
    built_schema="build-{{m}}/config-schemas/files.json"
    built_bin="build-{{m}}/nythera-file-manager"
    if [[ -f "$built_schema" && -x "$built_bin" ]]; then
        resolved_schema="$(realpath "$built_schema")"
        resolved_bin="$(realpath "$built_bin")"
        local_bin="$HOME/.local/bin/nythera-file-manager"
        user_schema_dir="${NYTHERA_DATA_HOME:-${XDG_DATA_HOME:-$HOME/.local/share}}/nythera/shared/config-schemas"
        user_schema="$user_schema_dir/files.json"
        if [[ ( -L "$local_bin" && "$(realpath -m "$local_bin")" == "$resolved_bin" ) || -e "$user_schema" || -L "$user_schema" ]]; then
            mkdir -p "$user_schema_dir"
            ln -sfn "$resolved_schema" "$user_schema"
        fi
    fi

_ensure-configured m=mode tests="auto": (_validate-mode m)
    #!/usr/bin/env bash
    set -euo pipefail
    resolved_pkg_config_path="$(just _resolve-pkg-config-path "{{nythera-lib-pkgconfig}}")"
    if [[ -n "$resolved_pkg_config_path" ]]; then
        export PKG_CONFIG_PATH="$resolved_pkg_config_path"
    fi
    if [[ ! -f "build-{{m}}/build.ninja" ]]; then
        just configure {{m}} "{{prefix}}" "{{tests}}"
        exit 0
    fi
    configure_output="$(meson configure "build-{{m}}")"
    current_cpp_std="$(awk '$1 == "cpp_std" { print $2; found=1 } END { if (!found) exit 1 }' <<<"$configure_output")"
    current_tests="$(awk '$1 == "tests" { print $2; found=1 } END { if (!found) exit 1 }' <<<"$configure_output")"
    current_buildtype="$(awk '$1 == "buildtype" { print $2; found=1 } END { if (!found) exit 1 }' <<<"$configure_output")"
    desired_buildtype="{{ if m == "release" { "release" } else if m == "asan" { "debug" } else { debug-buildtype } }}"
    args=()
    resolver="${NYTHERA_LIB_DIR:-../nythera-lib}/tools/dev-pkg-config.py"
    if [[ "{{m}}" == debug && -f "$resolver" && -f "${resolver%/tools/*}/build-debug/build.ninja" ]]; then
        shared_pc="$(python3 "$resolver" "build-{{m}}")"
        if [[ -n "$shared_pc" ]]; then
            args+=("-Dpkg_config_path=$shared_pc")
            [[ ! -f "build-{{m}}/build.ninja" ]] || args+=(--clearcache)
        fi
    fi
    [[ "$current_buildtype" != "$desired_buildtype" ]] && args+=(-Dbuildtype="$desired_buildtype")
    [[ "$current_cpp_std" != "{{cpp-std}}" ]] && args+=(-Dcpp_std={{cpp-std}})
    [[ "$current_tests" != "{{tests}}" ]] && args+=(-Dtests={{tests}})
    if (( ${#args[@]} > 0 )); then
        meson setup "build-{{m}}" --reconfigure "${args[@]}" >/dev/null
    fi

run m=mode: (build m)
    ./build-{{m}}/nythera-file-manager

test m=mode *args: (_ensure-configured m if m == "debug" { "auto" } else { "enabled" })
    #!/usr/bin/env bash
    set -euo pipefail
    resolved_pkg_config_path="$(just _resolve-pkg-config-path "{{nythera-lib-pkgconfig}}")"
    if [[ -n "$resolved_pkg_config_path" ]]; then
        export PKG_CONFIG_PATH="$resolved_pkg_config_path"
    fi
    meson test -C build-{{m}} {{args}}

install m: (_validate-mode m)
    #!/usr/bin/env bash
    set -euo pipefail
    if [[ ! -x "build-{{m}}/nythera-file-manager" ]]; then
        echo "error: build-{{m}}/nythera-file-manager is missing; run 'just build {{m}}' before installing" >&2
        exit 1
    fi
    meson install --no-rebuild -C build-{{m}}

uninstall m: (_validate-mode m)
    #!/usr/bin/env bash
    set -euo pipefail
    if [[ ! -f "build-{{m}}/build.ninja" ]]; then
        echo "error: build-{{m}} is missing or was not configured with the Ninja backend; nothing to uninstall" >&2
        exit 1
    fi
    ninja -C build-{{m}} uninstall

# Validate staged, unstaged and untracked implementation files.
validate-changes:
    python3 tools/validate-changes.py "{{build-dir}}"

_check_formatter:
    #!/usr/bin/env bash
    set -euo pipefail
    version="$(clang-format --version)"
    echo "$version"
    if [[ ! "$version" =~ version\ ([0-9]+)\. ]] || [[ "${BASH_REMATCH[1]}" -lt 22 ]]; then
        echo "error: formatting requires clang-format 22 or newer; put its bin directory on PATH" >&2
        exit 1
    fi

format: format-code

format-check: format-code-check

format-code: _check_formatter
    find src tests \( -name '*.cpp' -o -name '*.h' \) -print0 | xargs -0 clang-format -i
    find src tests \( -name '*.cpp' -o -name '*.h' \) -print0 | xargs -0 grep -ZlP '\s+$' | xargs -0 -r sed -i 's/[[:space:]]*$//'

format-code-check: _check_formatter
    find src tests \( -name '*.cpp' -o -name '*.h' \) -print0 | xargs -0 clang-format --dry-run -Werror

_clang_tidy m=mode *args: (_validate-mode m)
    #!/usr/bin/env bash
    set -euo pipefail
    meson compile -C "build-{{m}}" generated-headers
    src_root="$(realpath src)"
    tests_root="$(realpath tests)"
    run-clang-tidy -quiet -use-color -p "build-{{m}}" -j "$(nproc)" -header-filter='\.\./(src|tests)/.*' {{args}} "^(${src_root}|${tests_root})/.*"

lint m=mode: (_ensure-configured m)
    just _clang_tidy {{m}} '-warnings-as-errors=*'

fix m=mode: (_ensure-configured m)
    just _clang_tidy {{m}} -fix
    just format-code

clean m=mode: (_validate-mode m)
    #!/usr/bin/env bash
    set -euo pipefail
    if [[ -L compile_commands.json && "$(readlink compile_commands.json)" == "build-{{m}}/compile_commands.json" ]]; then
        rm -f compile_commands.json
    fi
    rm -rf build-{{m}}

rebuild m=mode: (clean m) (build m)

#!/usr/bin/env bash
set -euo pipefail

# Package the Makefile's Windows output and any MinGW runtime DLLs it imports.
cd "$(dirname "$0")/.."
build_dir="build/us_pc"
archive="../sm64coopdx-windows-x64.zip"
cd "$build_dir"

for entry in sm64coopdx.exe coopdx_updater.exe discord_game_sdk.dll mods/time-trial.lua dynos lang palettes; do
    if [[ ! -e "$entry" ]]; then
        printf 'Missing build output: %s\n' "$entry" >&2
        exit 1
    fi
done

declare -A seen=()
queue=(sm64coopdx.exe coopdx_updater.exe discord_game_sdk.dll)
for ((index = 0; index < ${#queue[@]}; index++)); do
    binary="${queue[index]}"
    key="${binary,,}"
    [[ -z "${seen[$key]:-}" ]] || continue
    seen[$key]=1
    imports=$(objdump -p "$binary")
    while IFS= read -r dll; do
        [[ -n "$dll" ]] || continue
        lower="${dll,,}"
        if [[ "$lower" == api-ms-win-* || "$lower" == ext-ms-win-* || -f "/c/Windows/System32/$dll" ]]; then
            continue
        fi
        if [[ "$dll" == */* || "$dll" == *\\* ]]; then
            printf 'Invalid DLL name in %s\n' "$binary" >&2
            exit 1
        fi
        if [[ ! -f "$dll" ]]; then
            if [[ ! -f "/mingw64/bin/$dll" ]]; then
                printf 'Missing DLL %s required by %s\n' "$dll" "$binary" >&2
                exit 1
            fi
            cp "/mingw64/bin/$dll" "$dll"
        fi
        queue+=("$dll")
    done < <(printf '%s\n' "$imports" | awk '$1 == "DLL" && $2 == "Name:" {print $3}')
done

# Recreate the archive so files removed from a previous build do not linger.
if [[ -f "$archive" ]]; then unlink "$archive"; fi
zip -q -r "$archive" sm64coopdx.exe coopdx_updater.exe ./*.dll dynos lang mods palettes
printf 'Created %s/%s\n' "$build_dir" "$archive"

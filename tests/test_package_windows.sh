#!/usr/bin/env bash
set -euo pipefail
repo_root=$(cd "$(dirname "$0")/.." && pwd)
test_dir=$(mktemp -d)
trap 'rm -rf "$test_dir"' EXIT
mkdir -p "$test_dir/tools" "$test_dir/bin" "$test_dir/build/us_pc"/{mods,dynos,lang,palettes}
cp "$repo_root/tools/package_windows.sh" "$test_dir/tools/"
cd "$test_dir/build/us_pc"
touch sm64coopdx.exe coopdx_updater.exe discord_game_sdk.dll sm64_extra.dll mods/time-trial.lua baserom.us.z64
cat > "$test_dir/bin/objdump" <<'MOCK'
#!/usr/bin/env bash
case "$2" in
    sm64coopdx.exe) printf '\tDLL Name: discord_game_sdk.dll\n' ;;
    discord_game_sdk.dll) printf '\tDLL Name: sm64_extra.dll\n' ;;
    sm64_extra.dll) if [[ "${MISSING_DLL:-0}" == 1 ]]; then printf '\tDLL Name: not_found_test.dll\n'; fi ;;
esac
MOCK
chmod +x "$test_dir/bin/objdump"
export PATH="$test_dir/bin:$PATH"
bash "$test_dir/tools/package_windows.sh"
archive="$test_dir/build/sm64coopdx-windows-x64.zip"
unzip -tqq "$archive"
python3 - "$archive" <<'PY'
import sys, zipfile
with zipfile.ZipFile(sys.argv[1]) as archive:
    paths = {name.removeprefix('./') for name in archive.namelist()}
    assert {'sm64coopdx.exe', 'coopdx_updater.exe', 'discord_game_sdk.dll', 'sm64_extra.dll', 'mods/time-trial.lua'} <= paths
    assert not any(name.endswith('.z64') for name in paths)
PY
# A failed dependency check keeps the existing archive intact.
before=$(sha256sum "$archive")
if MISSING_DLL=1 bash "$test_dir/tools/package_windows.sh" 2>/dev/null; then
    printf 'Missing dependency was not rejected\n' >&2
    exit 1
fi
[[ "$before" == "$(sha256sum "$archive")" ]]
printf 'Windows package tests passed\n'

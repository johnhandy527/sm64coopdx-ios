#!/bin/bash
# Rebuild the prebuilt static libraries that CMakeLists.txt links for iOS:
#   Lua 5.3.6, CoopNet (pinned 9d9b3dd + coopnet-ios-fixes.patch), libjuice 1.6.2
# for arm64 device and arm64 simulator.
#
# Usage: ./scripts/build-ios-deps.sh [device|simulator|all]   (default: all)
# Requires: macOS, Xcode command line tools (xcrun), git, curl, tar.
# Outputs:
#   lib/lua/ios/liblua53.a            lib/lua/ios-sim/liblua53.a
#   lib/coopnet/ios/libcoopnet.a      lib/coopnet/ios-sim/libcoopnet.a
#   lib/coopnet/ios/libjuice.a        lib/coopnet/ios-sim/libjuice.a
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$ROOT/build/ios-deps-src"
LUA_VER="5.3.6"
COOPNET_REV="9d9b3dd4e87dba2fa3ca542ae32b73f43df32b0e"
JUICE_TAG="v1.6.2"
WHAT="${1:-all}"

if ! command -v xcrun >/dev/null 2>&1; then
    echo "Error: xcrun not found. This script must run on macOS with Xcode." >&2
    exit 1
fi

mkdir -p "$SRC"

fetch_lua() {
    if [ ! -d "$SRC/lua-$LUA_VER" ]; then
        echo "==> Fetching Lua $LUA_VER ..."
        curl -fsSL "https://www.lua.org/ftp/lua-$LUA_VER.tar.gz" | tar -xz -C "$SRC"
    fi
    # iOS has no system(): newer SDKs (Xcode 26+) mark it unavailable, which is
    # a hard error in loslib.c's os.execute. Make os.execute report "no shell"
    # the way Lua 5.4 does under LUA_USE_IOS. Idempotent.
    local loslib="$SRC/lua-$LUA_VER/src/loslib.c"
    if grep -q 'int stat = system(cmd);' "$loslib"; then
        sed -i '' 's/int stat = system(cmd);/int stat = ((void)cmd, -1); \/\* iOS: no system() \*\//' "$loslib"
    fi
}

fetch_juice() {
    if [ ! -d "$SRC/libjuice" ]; then
        echo "==> Fetching libjuice $JUICE_TAG ..."
        git clone --depth 1 --branch "$JUICE_TAG" https://github.com/paullouisageneau/libjuice.git "$SRC/libjuice"
    fi
}

fetch_coopnet() {
    if [ ! -d "$SRC/coopnet" ]; then
        echo "==> Fetching CoopNet $COOPNET_REV ..."
        git clone https://github.com/coop-deluxe/coopnet.git "$SRC/coopnet"
        git -C "$SRC/coopnet" checkout "$COOPNET_REV"
        git -C "$SRC/coopnet" apply "$ROOT/lib/coopnet/ios/coopnet-ios-fixes.patch"
    fi
}

build_variant() {
    local variant="$1"
    local sdk target out_lua out_coop
    if [ "$variant" = "device" ]; then
        sdk="iphoneos"; target="arm64-apple-ios15.0"
        out_lua="$ROOT/lib/lua/ios"; out_coop="$ROOT/lib/coopnet/ios"
    else
        sdk="iphonesimulator"; target="arm64-apple-ios15.0-simulator"
        out_lua="$ROOT/lib/lua/ios-sim"; out_coop="$ROOT/lib/coopnet/ios-sim"
    fi
    local sysroot obj="$SRC/obj-$variant"
    sysroot="$(xcrun --sdk "$sdk" --show-sdk-path)"
    mkdir -p "$out_lua" "$out_coop" "$obj/lua" "$obj/juice" "$obj/coopnet"

    echo "==> Building Lua $LUA_VER ($variant)..."
    local lua_src="$SRC/lua-$LUA_VER/src"
    for f in "$lua_src"/*.c; do
        case "$(basename "$f")" in lua.c|luac.c|onelua.c) continue ;; esac
        xcrun --sdk "$sdk" clang -target "$target" -isysroot "$sysroot" \
            -O2 -fPIC -DLUA_USE_POSIX -I"$lua_src" -c "$f" -o "$obj/lua/$(basename "${f%.c}").o"
    done
    xcrun --sdk "$sdk" ar rcs "$out_lua/liblua53.a" "$obj"/lua/*.o
    xcrun --sdk "$sdk" ranlib "$out_lua/liblua53.a"

    echo "==> Building libjuice $JUICE_TAG ($variant)..."
    local juice_src="$SRC/libjuice"
    for f in "$juice_src"/src/*.c; do
        xcrun --sdk "$sdk" clang -target "$target" -isysroot "$sysroot" \
            -O2 -fPIC -DRELEASE=1 -DUSE_NETTLE=0 -DJUICE_STATIC \
            -I"$juice_src/include" -I"$juice_src/include/juice" -I"$juice_src/src" -c "$f" -o "$obj/juice/$(basename "${f%.c}").o"
    done
    xcrun --sdk "$sdk" ar rcs "$out_coop/libjuice.a" "$obj"/juice/*.o
    xcrun --sdk "$sdk" ranlib "$out_coop/libjuice.a"

    echo "==> Building CoopNet ($variant)..."
    local coop_src="$SRC/coopnet"
    for f in "$coop_src"/common/*.cpp; do
        xcrun --sdk "$sdk" clang++ -target "$target" -isysroot "$sysroot" \
            -std=c++17 -O2 -fPIC -DOSX_BUILD=1 -DJUICE_STATIC \
            -I"$coop_src/common" -I"$coop_src/lib/include" -I"$juice_src/include" \
            -c "$f" -o "$obj/coopnet/$(basename "${f%.cpp}").o"
    done
    xcrun --sdk "$sdk" ar rcs "$out_coop/libcoopnet.a" "$obj"/coopnet/*.o
    xcrun --sdk "$sdk" ranlib "$out_coop/libcoopnet.a"
}

case "$WHAT" in
    device)    fetch_lua; fetch_juice; fetch_coopnet; build_variant device ;;
    simulator) fetch_lua; fetch_juice; fetch_coopnet; build_variant simulator ;;
    all)       fetch_lua; fetch_juice; fetch_coopnet; build_variant device; build_variant simulator ;;
    *) echo "Usage: $0 [device|simulator|all]" >&2; exit 2 ;;
esac
echo "==> iOS dependencies built."

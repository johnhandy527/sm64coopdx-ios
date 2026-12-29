#!/bin/bash
set -e

# SM64CoopDX iOS Build Script
# Requires: macOS, Xcode + iOS SDK, CMake, make

BUILD_ROOT="build-ios"
CONFIG="Release"
IPA_NAME="sm64coopdx.ipa"
# SDL2 is not vendored (lib/SDL2-source is gitignored); CMake add_subdirectory()s it,
# so a fresh checkout has to fetch it before configuring. Both patches in patches/
# apply cleanly to every 2.32.x release; pin the newest.
SDL2_TAG="${SDL2_TAG:-release-2.32.10}"
SDL2_SRC="lib/SDL2-source"

# CFBundleShortVersionString for the IPA, resolved in priority order:
#   1. APP_VERSION env var, if set   (e.g. APP_VERSION=1.2.3 ./build_ios.sh)
#   2. latest version in apps.json   (single source of truth for the published version)
# apps.json's top version is what AltStore/SideStore install, so deriving the IPA
# version from it keeps the bundle and the source feed in lockstep automatically.
APP_VERSION="${APP_VERSION:-$(python3 -c "import json;print(json.load(open('apps.json'))['apps'][0]['versions'][0]['version'])" 2>/dev/null)}"
[ -z "$APP_VERSION" ] && APP_VERSION="1.0"

# ---- Prerequisites check ----
# Reports everything that is missing in one pass instead of dying on the first
# missing tool, because the usual failure is "this is not a Mac" and a one line
# error hides the other four things that are also absent.
preflight() {
    echo "== Preflight =="
    echo "host:      $(uname -s) $(uname -m)"
    echo "version:   $APP_VERSION (from apps.json)"
    echo "output:    $IPA_NAME"
    echo

    if [ "$(uname -s)" != "Darwin" ]; then
        echo "note: this script needs macOS. The IPA cannot be produced on $(uname -s):"
        echo "      iOS apps are built against Apple's SDK with Apple's toolchain, and"
        echo "      that SDK only ships with Xcode. Use a Mac, or push a v* tag and let"
        echo "      .github/workflows/build-ios.yaml build it on a macOS runner."
        echo
    fi

    FAILED=0
    require() {
        local name="$1" hint="$2"
        if [ -z "$(command -v "$name" 2>/dev/null)" ]; then
            echo "missing:   $name — $hint"
            FAILED=1
        else
            echo "found:     $name"
        fi
    }

    require cmake "brew install cmake"
    require make "install the Xcode command line tools: xcode-select --install"
    require python3 "needed to read the version out of apps.json"
    require xcrun "install Xcode from the App Store"

    if command -v xcrun &> /dev/null; then
        if xcrun --sdk iphoneos --show-sdk-path &> /dev/null; then
            echo "found:     iOS SDK ($(xcrun --sdk iphoneos --show-sdk-path))"
        else
            echo "missing:   iOS SDK — install Xcode and run xcodebuild -downloadPlatform iOS"
            FAILED=1
        fi
        if xcrun --sdk iphonesimulator --show-sdk-path &> /dev/null; then
            echo "found:     iOS Simulator SDK ($(xcrun --sdk iphonesimulator --show-sdk-path))"
        else
            echo "missing:   iOS Simulator SDK — install Xcode and run xcodebuild -downloadPlatform iOS"
            FAILED=1
        fi
    else
        echo "missing:   iOS SDK — install Xcode from the App Store"
        FAILED=1
    fi

    # The asset step is a full desktop build, so its macOS dependencies are part of
    # building an IPA. Missing glew/sdl2 here used to surface 20 minutes into make.
    require pkg-config "brew install pkg-config"
    if command -v sdl2-config &> /dev/null; then
        echo "found:     sdl2 ($(sdl2-config --version 2>/dev/null))"
    else
        echo "missing:   sdl2 — brew install sdl2"
        FAILED=1
    fi
    if command -v pkg-config &> /dev/null && pkg-config --exists glew 2>/dev/null; then
        echo "found:     glew ($(pkg-config --modversion glew 2>/dev/null))"
    else
        echo "missing:   glew — brew install glew"
        FAILED=1
    fi

    if [ -d "$SDL2_SRC" ]; then
        echo "found:     $SDL2_SRC"
    else
        echo "fetch:     $SDL2_SRC is missing, the build will clone $SDL2_TAG"
    fi

    if [ -f "baserom.us.z64" ]; then
        local romsize
        romsize=$(wc -c < "baserom.us.z64" | tr -d ' ')
        echo "found:     baserom.us.z64 ($romsize bytes)"
        if [ "$romsize" != "8388608" ]; then
            echo "warning:   baserom.us.z64 should be 8388608 bytes; this is not the US ROM"
        fi
    else
        echo "missing:   baserom.us.z64 — place your US base ROM in the repo root"
        FAILED=1
    fi

    echo
    if [ "$FAILED" -ne 0 ]; then
        echo "==> Preflight failed. Fix the items above before building."
        return 1
    fi
    echo "==> Preflight passed, this machine can build $IPA_NAME."
    return 0
}

check_prerequisites() {
    preflight || exit 1
}

# ---- Desktop build (generates assets) ----
desktop() {
    echo "==> Building desktop version..."
    # Build tools first (Makefile's two-pass restart can miss them)
    make -C tools
    # Pre-create all build output directories (Makefile's mkdir can miss them on fresh builds)
    for dir in src actors levels bin data sound textures text lib include; do
        find "$dir" -type d 2>/dev/null | while read d; do mkdir -p "build/us_pc/$d"; done
    done
    mkdir -p build/us_pc/assets build/us_pc/rsp build/us_pc/include build/us_pc/res
    # Pre-generate texture .inc.c files (Makefile can't resolve these deps on fresh builds)
    find actors levels textures -name "*.png" | while read png; do
        inc="build/us_pc/${png%.png}.inc.c"
        if [ ! -f "$inc" ]; then
            fmt=$(echo "$png" | sed 's/.*\.\(.*\)\.png/\1/')
            mkdir -p "$(dirname "$inc")"
            tools/n64graphics -s u8 -i "$inc" -g "$png" -f "$fmt" 2>/dev/null || true
        fi
    done
    # Pre-copy coopnet dylibs into build dir (Makefile's COOPNET_LIBS rule collides with BUILD_DIR target)
    if [ "$(uname -m)" = "arm64" ]; then
        COOPNET_SRC="lib/coopnet/mac_arm"
    else
        COOPNET_SRC="lib/coopnet/mac_intel"
    fi
    cp -f "$COOPNET_SRC/libcoopnet.dylib" "$COOPNET_SRC/libjuice.1.6.2.dylib" build/us_pc/
    make -j$(sysctl -n hw.ncpu)
    # Post-fix GLEW in app bundle (Makefile hardcodes libGLEW.2.2.0 but brew may ship 2.3+)
    APP_MACOS_DIR="build/us_pc/sm64coopdx.app/Contents/MacOS"
    if [ -d "$APP_MACOS_DIR" ] && [ ! -f "$APP_MACOS_DIR/libGLEW.dylib" ]; then
        GLEW_REF=$(otool -L "$APP_MACOS_DIR/sm64coopdx" 2>/dev/null | awk '/libGLEW/{print $1; exit}')
        if [ -n "$GLEW_REF" ] && [ -e "$GLEW_REF" ]; then
            cp "$GLEW_REF" "$APP_MACOS_DIR/libGLEW.dylib"
            install_name_tool -change "$GLEW_REF" @executable_path/libGLEW.dylib "$APP_MACOS_DIR/sm64coopdx" >/dev/null 2>&1
            install_name_tool -id @executable_path/libGLEW.dylib "$APP_MACOS_DIR/libGLEW.dylib" >/dev/null 2>&1
            codesign --force --deep --sign - "$APP_MACOS_DIR/libGLEW.dylib" >/dev/null 2>&1
        fi
    fi
    echo "==> Desktop build complete."
}

# ---- Generate Xcode project ----
# ---- SDL2 source ----
# Pinned in scripts/fetch-sdl2.sh (release-2.32.10).
fetch_sdl2() {
    ./scripts/fetch-sdl2.sh
}

# $1 = device | simulator
generate() {
    local platform="${1:-device}"
    local build_dir sdk
    if [ "$platform" = "simulator" ]; then
        build_dir="$BUILD_ROOT/simulator"
        sdk="iphonesimulator"
    else
        build_dir="$BUILD_ROOT/device"
        sdk="iphoneos"
    fi

    fetch_sdl2
    echo "==> Generating Xcode project for $platform (version $APP_VERSION)..."
    cmake -B "$build_dir" -G Xcode \
        -DCMAKE_SYSTEM_NAME=iOS \
        -DCMAKE_OSX_SYSROOT="$sdk" \
        -DCMAKE_OSX_ARCHITECTURES=arm64 \
        -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 \
        -DIOS_MARKETING_VERSION="$APP_VERSION"
    echo "==> Xcode project generated at $build_dir/"
}

# ---- Build ----
# $1 = device | simulator
build() {
    local platform="${1:-device}"
    local build_dir config_dir destination
    if [ "$platform" = "simulator" ]; then
        build_dir="$BUILD_ROOT/simulator"
        config_dir="Release-iphonesimulator"
        destination="generic/platform=iOS Simulator"
    else
        build_dir="$BUILD_ROOT/device"
        config_dir="Release-iphoneos"
        destination="generic/platform=iOS"
    fi

    # Always regenerate: cmake reconfigure is cheap (~0.1s, not a recompile) and ensures
    # version changes and edits to platform/ios/Info.plist propagate into the Xcode project.
    generate "$platform"

    echo "==> Building $platform ($CONFIG, version $APP_VERSION)..."
    cmake --build "$build_dir" --config "$CONFIG" -- \
        -destination "$destination" \
        CODE_SIGNING_ALLOWED=NO MARKETING_VERSION="$APP_VERSION"
    echo "==> Build succeeded: $build_dir/$config_dir/sm64coopdx.app"
}

# ---- Clean ----
clean() {
    if [ -d "$BUILD_ROOT" ]; then
        echo "==> Cleaning..."
        rm -rf "$BUILD_ROOT"
        echo "==> Clean done."
    fi
}

# ---- Package IPA ----
ipa() {
    APP_PATH="$BUILD_ROOT/device/$CONFIG-iphoneos/sm64coopdx.app"

    if [ ! -d "$APP_PATH" ]; then
        echo "Error: App bundle not found. Run './build_ios.sh build device' first."
        exit 1
    fi

    echo "==> Packaging IPA..."
    # resolve the destination before cd-ing, $OLDPWD is fragile inside a subshell
    OUT_DIR="$(pwd)"
    TMPDIR=$(mktemp -d)
    mkdir -p "$TMPDIR/Payload"
    cp -R "$APP_PATH" "$TMPDIR/Payload/"
    (cd "$TMPDIR" && zip -r -q "$OUT_DIR/$IPA_NAME" Payload/)
    rm -rf "$TMPDIR"
    # the exact byte size is what goes into the "size" field of apps.json
    echo "==> Created $IPA_NAME ($(du -h "$OUT_DIR/$IPA_NAME" | cut -f1), $(wc -c < "$OUT_DIR/$IPA_NAME" | tr -d ' ') bytes)"
}

# ---- Dependencies ----
deps() {
    ./scripts/build-ios-deps.sh "${1:-all}"
}

# ---- Full pipeline ----
all() {
    check_prerequisites
    desktop
    if [ ! -f "lib/lua/ios-sim/liblua53.a" ] || [ ! -f "lib/coopnet/ios-sim/libcoopnet.a" ] || [ ! -f "lib/coopnet/ios-sim/libjuice.a" ]; then
        echo "==> Simulator dependency slices missing; building them..."
        deps simulator
    fi
    build device
    build simulator
    ipa
}

# ---- Usage ----
usage() {
    echo "Usage: ./build_ios.sh <command> [device|simulator]"
    echo ""
    echo "Commands:"
    echo "  fetch              Fetch pinned SDL2 2.32.10 source into lib/SDL2-source"
    echo "  deps [target]      Rebuild Lua/CoopNet/libjuice for device/simulator/all"
    echo "  generate [target]  Generate Xcode project (default: device)"
    echo "  build [target]     Build the app (default: device; simulator for arm64 sim)"
    echo "  clean              Clean build artifacts"
    echo "  ipa                Package device .app into .ipa for sideloading"
    echo "  desktop            Build native desktop (macOS) .app bundle at build/us_pc/sm64coopdx.app"
    echo "  all                Full pipeline: desktop assets + device + simulator + IPA"
    echo "  preflight          Report missing prerequisites without building anything"
    echo ""
    echo "Prerequisites:"
    echo "  - macOS with Xcode and iOS SDK installed"
    echo "  - CMake (brew install cmake)"
}

# ---- Entry point ----
case "${1:-}" in
    fetch)          fetch_sdl2 ;;
    deps)           deps "${2:-all}" ;;
    generate)       check_prerequisites; generate "${2:-device}" ;;
    build)          check_prerequisites; build "${2:-device}" ;;
    clean)          clean ;;
    ipa)            ipa ;;
    desktop)        check_prerequisites; desktop ;;
    all)            all ;;
    preflight)      preflight ;;
    help|-h|--help) usage ;;
    *)              all ;;
esac

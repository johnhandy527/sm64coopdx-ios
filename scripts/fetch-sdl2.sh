#!/bin/bash
# Fetch the pinned SDL2 source tree required by CMakeLists.txt.
# lib/SDL2-source is gitignored, so a fresh clone has no SDL2; run this once
# (build_ios.sh does it automatically) before configuring the iOS build.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEST="$ROOT/lib/SDL2-source"
PIN="release-2.32.10"
URL="https://github.com/libsdl-org/SDL.git"

if [ -f "$DEST/CMakeLists.txt" ] && [ -f "$DEST/include/SDL.h" ]; then
    echo "==> SDL2 source already present at $DEST"
    exit 0
fi

echo "==> Fetching SDL2 $PIN into $DEST ..."
rm -rf "$DEST"
if command -v git >/dev/null 2>&1; then
    git clone --depth 1 --branch "$PIN" "$URL" "$DEST"
else
    TMP="$(mktemp -d)"
    curl -fsSL "https://github.com/libsdl-org/SDL/archive/refs/tags/$PIN.tar.gz" | tar -xz -C "$TMP"
    mv "$TMP"/SDL-* "$DEST"
    rm -rf "$TMP"
fi
echo "==> SDL2 $PIN ready."

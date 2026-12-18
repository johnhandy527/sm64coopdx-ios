#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
test_bin=$(mktemp "${TMPDIR:-/tmp}/ios-controller-test.XXXXXX")
trap 'rm -f "$test_bin"' EXIT HUP INT TERM
${CC:-cc} -std=gnu11 -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -DNON_MATCHING -DAVOID_UB -DVERSION_US -DF3DEX_GBI_2E -DF3DEX_GBI_SHARED \
    -D_LANGUAGE_C -DNO_SEGMENTED_MEMORY -DSTDC_HEADERS -DWIDESCREEN -DTEXTURE_FIX \
    -DBETTERCAMERA -DEXT_OPTIONS_MENU -DIMMEDIATELOAD -DDYNOS -DCOOP -DUSE_GLES \
    -DRAPI_GL=1 -DWAPI_SDL2=1 -DAAPI_SDL2=1 -DCAPI_SDL2=1 -DHAVE_SDL2=1 \
    -DTARGET_IOS -DHANDHELD -DTOUCH_CONTROLS -DCOOPNET -DJUICE_STATIC \
    -Iinclude -Isrc -I. -Isound -Ilib/lua/include -Ilib/coopnet/include \
    -Ibuild/us_pc -Ibuild/us_pc/include tests/ios_controller_test.c -lSDL2 -lm -o "$test_bin"
"$test_bin"

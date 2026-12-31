#!/bin/bash
# vkd3d-proton (d3d12.dll, d3d12core.dll) as ARM64EC. Only 64-bit games use Direct3D 12.
#   horizon/build-vkd3d.sh <vkd3d-proton folder>
# WINEBUILD: winebuild from Steamgrator-Wine's build. Needed only for the last step.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$(cd "${1:?usage: build-vkd3d.sh <vkd3d-proton folder>}" && pwd)
OUT=$HERE/../build/vkd3d
[ -f "$SRC/libs/vkd3d/local_share.c" ] || git -C "$SRC" apply "$HERE/vkd3d-local-share.patch"
if [ ! -f "$OUT/build.ninja" ]; then
    meson setup "$OUT" "$SRC" --cross-file "$HERE/cross-arm64ec.txt" --cross-file "$HERE/cross-vkd3d.txt" \
        --buildtype release --prefix "$(realpath -m "$OUT")/install" --bindir "$(realpath -m "$OUT")/install" --strip
fi
ninja -C "$OUT" install
# marked as builtin, so they replace Wine's d3d12, which can't use DXVK's dxgi
if [ -n "${WINEBUILD:-}" ]; then "$WINEBUILD" --builtin "$OUT"/install/*.dll
else echo "WINEBUILD is not set: Wine will not take these DLLs over its own"; fi

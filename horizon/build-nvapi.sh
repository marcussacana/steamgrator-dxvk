#!/bin/bash
# DXVK-NVAPI, for the app's optional module: ARM64EC, or x86 with ARCH=i386.
#   horizon/build-nvapi.sh <dxvk-nvapi folder>
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$(cd "${1:?usage: build-nvapi.sh <dxvk-nvapi folder>}" && pwd)
ARCH=${ARCH:-arm64ec} CROSS=$(mktemp)
cp "$HERE/cross-$ARCH.txt" "$CROSS"
# x86_64 is what gives the 64-bit names, the code is still ARM64EC
[ "$ARCH" = i386 ] || sed -i "s/^cpu_family = .*/cpu_family = 'x86_64'/" "$CROSS"
OUT=$(realpath -m "$HERE/../build/nvapi-$ARCH")
if [ ! -f "$OUT/build.ninja" ]; then
    meson setup "$OUT" "$SRC" --cross-file "$CROSS" --buildtype release -Denable_tests=false \
        --prefix "$OUT/install" --bindir "$OUT/install" --strip
fi
ninja -C "$OUT" install

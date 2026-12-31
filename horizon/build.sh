#!/bin/bash
# DXVK as ARM64EC, or x86 with ARCH=i386 for 32-bit games. Needs llvm-mingw, meson and ninja, see README.md.
#   horizon/build.sh        the DLLs go to build/<arch>/install
set -e
SRC=$(cd "$(dirname "$0")/.." && pwd)
ARCH=${ARCH:-arm64ec}
case $ARCH in
    arm64ec|i386) OUT=$SRC/build/$ARCH ;;
    *) echo "ARCH: arm64ec or i386"; exit 1 ;;
esac
if [ ! -f "$OUT/build.ninja" ]; then
    meson setup "$OUT" "$SRC" --cross-file "$SRC/horizon/cross-$ARCH.txt" --buildtype release \
        --prefix "$OUT/install" --bindir "$OUT/install" --strip
fi
ninja -C "$OUT" install

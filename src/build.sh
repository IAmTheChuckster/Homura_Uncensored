#!/bin/sh
# Build the proxy dsound.dll (32-bit) with MinGW-w64. Run from WSL or any Linux with
# i686-w64-mingw32-gcc installed:  sh src/build.sh
# Output: release/dsound.dll -> copy next to game.exe
set -e
here=$(cd "$(dirname "$0")" && pwd)
out="$here/../release"
mkdir -p "$out"
i686-w64-mingw32-gcc -O2 -Wall -Wextra -shared -static-libgcc \
    -o "$out/dsound.dll" "$here/shim.c" "$here/dsound.def" \
    -Wl,--enable-stdcall-fixup -lwinmm -lgdi32 -lole32 -ldxguid -lm
echo "built $out/dsound.dll"

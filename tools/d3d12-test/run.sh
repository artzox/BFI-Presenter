#!/bin/sh
# Direct3D 12 without a game or a graphics card (MinGW-w64, Wine 9, Mesa's lavapipe, Xvfb). D3DCOMPILER = Microsoft's d3dcompiler_47.dll.
set -e
cd "$(dirname "$0")"
B=${BUILD:-/tmp/bfi-d3d12-test}; mkdir -p "$B"
# the shaders the add-on was built with, where they are there: they have to be for this source
R=; if [ -f ../../dx/bfi_shaders.bin ]; then (cd ../../dx && x86_64-w64-mingw32-windres bfi_shaders.rc -O coff -o "$B/shaders.o"); R="$B/shaders.o -DSHADERS_IN"; fi
x86_64-w64-mingw32-g++ -O1 -std=c++17 -static -w -DImTextureID=ImU64 -I ../../third_party/reshade/include -I ../../third_party/mingw-shim d3d12_test.cpp $R -o "$B/d3d12_test.exe" \
    -ld3d12 -ldxgi -luser32 -ldxguid -lole32 -ladvapi32 -lversion -lgdi32
[ -n "$D3DCOMPILER" ] && cp "$D3DCOMPILER" "$B/"
cd "$B"
env -i ${CAP_FIRST:+CAP_FIRST=$CAP_FIRST} ${TIMES_FIRST:+TIMES_FIRST=$TIMES_FIRST} ${FIND_FIRST:+FIND_FIRST=$FIND_FIRST} HOME="$HOME" PATH="$PATH" WINEDEBUG=-all WINEDLLOVERRIDES=d3dcompiler_47=n VK_ICD_FILENAMES=${VK_ICD:-/usr/share/vulkan/icd.d/lvp_icd.json} xvfb-run -a wine ./d3d12_test.exe

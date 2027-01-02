#!/bin/sh
# Cross-build the DX add-on with MinGW-w64 (Linux, WSL or MSYS2).
# Output here: BFIPresenter.addon64 (64-bit games) and BFIPresenter.addon32 (32-bit games).
set -e
cd "$(dirname "$0")"
TP=../third_party
# the shaders, compiled now instead of at a game's first start (optional: needs Wine and D3DCOMPILER=<d3dcompiler_47.dll>)
python3 ../tools/shader-build/build_shaders.py
R64=; R32=
if [ -f bfi_shaders.bin ]; then
    x86_64-w64-mingw32-windres bfi_shaders.rc -O coff -o bfi_shaders64.o; R64=bfi_shaders64.o
    i686-w64-mingw32-windres bfi_shaders.rc -O coff -o bfi_shaders32.o; R32=bfi_shaders32.o
fi
x86_64-w64-mingw32-g++ -O2 -std=c++17 -shared -static \
    -I "$TP/reshade/include" -I "$TP/mingw-shim" \
    bfi_presenter.cpp $R64 -o BFIPresenter.addon64 \
    -ld3d12 -ldxgi -luser32 -ldxguid -lole32 -ladvapi32 -lversion
i686-w64-mingw32-g++ -O2 -std=c++17 -msse2 -mfpmath=sse -shared -static \
    -I "$TP/reshade/include" -I "$TP/mingw-shim" \
    bfi_presenter.cpp $R32 -o BFIPresenter.addon32 \
    -ld3d12 -ldxgi -luser32 -ldxguid -lole32 -ladvapi32 -lversion
echo "built dx/BFIPresenter.addon64 and dx/BFIPresenter.addon32"

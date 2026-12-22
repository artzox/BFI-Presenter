#!/bin/bash
# Builds BFITestGame.exe and its DLSS stand-in (nvngx.dll) into build/. Needs mingw-w64.
set -e
cd "$(dirname "$0")"; mkdir -p build
F="-O2 -std=c++17 -static -s -Wall -Wno-cast-function-type -Wno-missing-field-initializers"
x86_64-w64-mingw32-g++ $F -shared -o build/nvngx.dll nvngx_standin.cpp
x86_64-w64-mingw32-g++ $F -municode -mwindows -o build/BFITestGame.exe test_game.cpp -ld3d12 -ldxgi -ld3dcompiler_47 -luser32 -lgdi32 -lwinmm

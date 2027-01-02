#!/bin/sh
# Draws and clicks through the settings window without a game (MinGW-w64 and Wine). IMGUI = a checkout of Dear ImGui v1.91.8-docking.
set -e
cd "$(dirname "$0")"
IMGUI=${IMGUI:?set IMGUI to a checkout of Dear ImGui v1.91.8-docking}
B=${BUILD:-/tmp/bfi-window-test}
FONT=${FONT:-/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf}
CC="x86_64-w64-mingw32-g++ -O1 -std=c++17 -static -w -DImTextureID=ImU64"
mkdir -p "$B/out" "$B/game" "$B/gamevk"
if [ ! -f "$B/im4.o" ]; then
    i=1; for f in imgui imgui_draw imgui_tables imgui_widgets; do $CC -DImGui=ImGuiReal -I "$IMGUI" -c "$IMGUI/$f.cpp" -o "$B/im$i.o"; i=$((i+1)); done
fi
$CC -I "$IMGUI" -I ../../third_party/reshade/include -c glue.cpp -o "$B/glue.o"
$CC -I ../../third_party/reshade/include -I ../../third_party/mingw-shim window_test.cpp "$B"/im1.o "$B"/im2.o "$B"/im3.o "$B"/im4.o "$B/glue.o" -o "$B/window_test.exe" \
    -Wl,--allow-multiple-definition -ld3d12 -ldxgi -luser32 -ldxguid -lole32 -ladvapi32 -lversion -lgdi32 -limm32
$CC -D_WIN32_WINNT=0x0A00 -I ../../third_party/vulkan-headers -I ../../third_party/reshade/include -I ../../third_party/mingw-shim window_test_vk.cpp "$B"/im1.o "$B"/im2.o "$B"/im3.o "$B"/im4.o "$B/glue.o" -o "$B/window_test_vk.exe" \
    -Wl,--allow-multiple-definition -luser32 -lpsapi -ladvapi32 -lgdi32 -limm32
cp "$FONT" "$B/font.ttf"
cd "$B"
for t in window_test window_test_vk; do
    rm -f game/BFIPresenter.ini gamevk/BFIPresenter.ini "BFI Presenter/user.ini"
    env -i HOME="$HOME" PATH="$PATH" WINEDEBUG=-all wine ./$t.exe font.ttf "${1:-14}"
done

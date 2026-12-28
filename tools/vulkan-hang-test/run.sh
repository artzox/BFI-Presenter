#!/bin/sh
# Runs the Vulkan layer in a small Vulkan program under Wine with a software driver. Fails when the program stops getting frames or when a
# thread takes a lock it already holds (lock_check.cpp). Needs mingw-w64, wine, xvfb and Mesa's lavapipe.   sh run.sh [seconds]
set -e
here=$(cd "$(dirname "$0")" && pwd); root=$(cd "$here/../.." && pwd); S=${1:-30}
T=$(mktemp -d); cd "$root/vulkan"
x86_64-w64-mingw32-g++ -std=c++17 -O2 -shared -static -w -D_WIN32_WINNT=0x0A00 -I ../third_party/vulkan-headers -I ../third_party/reshade/include -I ../third_party/mingw-shim \
  bfi_presenter_vk.cpp "$here/lock_check.cpp" -Wl,--wrap=pthread_mutex_lock,--wrap=pthread_mutex_unlock -o "$T/BFIPresenterVK.dll" -luser32 -lpsapi
x86_64-w64-mingw32-g++ -O1 -std=c++17 -static -w -I ../third_party/vulkan-headers "$here/vk_app.cpp" -o "$T/app.exe"
cd "$T"; printf '[BFI]\nEnabled=1\nHitchGuard=0\nFrameWarp=1\nFrameWarpHalfway=1\nLogEveryStart=1\n' > BFIPresenter.ini
env -i HOME="$HOME" PATH="$PATH" WINEDEBUG=-all VK_ICD_FILENAMES=${ICD:-/usr/share/vulkan/icd.d/lvp_icd.json} \
  timeout -k 2 $((S + 60)) xvfb-run -a -s "-screen 0 1280x720x24" wine app.exe "$S" > out.txt 2>&1 || true
tail -3 out.txt; [ -f double.txt ] && { echo "FAILED: a lock taken twice"; cat double.txt; exit 1; }
grep -q '^done:' out.txt || { echo "FAILED: the program stopped getting frames"; tail -5 BFIPresenterVK.log; exit 1; }
echo OK

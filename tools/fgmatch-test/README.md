# Frame generation: telling rendered frames from generated ones

`fgmatch_test.cpp` tests `common/bfi_fgmatch.h`: `g++ -O2 -std=c++17 fgmatch_test.cpp -o /tmp/t && /tmp/t`. With the name stems of unpacked
captures (1920x1296, three 32-bit values a pixel) it also checks that no frame is taken for another.

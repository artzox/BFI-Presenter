// Unpacks a frame capture (BFICapture_*.bfc, dx/bfi_capture.h): unpack file.bfc out-prefix -> prefix.txt (its header) and
// prefix.picture / .vectors / .depth, raw 32-bit unsigned values, channels interleaved.
#include "../../common/bfi_pack.h"
#include <cstdio>
#include <string>
int main(int argc, char **argv)
{
    if (argc < 3) return 1;
    FILE *f = fopen(argv[1], "rb"); if (!f) return 1;
    std::vector<uint8_t> b; uint8_t t[65536]; size_t n; while ((n = fread(t, 1, sizeof(t), f)) > 0) b.insert(b.end(), t, t + n); fclose(f);
    size_t hs = 0; int used = 0; b.push_back(0);
    if (sscanf((const char *)b.data(), "BFC1 %zu%n", &hs, &used) != 1 || used + 1 + hs + 1 > b.size() || hs > 100000) { fprintf(stderr, "not a capture\n"); return 1; }
    const std::string h((const char *)b.data() + used + 1, hs); const size_t base = used + 1 + hs, total = b.size() - 1;
    const std::string pre = argv[2]; FILE *o = fopen((pre + ".txt").c_str(), "wb"); if (!o) return 1; fwrite(h.data(), 1, h.size(), o); fclose(o);
    for (const char *k : { "picture", "vectors", "depth", "nohud", "withhud", "held", "hudtex", "hudalpha" })
    {
        const size_t i = h.find(std::string(k) + "="); if (i == std::string::npos) continue;
        unsigned x, y, w, hh; int ch, by, fmt, diff; size_t at, len;
        if (sscanf(h.c_str() + i + strlen(k) + 1, "%u,%u,%u,%u,%d,%d,%d,%d,%zu,%zu", &x, &y, &w, &hh, &ch, &by, &fmt, &diff, &at, &len) != 10) return 1;
        if (w > 16384 || hh > 16384 || !w || !hh || ch < 1 || ch > 3 || (by != 2 && by != 4) || at > total - base || len > total - base - at) { fprintf(stderr, "damaged\n"); return 1; }
        std::vector<uint32_t> v; bfipack::Unpack(b.data() + base + at, len, v, w, hh, ch, by, diff != 0);
        if (!(o = fopen((pre + "." + k).c_str(), "wb"))) return 1; fwrite(v.data(), 4, v.size(), o); fclose(o);
    }
    return 0;
}

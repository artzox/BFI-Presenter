// Compiles the DX presenter's shaders while the add-on is built, into dx/bfi_shaders.bin (resource BFISHADERS, dx/bfi_shaders.rc), in the
// format of BFIPresenter_shaders.bin. The add-on uses them only if their key is that of its own source.
//   build_shaders <list: "key <hex>", then "file entry target" a line> <out>
#include <windows.h>
#include <d3dcompiler.h>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
struct Sh { std::string src, entry, target; ID3DBlob *b = nullptr; };
static std::vector<Sh> s; static std::atomic<int> next{0}; static pD3DCompile comp;
static DWORD WINAPI Work(void *)
{
    for (int i; (i = (int)s.size() - 1 - next.fetch_add(1)) >= 0;)
    {
        ID3DBlob *e = nullptr;
        if (FAILED(comp(s[i].src.data(), s[i].src.size(), "bfi_presenter", nullptr, nullptr, s[i].entry.c_str(), s[i].target.c_str(), D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &s[i].b, &e)))
        { printf("%s: %s\n", s[i].entry.c_str(), e ? (char *)e->GetBufferPointer() : "failed"); s[i].b = nullptr; }
    }
    return 0;
}
int main(int argc, char **argv)
{
    if (argc < 3) return 2;
    HMODULE m = LoadLibraryA("d3dcompiler_47.dll"); comp = m ? (pD3DCompile)(void *)GetProcAddress(m, "D3DCompile") : nullptr;
    if (!comp) { printf("no d3dcompiler_47.dll\n"); return 1; }
    std::ifstream l(argv[1]); std::string a, b, c; uint64_t key = 0; l >> a >> b; key = strtoull(b.c_str(), nullptr, 16);
    while (l >> a >> b >> c) { std::ifstream f(a, std::ios::binary); s.push_back({ { std::istreambuf_iterator<char>(f), {} }, b, c }); }
    HANDLE t[3]; for (auto &x : t) x = CreateThread(nullptr, 0, Work, nullptr, 0, nullptr); for (auto x : t) WaitForSingleObject(x, INFINITE);
    std::string o = "BFISH001"; o.append((char *)&key, 8);
    for (auto &x : s) { if (!x.b) return 1; const uint32_t n = (uint32_t)x.b->GetBufferSize(); o.append((const char *)&n, 4); o.append((const char *)x.b->GetBufferPointer(), n); }
    std::ofstream(argv[2], std::ios::binary).write(o.data(), (std::streamsize)o.size()); printf("%zu shaders, %zu KB\n", s.size(), o.size() >> 10); return 0;
}

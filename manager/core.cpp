// BFI Presenter Manager -- game discovery, detection and install actions (no UI).
// Copyright (C) 2026 artzox. SPDX-License-Identifier: GPL-3.0-or-later
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winhttp.h>
#include <ntsecapi.h>
#include <sddl.h>
#include <bcrypt.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <atomic>
#include <map>
#include <set>
#include <mutex>
#include <sstream>
#include <string_view>
#include <functional>
#include <memory>
#include "core.h"

namespace fs = std::filesystem;

namespace bfi {

bool ZipExtract(const std::string &data, const std::string &name, std::string &out);   // unzip.cpp

// ------------------------------------------------------------------ strings

std::string U8(const std::wstring &w)
{
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring W(const std::string &s)
{
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::wstring Lower(std::wstring s)
{
    if (!s.empty()) CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}

static std::string LowerA(std::string s)
{
    for (auto &c : s) c = (char)tolower((unsigned char)c);
    return s;
}

static std::string Trim(const std::string &s)
{
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

std::string ApiText(unsigned a)
{
    std::string s;
    auto add = [&](unsigned f, const char *t) { if (a & f) { if (!s.empty()) s += " / "; s += t; } };
    add(ApiD3D12, "D3D12"); add(ApiD3D11, "D3D11"); add(ApiD3D10, "D3D10"); add(ApiD3D9, "D3D9"); add(ApiD3D8, "D3D8");
    add(ApiGL, "OpenGL"); add(ApiVulkan, "Vulkan");
    return s.empty() ? "?" : s;
}

const char *RouteText(Route r)
{
    switch (r)
    {
    case Route::Addon64:     return "DX add-on (64-bit)";
    case Route::Addon32:     return "DX add-on (32-bit)";
    case Route::Vulkan:      return "Vulkan layer";
    case Route::Shader:      return "BFI shader (ReShade effect)";
    case Route::Unsupported: return "Not supported";
    default:                 return "Unknown";
    }
}

// ------------------------------------------------------------------ files

static bool Exists(const std::wstring &p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static bool DirExists(const std::wstring &p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static std::wstring DirOf(const std::wstring &p)
{
    size_t k = p.find_last_of(L"\\/");
    return k == std::wstring::npos ? std::wstring() : p.substr(0, k);
}

static std::wstring NameOf(const std::wstring &p)
{
    size_t k = p.find_last_of(L"\\/");
    return k == std::wstring::npos ? p : p.substr(k + 1);
}

static std::wstring Join(const std::wstring &a, const std::wstring &b)
{
    if (a.empty()) return b;
    if (a.back() == L'\\' || a.back() == L'/') return a + b;
    return a + L"\\" + b;
}

static std::vector<char> ReadBytes(const std::wstring &path, size_t maxBytes)
{
    std::vector<char> v;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return v;
    LARGE_INTEGER sz{};
    GetFileSizeEx(h, &sz);
    size_t n = (size_t)std::min<long long>(sz.QuadPart, (long long)maxBytes);
    v.resize(n);
    size_t got = 0;
    while (got < n)
    {
        DWORD r = 0, want = (DWORD)std::min<size_t>(n - got, 1u << 24);
        if (!ReadFile(h, v.data() + got, want, &r, nullptr) || r == 0) break;
        got += r;
    }
    v.resize(got);
    CloseHandle(h);
    return v;
}

static long long FileSize(const std::wstring &p)
{
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d)) return -1;
    return ((long long)d.nFileSizeHigh << 32) | d.nFileSizeLow;
}

static unsigned long long FileTime(const std::wstring &p)
{
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d)) return 0;
    return ((unsigned long long)d.ftLastWriteTime.dwHighDateTime << 32) | d.ftLastWriteTime.dwLowDateTime;
}

static bool SameContent(const std::wstring &a, const std::wstring &b)
{
    if (FileSize(a) != FileSize(b)) return false;
    return ReadBytes(a, 1u << 30) == ReadBytes(b, 1u << 30);
}

static std::string ReadText(const std::wstring &p)
{
    auto v = ReadBytes(p, 256u << 20);
    return std::string(v.begin(), v.end());
}

// Read-only view of a whole file; pages are read only when touched.
struct Mapped {
    HANDLE file = INVALID_HANDLE_VALUE, map = nullptr;
    const char *data = nullptr;
    size_t size = 0;
    explicit Mapped(const std::wstring &p)
    {
        file = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (file == INVALID_HANDLE_VALUE) return;
        LARGE_INTEGER sz{};
        GetFileSizeEx(file, &sz);
        if (sz.QuadPart == 0) return;
        map = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (map) data = (const char *)MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
        if (data) size = (size_t)sz.QuadPart;
    }
    ~Mapped()
    {
        if (data) UnmapViewOfFile(data);
        if (map) CloseHandle(map);
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    }
    std::string_view view() const { return std::string_view(data ? data : "", size); }
};

// ------------------------------------------------------------------ settings

std::wstring DataDir()
{
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    std::wstring d = (n && n < MAX_PATH) ? std::wstring(buf) : std::wstring(L".");
    d = Join(d, L"BFIPresenter");
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}

static std::wstring SettingsPath() { return Join(DataDir(), L"manager.ini"); }

std::wstring LoadSetting(const wchar_t *key, const wchar_t *def)
{
    wchar_t buf[4096]{};
    GetPrivateProfileStringW(L"Manager", key, def, buf, 4096, SettingsPath().c_str());
    return buf;
}

void SaveSetting(const wchar_t *key, const std::wstring &v)
{
    WritePrivateProfileStringW(L"Manager", key, v.c_str(), SettingsPath().c_str());
}

std::vector<std::wstring> LoadFolders()
{
    std::vector<std::wstring> f;
    int n = GetPrivateProfileIntW(L"Folders", L"Count", 0, SettingsPath().c_str());
    for (int i = 0; i < n; i++)
    {
        wchar_t buf[4096]{};
        GetPrivateProfileStringW(L"Folders", (L"Folder" + std::to_wstring(i + 1)).c_str(), L"", buf, 4096, SettingsPath().c_str());
        if (buf[0]) f.push_back(buf);
    }
    return f;
}

void SaveFolders(const std::vector<std::wstring> &f)
{
    WritePrivateProfileSectionW(L"Folders", L"\0", SettingsPath().c_str());
    WritePrivateProfileStringW(L"Folders", L"Count", std::to_wstring(f.size()).c_str(), SettingsPath().c_str());
    for (size_t i = 0; i < f.size(); i++)
        WritePrivateProfileStringW(L"Folders", (L"Folder" + std::to_wstring(i + 1)).c_str(), f[i].c_str(), SettingsPath().c_str());
}

// ini keys can't hold '=' or start with '[' or ';'; paths never do, but keep the key short and safe anyway.
static std::wstring PathKey(const std::wstring &root)
{
    unsigned long long h = 1469598103934665603ull;
    for (wchar_t c : Lower(root)) { h ^= (unsigned)c; h *= 1099511628211ull; }
    wchar_t b[32];
    swprintf(b, 32, L"%016llx", h);
    return b;
}

std::wstring RouteKey(const std::wstring &root) { return L"Route_" + PathKey(root); }

std::wstring LoadExeOverride(const std::wstring &root)
{
    wchar_t buf[4096]{};
    GetPrivateProfileStringW(L"Exe", PathKey(root).c_str(), L"", buf, 4096, SettingsPath().c_str());
    return buf;
}

void SaveExeOverride(const std::wstring &root, const std::wstring &exe)
{
    WritePrivateProfileStringW(L"Exe", PathKey(root).c_str(), exe.empty() ? nullptr : exe.c_str(), SettingsPath().c_str());
}

// ------------------------------------------------------------------ registry

static std::wstring RegString(HKEY root, const wchar_t *sub, const wchar_t *val, REGSAM extra = 0)
{
    wchar_t buf[2048]{};
    DWORD sz = sizeof(buf);
    if (RegGetValueW(root, sub, val, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | extra, nullptr, buf, &sz) == ERROR_SUCCESS)
        return buf;
    sz = sizeof(buf);     // stricter implementations (Wine) refuse REG_EXPAND_SZ without RRF_NOEXPAND
    if (RegGetValueW(root, sub, val, RRF_RT_REG_SZ | extra, nullptr, buf, &sz) == ERROR_SUCCESS)
        return buf;
    return {};
}

static std::vector<std::wstring> RegSubkeys(HKEY root, const wchar_t *sub)
{
    std::vector<std::wstring> out;
    HKEY k;
    if (RegOpenKeyExW(root, sub, 0, KEY_READ, &k) != ERROR_SUCCESS) return out;
    wchar_t name[512];
    for (DWORD i = 0;; i++)
    {
        DWORD n = 512;
        if (RegEnumKeyExW(k, i, name, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        out.push_back(name);
    }
    RegCloseKey(k);
    return out;
}

static std::vector<std::wstring> RegSubkeysView(HKEY root, const wchar_t *sub, REGSAM view)
{
    std::vector<std::wstring> out;
    HKEY k;
    if (RegOpenKeyExW(root, sub, 0, KEY_READ | view, &k) != ERROR_SUCCESS) return out;
    wchar_t name[512];
    for (DWORD i = 0;; i++)
    {
        DWORD n = 512;
        if (RegEnumKeyExW(k, i, name, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        out.push_back(name);
    }
    RegCloseKey(k);
    return out;
}

static std::vector<std::wstring> RegValueNames(HKEY root, const wchar_t *sub)
{
    std::vector<std::wstring> out;
    HKEY k;
    if (RegOpenKeyExW(root, sub, 0, KEY_READ, &k) != ERROR_SUCCESS) return out;
    std::vector<wchar_t> name(32768);
    for (DWORD i = 0;; i++)
    {
        DWORD n = (DWORD)name.size();
        if (RegEnumValueW(k, i, name.data(), &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        out.emplace_back(name.data(), n);
    }
    RegCloseKey(k);
    return out;
}

// ------------------------------------------------------------------ version info

// Reads a VS_VERSIONINFO string straight from the file: some loaders (and Wine) answer GetFileVersionInfo for
// a file named like a system DLL (dxgi.dll, d3d9.dll) with the system DLL's details instead of the file's own.
static std::string RawVersionString(std::string_view f, const char *key)
{
    std::string k;
    for (const char *p = key; *p; p++) { k += *p; k += '\0'; }
    k += std::string(2, '\0');
    size_t pos = f.size();
    std::string_view fv = f;
    while (pos > 0)
    {
        size_t at = fv.rfind(std::string_view(k.data(), k.size()), pos - 1);
        if (at == std::string_view::npos || at < 6) break;
        pos = at;
        auto w = [&](size_t o) { return (unsigned)(unsigned char)f[o] | ((unsigned)(unsigned char)f[o + 1] << 8); };
        unsigned len = w(at - 6), vlen = w(at - 4), type = w(at - 2);
        if (type != 1 || vlen == 0 || vlen > 256 || len < k.size()) continue;
        size_t v = at + k.size();
        while (v + 1 < f.size() && f[v] == 0 && f[v + 1] == 0 && v < at + k.size() + 4) v += 2;
        std::wstring out;
        for (unsigned i = 0; i < vlen && v + 1 < f.size(); i++, v += 2)
        {
            wchar_t c = (wchar_t)w(v);
            if (!c) break;
            out += c;
        }
        return Trim(U8(out));
    }
    return {};
}

DllInfo ReadDllInfo(const std::wstring &path)
{
    DllInfo d;
    d.path = path;
    {
        Mapped m(path);
        std::string_view f = m.view();
        d.product = RawVersionString(f, "ProductName");
        d.description = RawVersionString(f, "FileDescription");
        d.version = RawVersionString(f, "ProductVersion");
        if (d.version.empty()) d.version = RawVersionString(f, "FileVersion");
        if (!d.product.empty() || !d.description.empty()) return d;
    }
    DWORD dummy = 0, sz = GetFileVersionInfoSizeW(path.c_str(), &dummy);
    if (!sz) return d;
    std::vector<char> buf(sz);
    if (!GetFileVersionInfoW(path.c_str(), 0, sz, buf.data())) return d;
    struct LangCp { WORD lang, cp; } *tr = nullptr;
    UINT trLen = 0;
    std::vector<std::wstring> prefixes;
    if (VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", (void **)&tr, &trLen) && tr)
        for (UINT i = 0; i < trLen / sizeof(LangCp); i++)
        {
            wchar_t p[64];
            swprintf(p, 64, L"\\StringFileInfo\\%04x%04x\\", tr[i].lang, tr[i].cp);
            prefixes.push_back(p);
        }
    prefixes.push_back(L"\\StringFileInfo\\040904b0\\");
    prefixes.push_back(L"\\StringFileInfo\\040904e4\\");
    auto q = [&](const wchar_t *field) -> std::string {
        for (auto &p : prefixes)
        {
            wchar_t *v = nullptr;
            UINT n = 0;
            if (VerQueryValueW(buf.data(), (p + field).c_str(), (void **)&v, &n) && v && n > 1) return Trim(U8(std::wstring(v)));
        }
        return {};
    };
    d.product = q(L"ProductName");
    d.description = q(L"FileDescription");
    d.version = q(L"ProductVersion");
    if (d.version.empty()) d.version = q(L"FileVersion");
    if (d.version.empty())
    {
        VS_FIXEDFILEINFO *fi = nullptr;
        UINT n = 0;
        if (VerQueryValueW(buf.data(), L"\\", (void **)&fi, &n) && fi)
        {
            char v[64];
            snprintf(v, 64, "%u.%u.%u", HIWORD(fi->dwFileVersionMS), LOWORD(fi->dwFileVersionMS), HIWORD(fi->dwFileVersionLS));
            d.version = v;
        }
    }
    return d;
}

static bool InfoHas(const DllInfo &d, const char *what)
{
    std::string w = LowerA(what);
    return LowerA(d.product).find(w) != std::string::npos || LowerA(d.description).find(w) != std::string::npos;
}

// "6.4.1.1924" -> "6.4.1"; ReShade puts the build after the third part
static std::string ShortVersion(const std::string &v)
{
    std::string out;
    int dots = 0;
    for (char c : v)
    {
        if (c == '.' && ++dots == 3) break;
        if (c == ',' ) { if (++dots == 3) break; out += '.'; continue; }
        if (c == ' ') continue;
        out += c;
    }
    return out;
}

int CompareVersions(const std::string &a, const std::string &b)
{
    if (a == b) return 0;
    auto parts = [](const std::string &s) {
        std::vector<int> v;
        int cur = -1;
        size_t i0 = 0;
        while (i0 < s.size() && !(s[i0] >= '0' && s[i0] <= '9')) i0++;   // "v1.0.4", "v.1.0.4"
        for (char c : s.substr(i0))
        {
            if (c >= '0' && c <= '9') cur = (cur < 0 ? 0 : cur * 10) + (c - '0');
            else if (c == '.') { v.push_back(cur < 0 ? 0 : cur); cur = -1; }
            else break;
        }
        if (cur >= 0) v.push_back(cur);
        return v;
    };
    auto pa = parts(a), pb = parts(b);
    if (pa.empty() || pb.empty()) return pa.empty() ? (pb.empty() ? 0 : -1) : 1;
    for (size_t i = 0; i < std::max(pa.size(), pb.size()); i++)
    {
        int x = i < pa.size() ? pa[i] : 0, y = i < pb.size() ? pb[i] : 0;
        if (x != y) return x < y ? -1 : 1;
    }
    // Same numbers: a test build ("1.0.39-t9") comes before its release ("1.0.39"); t9 before t16.
    auto test = [](const std::string &s) -> int {
        size_t d = s.find("-t");
        if (d == std::string::npos) return -1;
        int n = 0;
        for (size_t i = d + 2; i < s.size() && s[i] >= '0' && s[i] <= '9'; i++) n = n * 10 + (s[i] - '0');
        return n;
    };
    int ta = test(a), tb = test(b);
    if (ta == tb) return 0;
    if (ta < 0) return 1;
    if (tb < 0) return -1;
    return ta < tb ? -1 : 1;
}

// The DX add-on carries "BFI Presenter v1.0.2"; the Vulkan layer "BFI Presenter (Vulkan layer) v1.0.2".
const wchar_t *const kShaderFile = L"BFIPresenter_Shader.fx";

#include "shader_fx.inc"

// The app carries the shader too: releases before 1.0.5 don't have it, and a newer app may carry a newer one.
static void UseBundledShader(Source &s)
{
    std::string bundled(kBundledShader);
    const char *key = "BFI Presenter shader v";
    size_t p = bundled.find(key);
    std::string v;
    if (p != std::string::npos)
        for (size_t i = p + strlen(key); i < bundled.size() && (isdigit((unsigned char)bundled[i]) || bundled[i] == '.'); i++) v += bundled[i];
    while (!v.empty() && v.back() == '.') v.pop_back();
    if (!s.shaderFile.empty() && CompareVersions(s.shaderVersion, v) >= 0) return;
    std::wstring d = Join(DataDir(), L"shader");
    CreateDirectoryW(d.c_str(), nullptr);
    std::wstring f = Join(d, kShaderFile);
    std::string have;
    { std::ifstream in{fs::path(f), std::ios::binary}; have.assign(std::istreambuf_iterator<char>(in), {}); }
    if (have != bundled)
    {
        std::ofstream o{fs::path(f), std::ios::binary | std::ios::trunc};
        o << bundled;
        if (!o) return;
    }
    s.shaderFile = f;
    s.shaderVersion = v;
}

std::string ShaderVersionOf(const std::wstring &file)
{
    auto v = ReadBytes(file, 1u << 20);
    if (v.empty()) return {};
    const char *key = "BFI Presenter shader v";
    size_t kl = strlen(key);
    auto it = std::search(v.begin(), v.end(), key, key + kl);
    if (it == v.end()) return "older";
    std::string out;
    auto p = it + kl;
    for (; p != v.end() && ((*p >= '0' && *p <= '9') || *p == '.'); ++p) out += *p;
    while (!out.empty() && out.back() == '.') out.pop_back();
    // test builds carry "-t9" after the number
    if (p != v.end() && *p == '-' && p + 1 != v.end() && p[1] == 't' && p + 2 != v.end() && p[2] >= '0' && p[2] <= '9')
    {
        out += "-t";
        for (p += 2; p != v.end() && *p >= '0' && *p <= '9'; ++p) out += *p;
    }
    return out;
}

std::string BfiVersionOf(const std::wstring &file, bool vulkan)
{
    auto v = ReadBytes(file, 64u << 20);
    if (v.empty()) return {};
    const char *key = vulkan ? "BFI Presenter (Vulkan layer) v" : "BFI Presenter v";
    size_t kl = strlen(key);
    auto it = std::search(v.begin(), v.end(), key, key + kl);
    if (it == v.end()) return vulkan ? "older" : "older than 0.72";
    std::string out;
    auto p = it + kl;
    for (; p != v.end() && ((*p >= '0' && *p <= '9') || *p == '.'); ++p) out += *p;
    while (!out.empty() && out.back() == '.') out.pop_back();
    // test builds carry "-t9" after the number
    if (p != v.end() && *p == '-' && p + 1 != v.end() && p[1] == 't' && p + 2 != v.end() && p[2] >= '0' && p[2] <= '9')
    {
        out += "-t";
        for (p += 2; p != v.end() && *p >= '0' && *p <= '9'; ++p) out += *p;
    }
    return out;
}

// ------------------------------------------------------------------ PE analysis

struct PeInfo { int bits = 0; std::set<std::string> imports; bool ok = false; bool d3d9PerfOnly = false; bool dotnet = false; };
// Many Direct3D 11/12 games import d3d9.dll only for the D3DPERF_* profiler markers: that isn't Direct3D 9.

static PeInfo ReadPe(std::string_view f)
{
    PeInfo pi;
    auto rd16 = [&](size_t o) -> unsigned { return o + 2 <= f.size() ? (unsigned)(unsigned char)f[o] | ((unsigned)(unsigned char)f[o + 1] << 8) : 0; };
    auto rd32 = [&](size_t o) -> unsigned { return o + 4 <= f.size() ? rd16(o) | (rd16(o + 2) << 16) : 0; };
    if (f.size() < 0x40 || f[0] != 'M' || f[1] != 'Z') return pi;
    size_t pe = rd32(0x3c);
    if (pe + 24 > f.size() || memcmp(f.data() + pe, "PE\0\0", 4) != 0) return pi;
    unsigned machine = rd16(pe + 4), nsec = rd16(pe + 6), optSize = rd16(pe + 20);
    pi.bits = machine == 0x14c ? 32 : (machine == 0x8664 || machine == 0xaa64) ? 64 : 0;
    size_t opt = pe + 24;
    unsigned magic = rd16(opt);
    size_t dd = opt + (magic == 0x20b ? 112 : 96);
    unsigned nDirs = rd32(opt + (magic == 0x20b ? 108 : 92));
    size_t sec = opt + optSize;
    auto rva2off = [&](unsigned rva) -> size_t {
        for (unsigned i = 0; i < nsec; i++)
        {
            size_t s = sec + i * 40;
            unsigned va = rd32(s + 12), vsz = rd32(s + 8), raw = rd32(s + 20), rsz = rd32(s + 16);
            unsigned span = std::max(vsz, rsz);
            if (rva >= va && rva < va + span) return (size_t)raw + (rva - va);
        }
        return (size_t)-1;
    };
    // .NET: a PE32 "AnyCPU" assembly (IL only, neither 32BITREQUIRED nor 32BITPREFERRED) runs as a 64-bit
    // process on 64-bit Windows (Celeste and other FNA games), so ReShade must be the 64-bit one.
    if (magic == 0x10b && nDirs > 14)
    {
        unsigned cliRva = rd32(dd + 14 * 8);
        size_t co = cliRva ? rva2off(cliRva) : (size_t)-1;
        if (co != (size_t)-1 && co + 20 <= f.size())
        {
            unsigned flags = rd32(co + 16);
            pi.dotnet = true;
            if ((flags & 1) && !(flags & 2) && !(flags & 0x20000)) pi.bits = 64;
        }
    }
    auto readName = [&](unsigned rva) -> std::string {
        size_t o = rva2off(rva);
        std::string s;
        while (o < f.size() && f[o] && s.size() < 260) s += f[o++];
        return LowerA(s);
    };
    // d3d9.dll: does it import anything besides D3DPERF_* markers?
    auto onlyPerf = [&](unsigned intRva) -> bool {
        size_t o = rva2off(intRva);
        unsigned step = pi.bits == 64 ? 8 : 4;
        bool any = false;
        for (int i = 0; o != (size_t)-1 && o + step <= f.size() && i < 4096; i++, o += step)
        {
            unsigned lo = rd32(o), hi = step == 8 ? rd32(o + 4) : 0;
            if (!lo && !hi) break;
            bool ordinal = step == 8 ? (hi & 0x80000000u) != 0 : (lo & 0x80000000u) != 0;
            if (ordinal) return false;
            std::string fn = readName(lo + 2);
            if (fn.rfind("d3dperf_", 0) != 0) return false;
            any = true;
        }
        return any;
    };
    auto add = [&](const std::string &dll, unsigned intRva) {
        if (dll == "d3d9.dll" && intRva && onlyPerf(intRva)) { pi.d3d9PerfOnly = true; return; }
        pi.imports.insert(dll);
    };
    // 1 = import table (20-byte descriptors, name table at +0, name at +12),
    // 13 = delay imports (32-byte descriptors, name at +4, name table at +16)
    if (nDirs > 1)
    {
        size_t o = rva2off(rd32(dd + 8));
        for (int i = 0; o != (size_t)-1 && o + 20 <= f.size() && i < 512; i++, o += 20)
        {
            unsigned name = rd32(o + 12);
            if (!name) break;
            unsigned intRva = rd32(o);
            if (!intRva) intRva = rd32(o + 16);
            add(readName(name), intRva);
        }
    }
    if (nDirs > 13)
    {
        size_t o = rva2off(rd32(dd + 13 * 8));
        for (int i = 0; o != (size_t)-1 && o + 32 <= f.size() && i < 512; i++, o += 32)
        {
            unsigned name = rd32(o + 4);
            if (!name) break;
            add(readName(name), rd32(o + 16));
        }
    }
    pi.ok = true;
    return pi;
}

static unsigned ApisFromImports(const std::set<std::string> &im)
{
    unsigned a = 0;
    if (im.count("d3d12.dll")) a |= ApiD3D12;
    if (im.count("d3d11.dll")) a |= ApiD3D11;
    if (im.count("d3d10.dll") || im.count("d3d10_1.dll")) a |= ApiD3D10;
    if (im.count("d3d9.dll")) a |= ApiD3D9;
    if (im.count("d3d8.dll")) a |= ApiD3D8;
    if (im.count("opengl32.dll")) a |= ApiGL;
    if (im.count("vulkan-1.dll")) a |= ApiVulkan;
    return a;
}

// Engines load their API at run time; look for the DLL names in the binary (ASCII and UTF-16).
static const unsigned kStrongApis = ApiD3D8 | ApiD3D9 | ApiD3D11 | ApiD3D12 | ApiGL | ApiVulkan;
static bool FindNoCase(std::string_view hay, const std::string &needle)
{
    auto eq = [](char a, char b) { return tolower((unsigned char)a) == tolower((unsigned char)b); };
    struct H { size_t operator()(char c) const { return (size_t)tolower((unsigned char)c); } };
    std::boyer_moore_horspool_searcher<std::string::const_iterator, H, decltype(eq)> srch(needle.begin(), needle.end(), H(), eq);
    return std::search(hay.begin(), hay.end(), srch) != hay.end();
}

static unsigned ApisFromStrings(std::string_view f)
{
    static const struct { const char *n; unsigned a; } k[] = {
        { "d3d12.dll", ApiD3D12 }, { "d3d11.dll", ApiD3D11 }, { "d3d9.dll", ApiD3D9 },
        { "opengl32.dll", ApiGL }, { "vulkan-1.dll", ApiVulkan }, { "d3d10.dll", ApiD3D10 },
        { "\0opengl32\0", ApiGL }, { "\"opengl32\"", ApiGL } };     // LoadLibrary("opengl32") (Quake II's ref_gl.dll)
    unsigned a = 0;
    for (auto &e : k)
    {
        std::string n = (e.n[0] == '\0') ? std::string(e.n, strlen(e.n + 1) + 2) : std::string(e.n), wn;
        for (char c : n) { wn += c; wn += '\0'; }
        if (FindNoCase(f, n) || FindNoCase(f, wn)) a |= e.a;
    }
    return a;
}

// Cache: scanning a 100 MB Unreal executable takes a moment; keep the result keyed by size and date.
struct ExeFacts { int bits = 0; unsigned apis = 0; };
static std::map<std::wstring, std::pair<std::wstring, ExeFacts>> g_cache;
static bool g_cacheLoaded = false;
static std::mutex g_cacheLock;
static std::wstring CachePath() { return Join(DataDir(), L"exe_cache.txt"); }

static void LoadCache()
{
    if (g_cacheLoaded) return;
    g_cacheLoaded = true;
    std::ifstream in{fs::path(CachePath())};
    std::string line8;
    while (std::getline(in, line8))
    {
        std::wstring line = W(line8);
        size_t a = line.find(L'\t'), b = line.find(L'\t', a + 1), c = line.find(L'\t', b + 1);
        if (a == std::wstring::npos || b == std::wstring::npos || c == std::wstring::npos) continue;
        ExeFacts f;
        f.bits = _wtoi(line.substr(b + 1, c - b - 1).c_str());
        f.apis = (unsigned)_wtoi(line.substr(c + 1).c_str());
        g_cache[line.substr(0, a)] = { line.substr(a + 1, b - a - 1), f };
    }
}

static void SaveCache()
{
    std::lock_guard<std::mutex> l(g_cacheLock);
    std::ofstream out{fs::path(CachePath()), std::ios::trunc | std::ios::binary};
    for (auto &e : g_cache)
        out << U8(e.first) << '\t' << U8(e.second.first) << '\t' << e.second.second.bits << '\t' << e.second.second.apis << '\n';
}

static ExeFacts AnalyzeExe(const std::wstring &exe)
{
    std::wstring key = Lower(exe);
    std::wstring stamp = L"11_" + std::to_wstring(FileSize(exe)) + L"_" + std::to_wstring(FileTime(exe));   // "2_": old-Unity rule added
    {
        std::lock_guard<std::mutex> l(g_cacheLock);
        LoadCache();
        auto it = g_cache.find(key);
        if (it != g_cache.end() && it->second.first == stamp) return it->second.second;
    }

    ExeFacts r;
    Mapped f(exe);
    PeInfo pi = ReadPe(f.view());
    r.bits = pi.bits;
    r.apis = ApisFromImports(pi.imports);
    const unsigned strong = ApiD3D8 | ApiD3D9 | ApiD3D11 | ApiD3D12 | ApiGL | ApiVulkan;
    std::wstring dir = DirOf(exe);
    std::wstring stem = NameOf(exe);
    if (stem.size() > 4) stem.resize(stem.size() - 4);
    // Unity: UnityPlayer.dll (2017.2 and later), or before that the engine inside the exe with a <exe>_Data\Managed folder
    if (Exists(Join(dir, L"UnityPlayer.dll")) || DirExists(Join(Join(dir, stem + L"_Data"), L"Managed")))
    {
        // Unity links opengl32 and loads Direct3D at run time; Direct3D 11 is its Windows default
        // (PCGamingWiki, when it knows the game, says otherwise).
        r.apis = ApiD3D11;
    }
    else if (pi.dotnet && Exists(Join(dir, L"FNA.dll")))
        r.apis = ApiD3D11;                 // FNA: FNA3D picks Direct3D 11, Vulkan or OpenGL at run time
    else if (pi.dotnet && FindNoCase(f.view(), "Microsoft.Xna.Framework"))
        r.apis = ApiD3D9;                  // XNA 4.0: Direct3D 9 through Microsoft's shared XNA runtime
    else if (!(r.apis & strong))
    {
        // Engines that keep the renderer in a DLL (Northlight: Control, Alan Wake 2)
        static const wchar_t *skip[] = { L"dxgi", L"d3d9", L"d3d10", L"d3d11", L"d3d12", L"opengl32", L"vulkan-1", L"dinput8",
            L"version", L"winmm", L"dbghelp", L"reshade", L"optiscaler", L"d3dcompiler", L"dxcompiler", L"dxil", L"nvngx",
            L"sl.", L"amd_", L"ffx", L"libxess", L"xess", L"nvapi", L"gfsdk", L"steam_api", L"eossdk", L"galaxy", L"discord",
            L"bink", L"fmod", L"wwise", L"physx", L"openal", L"dstorage", L"nvidia", L"igxess", L"renderdoc",
            L"sdl" };   // SDL names every renderer it could use (d3d11, d3d12, opengl32, vulkan-1): says nothing about the game's
        // DLLs next to the exe and in the usual sub-folders (FNA's x86/x64, lib, bin), and HashLink's .hdll
        // modules (Dead Cells). Imports first; if none of them names a graphics API, the renderer loads it at run
        // time, so look for the API's DLL name in their strings too.
        std::vector<std::wstring> mods;
        for (const wchar_t *sub : { L"", L"x86", L"x64", L"lib", L"lib64", L"bin", L"bin32", L"bin64" })
            for (const wchar_t *pat : { L"*.dll", L"*.hdll" })
            {
                std::wstring d = *sub ? Join(dir, sub) : dir;
                WIN32_FIND_DATAW fd;
                HANDLE h = FindFirstFileW(Join(d, pat).c_str(), &fd);
                if (h == INVALID_HANDLE_VALUE) continue;
                do
                {
                    std::wstring l = Lower(fd.cFileName);
                    bool bad = false;
                    for (auto k : skip) if (l.rfind(k, 0) == 0) bad = true;
                    if (!bad && mods.size() < 300) mods.push_back(Join(d, fd.cFileName));
                } while (FindNextFileW(h, &fd));
                FindClose(h);
            }
        for (auto &m : mods)
        {
            Mapped mm(m);
            r.apis |= ApisFromImports(ReadPe(mm.view()).imports);
        }
        if (!(r.apis & strong))
            for (auto &m : mods)
            {
                if (FileSize(m) > (64ull << 20)) continue;
                Mapped mm(m);
                r.apis |= ApisFromStrings(mm.view());
            }
        if (!(r.apis & strong))
        {
            unsigned str = ApisFromStrings(f.view());
            if (pi.d3d9PerfOnly) str &= ~ApiD3D9;   // the import table's own "d3d9.dll"
            r.apis |= str;
        }
    }
    // Only OpenGL found (in the exe's imports or in a DLL next to it), but the exe loads Direct3D 11/12 at run
    // time (The Witcher 3): the Direct3D DLL names in the exe count, and OpenGL is dropped below. Only 11/12:
    // old OpenGL games may name d3d9.
    if ((r.apis & strong) == ApiGL)
    {
        r.apis |= ApisFromStrings(f.view()) & (ApiD3D11 | ApiD3D12);
        // ...or only the entry points it looks up (GetProcAddress names are always ASCII), or the build sits in
        // a "dx12" / "dx11" folder (The Witcher 3: bin\x64_dx12)
        if (FindNoCase(f.view(), "D3D12CreateDevice")) r.apis |= ApiD3D12;
        if (FindNoCase(f.view(), "D3D11CreateDevice")) r.apis |= ApiD3D11;
        const std::wstring ld = Lower(dir);
        if (ld.find(L"dx12") != std::wstring::npos) r.apis |= ApiD3D12;
        else if (ld.find(L"dx11") != std::wstring::npos) r.apis |= ApiD3D11;
    }
    // ScummVM: its SDL names every renderer; the picture goes through OpenGL (The Curse of Monkey Island Remastered)
    if (Lower(stem) == L"scummvm") r.apis = ApiGL;
    std::lock_guard<std::mutex> l(g_cacheLock);
    // Engines link renderers the game doesn't ship on Windows (Unreal links opengl32 next to Direct3D): when the
    // executable also uses Direct3D, OpenGL isn't the game's renderer. It stays when it is the only one (Doom 3 BFG).
    if ((r.apis & ApiGL) && (r.apis & (ApiD3D8 | ApiD3D9 | ApiD3D11 | ApiD3D12))) r.apis &= ~ApiGL;
    g_cache[key] = { stamp, r };
    return r;
}

// ------------------------------------------------------------------ exe choice

static bool SkipExe(const std::wstring &nameLower)
{
    static const wchar_t *bad[] = {
        L"unins", L"crash", L"report", L"setup", L"redist", L"vcredist", L"dxsetup", L"directx", L"dotnet",
        L"easyanticheat", L"eac_", L"battleye", L"beservice", L"unitycrashhandler", L"cefprocess", L"cefsharp",
        L"notification", L"overlay", L"updater", L"update.exe", L"installer", L"install.exe", L"uploader",
        L"helper", L"touchup", L"activation", L"physx", L"oalinst", L"vc_redist", L"ue4prereq", L"ueprereq",
        L"dowser", L"quicksfv", L"7z", L"python", L"java", L"node.exe", L"steamerrorreporter", L"ffmpeg",
        L"epiconlineservices", L"eossdk", L"galaxy", L"benchmark", L"server", L"editor", L"modmanager" };
    // Game names that contain one of those words inside another word: Observer ("server"), Crash Bandicoot
    // ("crash"). They're taken out of the name before the check.
    static const wchar_t *whole[] = { L"observer", L"preserver", L"crashbandicoot", L"crashteam", L"crash_bandicoot" };
    std::wstring n = nameLower;
    for (auto w : whole)
        for (size_t p; (p = n.find(w)) != std::wstring::npos;) n.erase(p, wcslen(w));
    for (auto b : bad)
        if (n.find(b) != std::wstring::npos) return true;
    return false;
}

static const wchar_t *kReShadeNames[] = {
    L"dxgi.dll", L"d3d9.dll", L"d3d10.dll", L"d3d11.dll", L"d3d12.dll", L"opengl32.dll", L"dinput8.dll",
    L"ReShade64.dll", L"ReShade32.dll", L"ReShade.dll", L"version.dll", L"winmm.dll", L"dbghelp.dll" };

static void CollectExes(const std::wstring &dir, int depth, std::vector<std::wstring> &out)
{
    if (depth > 5 || out.size() > 200) return;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Join(dir, L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    std::vector<std::wstring> sub;
    do
    {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;
        std::wstring l = Lower(n);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            static const wchar_t *skipDirs[] = { L"_commonredist", L"redist", L"redistributables", L"directx", L"support",
                L"__installer", L"installers", L"_redist", L"easyanticheat", L"battleye", L"dotnet", L"vcredist",
                L"shadercache", L"saves", L"logs", L"screenshots", L"movies", L"content", L"paks", L"data", L"engine" };
            bool skip = false;
            for (auto s : skipDirs) if (l == s) skip = true;
            // Unreal: Engine\Binaries holds tools only; the game's own Binaries are under <Game>\Binaries
            if (!skip) sub.push_back(Join(dir, n));
        }
        else if (l.size() > 4 && l.compare(l.size() - 4, 4, L".exe") == 0 && !SkipExe(l))
            out.push_back(Join(dir, n));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    for (auto &s : sub) CollectExes(s, depth + 1, out);
}

static bool HasReShadeNextTo(const std::wstring &exe)
{
    std::wstring d = DirOf(exe);
    if (Exists(Join(d, L"ReShade.ini")) || Exists(Join(d, L"ReShade64.dll")) || Exists(Join(d, L"ReShade32.dll"))) return true;
    for (auto n : kReShadeNames)
        if (Exists(Join(d, n)) && InfoHas(ReadDllInfo(Join(d, n)), "ReShade")) return true;
    return false;
}

// Words of a game name for matching executables: lower case, ™ and punctuation dropped,
// Roman numerals as digits ("Hades II" -> hades, 2), filler words left out.
static std::vector<std::string> NameTokens(const std::string &name)
{
    static const char *filler[] = { "the", "of", "a", "an", "and", "edition", "remastered", "remaster", "definitive",
                                    "goty", "enhanced", "complete", "game", "year", "ultimate", "deluxe", "directors", "cut" };
    static const struct { const char *r, *d; } roman[] = { { "ii", "2" }, { "iii", "3" }, { "iv", "4" }, { "vi", "6" },
                                                           { "vii", "7" }, { "viii", "8" }, { "ix", "9" } };
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&] {
        if (cur.empty()) return;
        for (auto &rn : roman) if (cur == rn.r) cur = rn.d;
        bool skip = false;
        for (auto f : filler) if (cur == f) skip = true;
        if (!skip) out.push_back(cur);
        cur.clear();
    };
    for (unsigned char c : name)
    {
        if (c < 128 && isalnum(c)) cur += (char)tolower(c);
        else flush();
    }
    flush();
    return out;
}

static int NameScore(const std::wstring &exe, const std::string &gameName, const std::wstring &root)
{
    std::string stem;
    for (wchar_t c : Lower(NameOf(exe)))
    {
        if (c == L'.') break;
        if (c < 128 && iswalnum(c)) stem += (char)c;
    }
    if (stem.empty()) return 0;
    int best = 0;
    for (const std::string &nm : { gameName, U8(NameOf(root)) })
    {
        auto tok = NameTokens(nm);
        std::string all;
        for (auto &t : tok) all += t;
        int sc = 0;
        if (all.size() >= 4 && (stem.find(all) != std::string::npos || (stem.size() >= 4 && all.find(stem) != std::string::npos)))
            sc = 250;
        else
        {
            for (auto &t : tok)
                if ((t.size() >= 4 || (t.size() >= 1 && isdigit((unsigned char)t[0]))) && stem.find(t) != std::string::npos)
                    sc += t.size() >= 4 ? 70 : 20;
            // initials: "Red Dead Redemption 2" -> rdr2
            std::string ini;
            for (auto &t : tok) ini += isdigit((unsigned char)t[0]) ? t : t.substr(0, 1);
            if (ini.size() >= 3 && stem.rfind(ini, 0) == 0) sc = std::max(sc, 200);
            sc = std::min(sc, 220);
        }
        best = std::max(best, sc);
    }
    return best;
}

static std::vector<std::wstring> RankExes(std::vector<std::wstring> exes, const std::string &gameName, const std::wstring &root)
{
    bool hasShipping = false;
    for (auto &e : exes) if (Lower(NameOf(e)).find(L"shipping") != std::wstring::npos) hasShipping = true;
    std::string gl = LowerA(gameName);
    std::vector<std::pair<double, std::wstring>> scored;
    for (auto &e : exes)
    {
        std::wstring n = Lower(NameOf(e));
        double mb = (double)FileSize(e) / (1 << 20);
        double s = std::min(mb, 300.0) / 3.0;                 // bigger is usually the game, but only a hint
        s += NameScore(e, gameName, root);                     // the game's name in the exe name counts most
        if (n.find(L"shipping") != std::wstring::npos) s += 200;
        if (n.find(L"launcher") != std::wstring::npos || n.find(L"bootstrap") != std::wstring::npos) s -= 150;
        if ((n.find(L"trial") != std::wstring::npos && gl.find("trial") == std::string::npos) ||
            (n.find(L"demo") != std::wstring::npos && gl.find("demo") == std::string::npos)) s -= 150;
        if (n.find(L"win32") != std::wstring::npos || n.find(L"x86") != std::wstring::npos) s -= 5;
        if (hasShipping && n.find(L"shipping") == std::wstring::npos) s -= 150;   // Unreal's small bootstrap exe
        if (Exists(Join(DirOf(e), L"BFIPresenter.addon64")) || Exists(Join(DirOf(e), L"BFIPresenter.addon32"))) s += 600;
        if (HasReShadeNextTo(e)) s += 400;
        scored.push_back({ s, e });
    }
    std::stable_sort(scored.begin(), scored.end(), [](auto &a, auto &b) { return a.first > b.first; });
    std::vector<std::wstring> out;
    for (auto &p : scored) out.push_back(p.second);
    return out;
}

// The chosen .exe may only start the real game: it shows no graphics API of its own and names another .exe of the game's
// folder ("bin/scummvm.exe"). Then that one goes first. Not where ReShade or the add-on already sits next to the chosen
// one: that is how somebody set the game up. true: moved.
static bool SkipLauncher(std::vector<std::wstring> &exes)
{
    if (exes.size() < 2) return false;
    const std::wstring first = exes[0], dir = DirOf(first);
    if (HasReShadeNextTo(first) || Exists(Join(dir, L"BFIPresenter.addon64")) || Exists(Join(dir, L"BFIPresenter.addon32"))) return false;
    if (FileSize(first) > (200ll << 20)) return false;
    const ExeFacts whole = AnalyzeExe(first);
    if (!whole.bits) return false;
    Mapped f(first);
    if ((ApisFromImports(ReadPe(f.view()).imports) | ApisFromStrings(f.view())) & kStrongApis) return false;
    auto names = [&](const std::string &n) {
        std::string wn;
        for (char c : n) { wn += c; wn += '\0'; }
        return FindNoCase(f.view(), n) || FindNoCase(f.view(), wn);
    };
    const std::wstring base = Lower(dir) + L"\\";
    int looked = 0;
    for (size_t i = 1; i < exes.size() && looked < 24; i++)
    {
        const std::wstring l = Lower(exes[i]), n = NameOf(l);
        bool tool = false;
        for (auto w : { L"launch", L"config", L"setting", L"tool", L"bench", L"bootstrap" }) if (n.find(w) != std::wstring::npos) tool = true;
        if (tool || l.rfind(base, 0) != 0) continue;
        looked++;
        std::string rel = U8(l.substr(base.size()));
        const bool below = rel.find('\\') != std::string::npos;
        if (!below && (whole.apis & kStrongApis)) continue;   // (its renderer is in a DLL next to it)
        bool named = names(rel);
        if (!named && below)
        {
            std::string a, b;                                // "bin/x.exe", and "bin\\x.exe" as some files keep it
            for (char c : rel) { a += c == '\\' ? '/' : c; b += c; if (c == '\\') b += c; }
            named = names(a) || names(b);
        }
        if (!named || !(AnalyzeExe(exes[i]).apis & kStrongApis)) continue;
        const std::wstring e = exes[i];
        exes.erase(exes.begin() + i);
        exes.insert(exes.begin(), e);
        return true;
    }
    return false;
}

// ------------------------------------------------------------------ tested games list

struct TestedEntry { const char *name, *status, *note; };
static const TestedEntry kTested[] = {
#include "tested_games.inc"
};

static std::string NormName(const std::string &s)
{
    // Accented Latin letters (UTF-8, U+00C0-U+00FF) count as their base letter: the store's "ABZÛ" is the list's "ABZU".
    static const char kFold[] = "aaaaaaaceeeeiiiidnooooo-ouuuuytsaaaaaaaceeeeiiiidnooooo-ouuuuyty";
    std::string out;
    bool paren = false;
    for (size_t i = 0; i < s.size(); i++)
    {
        const unsigned char c = (unsigned char)s[i];
        if (c == '(') { paren = true; continue; }
        if (c == ')') { paren = false; continue; }
        if (paren) continue;
        if (c == 0xC3 && i + 1 < s.size() && ((unsigned char)s[i + 1] & 0xC0) == 0x80)
        {
            const char f = kFold[(unsigned char)s[++i] - 0x80];
            if (f != '-') out += f;
            continue;
        }
        if (c < 0x80 && isalnum(c)) out += (char)tolower(c);
    }
    return out;
}

// A store's name without its edition: "Control Ultimate Edition" -> "Control", "The Witcher 3: Wild Hunt Game of the
// Year Edition" -> "The Witcher 3: Wild Hunt", "FlatOut: Ultimate Carnage Collector's Edition" -> "FlatOut: Ultimate
// Carnage", "Jotun: Valhalla Edition" -> "Jotun". Unchanged if it doesn't end in "Edition" / "GOTY".
static std::string StripEdition(const std::string &name)
{
    std::string s = name;
    auto lowEnds = [&](const char *w) {
        const size_t n = strlen(w);
        if (s.size() < n) return false;
        for (size_t i = 0; i < n; i++)
            if (tolower((unsigned char)s[s.size() - n + i]) != w[i]) return false;
        return true;
    };
    auto trim = [&] { while (!s.empty() && strchr(" :-\t", s.back())) s.pop_back(); };
    trim();
    if (lowEnds(" goty")) { s.resize(s.size() - 5); trim(); return s; }
    if (!lowEnds(" edition")) return s;
    s.resize(s.size() - 8);
    trim();
    if (lowEnds("game of the year")) s.resize(s.size() - 16);
    else
    {
        const size_t sp = s.find_last_of(" :");
        s.resize(sp == std::string::npos ? 0 : sp);
    }
    trim();
    return s;
}

// What a longer name adds that makes it another game: a sequel's numeral ("Little Nightmares III" is not "Little
// Nightmares") or a remaster / remake ("Alan Wake Remastered" is DX12, "Alan Wake" DX9).
static bool OtherGame(const std::string &extra)
{
    if (!extra.empty() && extra.size() <= 4 && extra.find_first_not_of("ivx") == std::string::npos) return true;
    for (const char *w : { "remaster", "remake", "reforged", "redux", "anniversary" })
        if (extra.rfind(w, 0) == 0) return true;
    return false;
}

static std::string TestedFor(const std::string &game)
{
    std::string g = NormName(game);
    if (g.empty()) return {};
    auto entry = [](const TestedEntry &t) {
        std::string s = std::string(t.status);
        if (t.note && *t.note) s += " -- " + std::string(t.note);
        return s;
    };
    // An exact name first: "Hades" must not get "Hades II"'s entry (it comes first in the list).
    for (auto &t : kTested)
        if (NormName(t.name) == g) return entry(t);
    // The store's name with an edition the list doesn't name ("Control Ultimate Edition", "Little Nightmares Enhanced
    // Edition", "The Witcher 3: Wild Hunt Game of the Year Edition"; the list's own "(Enhanced Edition)" is left out by
    // NormName), or without its subtitle ("Grip: Combat Racing", "Trine 5: A Clockwork Conspiracy"): exact matches only.
    {
        std::string e = NormName(StripEdition(game));
        const size_t colon = game.find(':');
        // Before the colon, with and without its edition: GOG's "Monkey Island 2 Special Edition: LeChuck's Revenge" is
        // the list's (Steam's) "Monkey Island 2: Special Edition".
        std::string sub = colon != std::string::npos ? NormName(StripEdition(game.substr(0, colon))) : std::string();
        std::string pre = colon != std::string::npos ? NormName(game.substr(0, colon)) : std::string();
        for (auto &t : kTested)
        {
            const std::string n = NormName(t.name);
            if ((!e.empty() && e != g && n == e) || (sub.size() >= 4 && n == sub) || (pre.size() >= 8 && n == pre)) return entry(t);
        }
        // The list's subtitle alone: "The Dark Pictures Anthology: Directive 8020" for "Directive 8020".
        for (auto &t : kTested)
        {
            const char *c = strrchr(t.name, ':');
            if (c && g.size() >= 8 && (NormName(c + 1) == g || NormName(c + 1) == e)) return entry(t);
        }
    }
    for (auto &t : kTested)
    {
        std::string n = NormName(t.name);
        if (n == g || (n.size() >= 6 && g.size() >= 6 && (g.rfind(n, 0) == 0 || n.rfind(g, 0) == 0) &&
                       std::max(n.size(), g.size()) - std::min(n.size(), g.size()) <= 12 &&
                       // "Wreckfest" must not match "Wreckfest 2"
                       !isdigit((unsigned char)(g.size() > n.size() ? g[n.size()] : n[g.size()])) &&
                       !OtherGame(g.size() > n.size() ? g.substr(n.size()) : n.substr(g.size()))))
            return entry(t);
    }
    return {};
}

// The tested entry an executable's name points to: the list's name exactly, or followed by a build tag that isn't a
// number ("pcsx2-qt", "rpcs3"); "Hades2.exe" doesn't take "Hades". Names under 4 letters are left out.
static std::string TestedForExe(const std::string &exeName)
{
    std::string stem = exeName;
    const size_t dot = stem.rfind('.');
    if (dot != std::string::npos) stem.resize(dot);
    const std::string g = NormName(stem);
    if (g.size() < 4) return {};
    for (auto &t : kTested)
    {
        const std::string n = NormName(t.name);
        if (n.size() < 4 || g.rfind(n, 0) != 0) continue;
        const std::string extra = g.substr(n.size());
        if (extra.size() > 10 || (!extra.empty() && isdigit((unsigned char)extra[0])) || OtherGame(extra)) continue;
        std::string s = std::string(t.status);
        if (t.note && *t.note) s += " -- " + std::string(t.note);
        return s;
    }
    return {};
}

// ------------------------------------------------------------------ PCGamingWiki

static bool HttpGet(const std::wstring &url, std::string &body, std::string &err,
                    const std::function<void(size_t, size_t)> &prog = nullptr, const std::wstring &extraHeaders = L"",
                    std::wstring *redirectTo = nullptr);
static std::string JsonString(const std::string &json, const std::string &key);

struct PcgwEntry { long long when = 0; bool found = false; unsigned apis = 0; std::string text; int hdr = -1; };   // hdr -1: cached before the HDR row was read
static std::map<std::string, PcgwEntry> g_pcgw;
static bool g_pcgwLoaded = false;
static std::mutex g_pcgwLock;
static std::wstring PcgwPath() { return Join(DataDir(), L"pcgw_cache3.txt"); }   // 3: best page per AppID, error answers not cached

static std::string PcgwKey(const Game &g)
{
    if (!g.appid.empty()) return "steam:" + g.appid;
    return "name:" + LowerA(g.name);
}

static void PcgwLoad()
{
    if (g_pcgwLoaded) return;
    g_pcgwLoaded = true;
    std::ifstream in{fs::path(PcgwPath())};
    std::string line;
    while (std::getline(in, line))
    {
        std::vector<std::string> c;
        size_t a = 0, b;
        while ((b = line.find('\t', a)) != std::string::npos) { c.push_back(line.substr(a, b - a)); a = b + 1; }
        c.push_back(line.substr(a));
        if (c.size() < 5) continue;
        PcgwEntry e;
        e.when = atoll(c[1].c_str());
        e.found = c[2] == "1";
        e.apis = (unsigned)atoi(c[3].c_str());
        e.text = c[4];
        if (c.size() >= 6) e.hdr = atoi(c[5].c_str());
        // entries from before Direct3D 8 was recognised keep "Direct3D 9, 8" in their text: set the flag from it
        if (e.found && e.text.rfind("Direct3D ", 0) == 0)
        {
            std::string d = e.text.substr(9, e.text.find_first_of(";(") - 9);
            std::string cur;
            for (char ch : d + ",") { if (isdigit((unsigned char)ch)) cur += ch; else { if (cur == "8") e.apis |= ApiD3D8; cur.clear(); } }
        }
        g_pcgw[c[0]] = e;
    }
}

static void PcgwSave()
{
    std::ofstream out{fs::path(PcgwPath()), std::ios::trunc | std::ios::binary};
    for (auto &e : g_pcgw)
        out << e.first << '\t' << e.second.when << '\t' << (e.second.found ? 1 : 0) << '\t' << e.second.apis << '\t' << e.second.text << '\t' << e.second.hdr << '\n';
}

static void PcgwApply(Game &g)
{
    std::lock_guard<std::mutex> l(g_pcgwLock);
    PcgwLoad();
    g.pcgwKnown = false; g.pcgwApis = 0; g.pcgwText.clear(); g.pcgwHdr = HdrUnknown;
    auto it = g_pcgw.find(PcgwKey(g));
    if (it == g_pcgw.end() || !it->second.found) return;
    g.pcgwKnown = true;
    g.pcgwApis = it->second.apis;
    g.pcgwText = it->second.text;
    g.pcgwHdr = it->second.hdr < 0 ? HdrUnknown : it->second.hdr;
}

const char *HdrText(int hdr)
{
    switch (hdr)
    {
    case HdrNative: return "native";
    case HdrNone: return "no";
    case HdrLimited: return "limited";
    case HdrMod: return "mod";
    case HdrNa: return "n/a";
    default: return "?";
    }
}

// The {{Video}} box's "hdr" field: true / always on, false, limited, hackable (a mod or fix adds it), n/a, unknown.
static int PcgwParseHdr(const std::string &v)
{
    std::string l = LowerA(v);
    if (l == "true" || l == "always on") return HdrNative;
    if (l == "false") return HdrNone;
    if (l == "limited") return HdrLimited;
    if (l == "hackable") return HdrMod;
    if (l == "n/a" || l == "na") return HdrNa;
    return HdrUnknown;
}

static std::string UrlEncode(const std::string &s)
{
    std::string o;
    char b[4];
    for (unsigned char c : s)
    {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += (char)c;
        else { snprintf(b, 4, "%%%02X", c); o += b; }
    }
    return o;
}

// "12, 11" -> D3D12 | D3D11; any Vulkan or OpenGL version -> that API
static void PcgwParseRow(const std::string &d3d, const std::string &vk, const std::string &gl, unsigned &apis, std::string &text)
{
    apis = 0;
    std::vector<int> v;
    int cur = -1;
    for (char c : d3d + ",")
    {
        if (isdigit((unsigned char)c)) cur = (cur < 0 ? 0 : cur * 10) + (c - '0');
        else if (cur >= 0) { v.push_back(cur); cur = -1; if (c == '.') { /* 11.1 etc: skip the minor part */ } }
    }
    std::string t;
    for (int x : v)
    {
        if (x == 12) apis |= ApiD3D12;
        else if (x == 11) apis |= ApiD3D11;
        else if (x == 10) apis |= ApiD3D10;
        else if (x == 9) apis |= ApiD3D9;
        else if (x == 8) apis |= ApiD3D8;
        else if (x == 1 || x == 0) continue;
        if (x >= 2) t += (t.empty() ? "Direct3D " : ", ") + std::to_string(x);
    }
    // "false", "unknown", "n/a" ... in a version field: not supported (or not known to be)
    auto yes = [](const std::string &v) { std::string l = LowerA(v); return !l.empty() && l != "false" && l != "no" && l != "unknown" && l != "n/a" && l != "na" && l != "none"; };
    if (yes(vk)) { apis |= ApiVulkan; t += (t.empty() ? "" : "; ") + std::string("Vulkan"); }
    if (yes(gl)) { apis |= ApiGL; t += (t.empty() ? "" : "; ") + std::string("OpenGL ") + gl; }
    text = t;
}

// Store titles carry edition names the wiki's page names don't: "The Witcher 3: Wild Hunt - Game of the Year
// Edition" is the page "The Witcher 3: Wild Hunt". Tried: the name itself, then without such a suffix.
static std::vector<std::string> PcgwNames(const std::string &name)
{
    std::vector<std::string> out{ name };
    std::string l = LowerA(name);
    static const char *ed[] = { "edition", "goty", "game of the year", "remaster", "director's cut", "complete", "deluxe", "enhanced" };
    size_t dash = name.rfind(" - ");
    if (dash != std::string::npos && dash > 0)
    {
        std::string tail = l.substr(dash);
        for (auto e : ed) if (tail.find(e) != std::string::npos) { out.push_back(name.substr(0, dash)); break; }
    }
    for (auto suf : { " goty", " game of the year edition", " complete edition", " definitive edition", " deluxe edition" })
    {
        const size_t n = strlen(suf);
        if (l.size() > n && l.compare(l.size() - n, n, suf) == 0) out.push_back(name.substr(0, name.size() - n));
    }
    return out;
}

// A small JSON reader for the wiki's answers (objects, arrays, strings, numbers, true/false/null).
struct Jv
{
    enum T { Null, Bool, Num, Str, Arr, Obj } t = Null;
    bool b = false;
    std::string s;                                    // string, or a number's text
    std::vector<Jv> a;
    std::vector<std::pair<std::string, Jv>> o;
    const Jv *get(const char *k) const { for (auto &p : o) if (p.first == k) return &p.second; return nullptr; }
    std::string str(const char *k) const { const Jv *v = get(k); return v && (v->t == Str || v->t == Num) ? v->s : std::string(); }
};

static void JsonWs(const std::string &j, size_t &i) { while (i < j.size() && isspace((unsigned char)j[i])) i++; }

static void JsonUtf8(std::string &out, unsigned cp)
{
    if (cp < 0x80) out += (char)cp;
    else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
    else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
}

static bool JsonParse(const std::string &j, size_t &i, Jv &v, int depth = 0)
{
    if (depth > 64) return false;
    JsonWs(j, i);
    if (i >= j.size()) return false;
    const char c = j[i];
    if (c == '{' || c == '[')
    {
        const bool obj = c == '{';
        v.t = obj ? Jv::Obj : Jv::Arr;
        i++; JsonWs(j, i);
        if (i < j.size() && j[i] == (obj ? '}' : ']')) { i++; return true; }
        for (;;)
        {
            std::string key;
            if (obj)
            {
                Jv k;
                if (!JsonParse(j, i, k, depth + 1) || k.t != Jv::Str) return false;
                key = k.s;
                JsonWs(j, i);
                if (i >= j.size() || j[i] != ':') return false;
                i++;
            }
            Jv e;
            if (!JsonParse(j, i, e, depth + 1)) return false;
            if (obj) v.o.emplace_back(std::move(key), std::move(e)); else v.a.push_back(std::move(e));
            JsonWs(j, i);
            if (i < j.size() && j[i] == ',') { i++; continue; }
            if (i < j.size() && j[i] == (obj ? '}' : ']')) { i++; return true; }
            return false;
        }
    }
    if (c == '"')
    {
        v.t = Jv::Str;
        for (i++; i < j.size(); i++)
        {
            char d = j[i];
            if (d == '"') { i++; return true; }
            if (d != '\\') { v.s += d; continue; }
            if (++i >= j.size()) return false;
            d = j[i];
            if (d == 'u' && i + 4 < j.size())
            {
                unsigned cp = (unsigned)strtoul(j.substr(i + 1, 4).c_str(), nullptr, 16);
                i += 4;
                if (cp >= 0xD800 && cp < 0xDC00 && i + 6 < j.size() && j[i + 1] == '\\' && j[i + 2] == 'u')
                {
                    unsigned lo = (unsigned)strtoul(j.substr(i + 3, 4).c_str(), nullptr, 16);
                    if (lo >= 0xDC00 && lo < 0xE000) { cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00); i += 6; }
                }
                JsonUtf8(v.s, cp);
            }
            else v.s += d == 'n' ? '\n' : d == 't' ? '\t' : d == 'r' ? '\r' : d == 'b' ? '\b' : d == 'f' ? '\f' : d;
        }
        return false;
    }
    if (j.compare(i, 4, "true") == 0) { v.t = Jv::Bool; v.b = true; i += 4; return true; }
    if (j.compare(i, 5, "false") == 0) { v.t = Jv::Bool; i += 5; return true; }
    if (j.compare(i, 4, "null") == 0) { i += 4; return true; }
    size_t k = i;
    while (k < j.size() && (isdigit((unsigned char)j[k]) || strchr("+-.eE", j[k]))) k++;
    if (k == i) return false;
    v.t = Jv::Num; v.s = j.substr(i, k - i); i = k;
    return true;
}

// One field of a template in a page's wikitext: "|direct3d versions = 12, 11<ref>...</ref>" -> "12, 11".
static std::string WikiField(const std::string &wt, size_t from, size_t to, const std::string &name)
{
    for (size_t p = from; (p = wt.find('|', p)) != std::string::npos && p < to; p++)
    {
        size_t q = p + 1;
        while (q < to && (wt[q] == ' ' || wt[q] == '\t')) q++;
        if (LowerA(wt.substr(q, name.size())) != name) continue;
        q += name.size();
        while (q < to && (wt[q] == ' ' || wt[q] == '\t')) q++;
        if (q >= to || wt[q] != '=') continue;
        size_t e = wt.find('\n', q);
        std::string v = wt.substr(q + 1, (e == std::string::npos || e > to ? to : e) - q - 1);
        for (const char *cut : { "<ref", "<!--", "{{" }) { size_t c = v.find(cut); if (c != std::string::npos) v.resize(c); }
        while (!v.empty() && isspace((unsigned char)v.back())) v.pop_back();
        while (!v.empty() && isspace((unsigned char)v.front())) v.erase(0, 1);
        return v;
    }
    return {};
}

// What a page says: its graphics APIs (the {{API}} box) and its Steam app ids (the {{Infobox game}}).
struct WikiPage { bool hasApi = false; unsigned apis = 0; std::string text; std::set<std::string> appids; int hdr = HdrUnknown; };

static WikiPage ParseWikiPage(const std::string &wt)
{
    WikiPage w;
    size_t ib = wt.find("{{Infobox game");
    if (ib != std::string::npos)
    {
        size_t ie = wt.find("\n}}", ib);
        if (ie == std::string::npos) ie = wt.size();
        for (const char *f : { "steam appid", "steam appid side" })
        {
            std::string v = WikiField(wt, ib, ie, f) + ",";
            std::string cur;
            for (char c : v) { if (isdigit((unsigned char)c)) cur += c; else { if (!cur.empty()) w.appids.insert(cur); cur.clear(); } }
        }
    }
    size_t ab = std::string::npos;
    for (size_t p = 0; (p = wt.find("{{API", p)) != std::string::npos; p += 5)
        if (p + 5 < wt.size() && (wt[p + 5] == '\n' || wt[p + 5] == '|' || wt[p + 5] == ' ')) { ab = p; break; }
    if (ab != std::string::npos)
    {
        size_t ae = wt.find("\n}}", ab);
        if (ae == std::string::npos) ae = wt.size();
        w.hasApi = true;
        PcgwParseRow(WikiField(wt, ab, ae, "direct3d versions"), WikiField(wt, ab, ae, "vulkan versions"),
                     WikiField(wt, ab, ae, "opengl versions"), w.apis, w.text);
    }
    for (size_t p = 0; (p = wt.find("{{Video", p)) != std::string::npos; p += 7)
        if (p + 7 < wt.size() && (wt[p + 7] == '\n' || wt[p + 7] == '|' || wt[p + 7] == ' '))
        {
            size_t ve = wt.find("\n}}", p);
            if (ve == std::string::npos) ve = wt.size();
            w.hdr = PcgwParseHdr(WikiField(wt, p, ve, "hdr"));
            break;
        }
    return w;
}

static std::string WikiTitle(std::string t)
{
    for (auto &c : t) if (c == '_') c = ' ';
    while (!t.empty() && t.back() == ' ') t.pop_back();
    return t;
}

// Store names carry marks the wiki's page titles don't ("DOOM®", "Hades™").
static std::string PcgwCleanName(const std::string &n)
{
    std::string o;
    for (size_t i = 0; i < n.size(); i++)
    {
        if (n.compare(i, 2, "\xC2\xAE") == 0 || n.compare(i, 2, "\xC2\xA9") == 0) { i++; continue; }    // (R) (C)
        if (n.compare(i, 3, "\xE2\x84\xA2") == 0) { i += 2; continue; }                                 // TM
        o += n[i];
    }
    while (!o.empty() && o.back() == ' ') o.pop_back();
    return o;
}

// PCGamingWiki no longer answers anonymous Cargo (database) queries ("You don't have permission to run arbitrary
// Cargo queries"), so the Manager reads the pages themselves through the standard MediaWiki API, which still
// works: up to 20 pages per request by title (redirects followed), each page's {{API}} box parsed for the Direct3D,
// Vulkan and OpenGL versions. A Steam game must land on a page that lists its app id; when its name doesn't, the
// wiki's own Steam redirect (api/appid.php) gives the page, one request per game.
struct WikiBatch { std::map<std::string, std::string> resolved; std::map<std::string, WikiPage> pages; std::set<std::string> missing; };

static bool WikiFetch(const std::vector<std::string> &titles, WikiBatch &out, std::string &err)
{
    std::string t;
    for (auto &x : titles) { if (!t.empty()) t += "|"; t += x; }
    const std::string url = "https://www.pcgamingwiki.com/w/api.php?action=query&format=json&formatversion=2&redirects=1"
                            "&prop=revisions&rvprop=content&rvslots=main&titles=" + UrlEncode(t);
    std::string body, e;
    bool ok = false;
    for (int attempt = 0; attempt < 2 && !ok; attempt++)
    {
        if (attempt) Sleep(3000);
        body.clear(); e.clear();
        ok = HttpGet(W(url), body, e);
        if (ok && body.find("\"query\"") == std::string::npos)
        {
            ok = false;
            size_t p = body.find("\"info\"");
            e = p != std::string::npos ? JsonString(body.substr(p), "info") : "unexpected answer";
        }
    }
    if (!ok) { err = e; return false; }
    Jv root; size_t i = 0;
    if (!JsonParse(body, i, root) || !root.get("query")) { err = "unreadable answer"; return false; }
    const Jv &q = *root.get("query");
    std::map<std::string, std::string> hop;                    // requested title -> normalized -> redirect target
    for (const char *k : { "normalized", "redirects" })
        if (const Jv *l = q.get(k)) for (auto &n : l->a) hop[n.str("from")] = n.str("to");
    for (auto &x : titles)
    {
        std::string cur = x;
        for (int n = 0; n < 4 && hop.count(cur); n++) cur = hop[cur];
        out.resolved[x] = cur;
    }
    if (const Jv *pages = q.get("pages"))
        for (auto &p : pages->a)
        {
            const std::string title = p.str("title");
            if (p.get("missing") || p.get("invalid")) { out.missing.insert(title); continue; }
            const Jv *revs = p.get("revisions");
            if (!revs || revs->a.empty()) continue;            // over the answer's size limit: looked up again next scan
            const Jv *slots = revs->a[0].get("slots");
            const Jv *main = slots ? slots->get("main") : nullptr;
            if (!main) continue;
            out.pages[title] = ParseWikiPage(main->str("content"));
        }
    return true;
}

// The wiki's Steam redirect: api/appid.php?appid=N answers with a redirect to the game's page.
static bool WikiAppidTitle(const std::string &appid, std::string &title, std::string &err)
{
    std::string body, e;
    std::wstring loc;
    if (!HttpGet(L"https://www.pcgamingwiki.com/api/appid.php?appid=" + W(appid), body, e, nullptr, L"", &loc)) { err = e; return false; }
    std::string l = U8(loc);
    if (l.empty())
    {   // answered with a page instead of a redirect: its canonical link names it
        size_t p = body.find("rel=\"canonical\" href=\"");
        if (p != std::string::npos) { p += 23; l = body.substr(p, body.find('"', p) - p); }
    }
    size_t w = l.find("/wiki/");
    title.clear();
    if (w == std::string::npos) return true;                     // no page for this app id
    std::string enc = l.substr(w + 6), dec;
    if (size_t qm = enc.find_first_of("?#"); qm != std::string::npos) enc.resize(qm);
    for (size_t k = 0; k < enc.size(); k++)
    {
        if (enc[k] == '%' && k + 2 < enc.size()) { dec += (char)strtol(enc.substr(k + 1, 2).c_str(), nullptr, 16); k += 2; }
        else dec += enc[k];
    }
    title = WikiTitle(dec);
    if (title.rfind("Special:", 0) == 0) title.clear();         // a search page: not on the wiki
    return true;
}

std::string FetchPcgw(std::vector<Game> &games, const std::function<void(const std::string &)> &progress)
{
    std::vector<Game *> want;
    long long now = (long long)time(nullptr);
    {
        std::lock_guard<std::mutex> l(g_pcgwLock);
        PcgwLoad();
        for (auto &g : games)
        {
            auto it = g_pcgw.find(PcgwKey(g));
            if (it != g_pcgw.end() && now - it->second.when < (it->second.found ? 30 : 7) * 86400LL &&
                !(it->second.found && it->second.hdr < 0)) continue;      // cached before the HDR row was read: once more
            want.push_back(&g);
        }
    }
    if (want.empty()) return {};
    std::string err;
    size_t failedInRow = 0, notLooked = 0;
    bool stopped = false;
    std::set<Game *> settled;                                    // found, or definitely not on the wiki
    auto fail = [&](const std::string &e, size_t n) {
        notLooked += n;
        err = "PCGamingWiki: " + e;
        if (++failedInRow >= 2) stopped = true;
    };
    auto record = [&](Game &g, const std::string &page, const WikiPage &w) {
        PcgwEntry en;
        en.when = now;
        en.found = true;                                          // the page exists; apis 0 = its API box lists none
        en.apis = w.apis;
        en.text = w.text;
        en.hdr = w.hdr;
        if (w.hasApi && NormName(page) != NormName(g.name)) en.text += " (page \"" + page + "\")";
        std::lock_guard<std::mutex> l(g_pcgwLock);
        g_pcgw[PcgwKey(g)] = en;
        settled.insert(&g);
    };
    auto notFound = [&](Game &g) {
        PcgwEntry en; en.when = now;
        std::lock_guard<std::mutex> l(g_pcgwLock);
        g_pcgw[PcgwKey(g)] = en;
        settled.insert(&g);
    };

    // 1. By name: every game's name and its edition variants, 20 titles a request.
    std::vector<std::pair<Game *, std::string>> asks;
    for (Game *g : want) for (const std::string &v : PcgwNames(PcgwCleanName(g->name))) if (!v.empty()) asks.push_back({ g, v });
    std::vector<Game *> needAppid;
    for (size_t a = 0; a < asks.size() && !stopped;)
    {
        size_t b = a, len = 0;
        std::vector<std::string> titles;
        while (b < asks.size() && titles.size() < 20)
        {
            const size_t l = UrlEncode(asks[b].second).size() + 3;
            if (!titles.empty() && len + l > 3000) break;
            len += l; titles.push_back(asks[b].second); b++;
        }
        if (progress) progress("Looking up graphics APIs and HDR on PCGamingWiki (" + std::to_string(a) + "/" + std::to_string(asks.size()) + " names)");
        WikiBatch wb;
        std::string e;
        if (!WikiFetch(titles, wb, e))
        {
            std::set<Game *> gs;
            for (size_t k = a; k < b; k++) gs.insert(asks[k].first);
            fail(e, gs.size());
            a = b;
            continue;
        }
        failedInRow = 0;
        for (size_t k = a; k < b; k++)
        {
            Game &g = *asks[k].first;
            if (settled.count(&g)) continue;
            const std::string page = wb.resolved[asks[k].second];
            auto it = wb.pages.find(page);
            if (it == wb.pages.end()) continue;
            if (!g.appid.empty() && !it->second.appids.count(g.appid)) continue;   // same name, another game
            record(g, page, it->second);
        }
        a = b;
        if (a < asks.size()) Sleep(300);                                          // be gentle with the wiki
        std::lock_guard<std::mutex> l(g_pcgwLock);
        PcgwSave();                                                               // keep what was found so far
    }
    // 2. Steam games whose name didn't lead to their page: the wiki's app id redirect, then the pages it names.
    for (Game *g : want) if (!settled.count(g) && !g->appid.empty()) needAppid.push_back(g);
    std::vector<std::pair<Game *, std::string>> byId;
    for (size_t k = 0; k < needAppid.size() && !stopped; k++)
    {
        if (progress) progress("Looking up graphics APIs and HDR on PCGamingWiki (Steam ids " + std::to_string(k) + "/" + std::to_string(needAppid.size()) + ")");
        std::string title, e;
        if (!WikiAppidTitle(needAppid[k]->appid, title, e)) { fail(e, 1); continue; }
        failedInRow = 0;
        if (title.empty()) notFound(*needAppid[k]);
        else byId.push_back({ needAppid[k], title });
        Sleep(150);
    }
    for (size_t a = 0; a < byId.size() && !stopped;)
    {
        std::vector<std::string> titles;
        size_t b = a;
        while (b < byId.size() && titles.size() < 20) titles.push_back(byId[b++].second);
        WikiBatch wb;
        std::string e;
        if (!WikiFetch(titles, wb, e)) { fail(e, b - a); a = b; continue; }
        failedInRow = 0;
        for (size_t k = a; k < b; k++)
        {
            const std::string page = wb.resolved[byId[k].second];
            auto it = wb.pages.find(page);
            if (it != wb.pages.end()) record(*byId[k].first, page, it->second);
            else if (wb.missing.count(page)) notFound(*byId[k].first);
        }
        a = b;
        if (a < byId.size()) Sleep(300);
    }
    // 3. Name-only games that no title matched, after an answer for every request: not on the wiki (asked again in 7 days).
    if (!stopped && notLooked == 0)
        for (Game *g : want) if (!settled.count(g) && g->appid.empty()) notFound(*g);
    {
        std::lock_guard<std::mutex> l(g_pcgwLock);
        PcgwSave();
    }
    if (!err.empty())
    {
        size_t left = 0;
        for (Game *g : want) if (!settled.count(g)) left++;
        err += " -- " + std::to_string(left) + " games not looked up; they're tried again on the next scan";
    }
    return err;
}

// ------------------------------------------------------------------ HDR mods (RenoDX, Luma)

// One game an HDR mod is listed for. name: as the list writes it; mod: "RenoDX", "RenoDX (Unreal Engine Extended)",
// "Luma", "Luma (Unreal Engine)", or a related mod's name.
struct HdrModEntry { std::string norm, mod; bool working = false; };
static std::vector<HdrModEntry> g_hdrMods;
static bool g_hdrModsLoaded = false;
static std::mutex g_hdrModsLock;
static std::wstring HdrModsPath() { return Join(DataDir(), L"hdrmods_cache.txt"); }

// A table row's cells: "| a | b |" -> {"a", "b"}.
static std::vector<std::string> MdCells(const std::string &line)
{
    std::vector<std::string> c;
    size_t a = line.find('|');
    if (a == std::string::npos) return c;
    for (;;)
    {
        size_t b = line.find('|', a + 1);
        if (b == std::string::npos) break;
        c.push_back(Trim(line.substr(a + 1, b - a - 1)));
        a = b;
    }
    return c;
}

// "[Red Dead Redemption 2 (Vulkan)](https://...)" -> "Red Dead Redemption 2 (Vulkan)"; "**x**" -> "x"
static std::string MdText(std::string t)
{
    if (!t.empty() && t[0] == '[')
    {
        size_t e = t.find("](");
        if (e != std::string::npos) t = t.substr(1, e - 1);
    }
    std::string o;
    for (size_t i = 0; i < t.size(); i++) { if (t[i] == '*' || t[i] == '`') continue; o += t[i]; }
    return Trim(o);
}

static void HdrModAdd(std::vector<HdrModEntry> &out, const std::string &name, const std::string &mod, bool working)
{
    // "Batman Arkham City + Origin", "Borderlands 2 / The Pre-Sequel": each part is a game
    std::vector<std::string> parts{ name };
    for (const char *sep : { " + ", " / " })
    {
        std::vector<std::string> next;
        for (auto &p : parts)
        {
            size_t a = 0, b;
            while ((b = p.find(sep, a)) != std::string::npos) { next.push_back(p.substr(a, b - a)); a = b + strlen(sep); }
            next.push_back(p.substr(a));
        }
        parts = next;
    }
    for (auto &p : parts)
    {
        std::string n = NormName(p);
        if (n.size() >= 3) out.push_back({ n, mod, working });
    }
}

// RenoDX's mods list (its wiki's Mods page): the main table, the multi-game mods' tables (Unreal Engine Extended,
// Unity, Source: games they're known to work in) and Related Mods; Deprecated mods are left out.
static void ParseRenoDx(const std::string &md, std::vector<HdrModEntry> &out)
{
    std::string section = "RenoDX";
    bool inList = false, related = false;
    size_t a = 0;
    while (a < md.size())
    {
        size_t e = md.find('\n', a);
        std::string line = md.substr(a, (e == std::string::npos ? md.size() : e) - a);
        a = e == std::string::npos ? md.size() : e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("# ", 0) == 0)
        {
            std::string h = LowerA(line);
            if (h.find("deprecated") != std::string::npos) break;
            inList = h.find("list") != std::string::npos || h.find("related") != std::string::npos;
            related = h.find("related") != std::string::npos;
            section = "RenoDX";
            continue;
        }
        if (line.rfind("## ", 0) == 0 && LowerA(line).find("multi-game") != std::string::npos) { inList = true; continue; }
        if (line.rfind("### ", 0) == 0)
        {
            std::string h = Trim(line.substr(4));
            size_t cut = h.find(" [");
            if (cut != std::string::npos) h.resize(cut);
            if (LowerA(h) != "legend") section = "RenoDX (" + Trim(h) + ")";
            continue;
        }
        if (!inList || line.rfind("|", 0) != 0) continue;
        auto c = MdCells(line);
        if (c.empty()) continue;
        std::string name = MdText(c[0]);
        if (name.empty() || LowerA(name) == "name" || name[0] == ':' || name[0] == '-') continue;
        const bool wip = line.find(":construction:") != std::string::npos;
        if (related)
        {
            // "CONTROL - HDR Ultrawide DLSS RT Patch": the game, then the mod's name
            size_t d = name.find(" - ");
            std::string mod = d != std::string::npos ? Trim(name.substr(d + 3)) : name;
            if (LowerA(mod).find("luma framework") != std::string::npos) continue;   // a pointer to Luma's own list
            HdrModAdd(out, d != std::string::npos ? name.substr(0, d) : name, mod, !wip);
        }
        else HdrModAdd(out, name, section, !wip);
    }
}

// Luma's mods list (its wiki's home page): Completed Mods, WIP Mods (planned ones left out) and the Unreal Engine
// mod's table (rows where HDR works). A row whose download is a release file counts only if the latest release has it.
static void ParseLuma(const std::string &md, const std::set<std::string> &assets, std::vector<HdrModEntry> &out)
{
    enum { None, Done, Wip, Ue } sec = None;
    int hdrCol = -1;
    size_t a = 0;
    while (a < md.size())
    {
        size_t e = md.find('\n', a);
        std::string line = md.substr(a, (e == std::string::npos ? md.size() : e) - a);
        a = e == std::string::npos ? md.size() : e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("# ", 0) == 0)
        {
            std::string h = LowerA(line);
            sec = h.find("completed") != std::string::npos ? Done : h.find("wip") != std::string::npos ? Wip
                : h.find("unreal") != std::string::npos ? Ue : None;
            hdrCol = -1;
            if (sec == Ue && !assets.empty() && !assets.count("luma-unreal_engine.zip")) sec = None;
            continue;
        }
        if (sec == None || line.rfind("|", 0) != 0) continue;
        auto c = MdCells(line);
        if (c.empty()) continue;
        std::string name = MdText(c[0]);
        if (LowerA(name) == "name")
        {
            for (size_t k = 0; k < c.size(); k++) if (LowerA(c[k]) == "hdr") hdrCol = (int)k;
            continue;
        }
        if (name.empty() || name[0] == '-' || name[0] == ':') continue;
        if (sec == Ue)
        {
            if (hdrCol < 0 || hdrCol >= (int)c.size() || c[hdrCol].find("\xE2\x9C\x85") == std::string::npos) continue;   // ✅
            HdrModAdd(out, name, "Luma (Unreal Engine)", true);
            continue;
        }
        if (line.find("\xF0\x9F\x92\xA1") != std::string::npos) continue;           // 💡 planned
        const bool wip = sec == Wip || line.find("\xF0\x9F\x9A\xA7") != std::string::npos;   // 🚧
        // the release file it links to, if any
        size_t r = line.find("releases/latest/download/");
        if (r != std::string::npos && !assets.empty())
        {
            r += 25;
            size_t q = line.find_first_of(")\" ", r);
            if (!assets.count(LowerA(line.substr(r, q == std::string::npos ? std::string::npos : q - r)))) continue;
        }
        HdrModAdd(out, name, "Luma", !wip);
    }
}

static void HdrModsLoad()
{
    if (g_hdrModsLoaded) return;
    g_hdrModsLoaded = true;
    std::ifstream in{fs::path(HdrModsPath())};
    std::string line;
    std::getline(in, line);                                       // when it was fetched
    while (std::getline(in, line))
    {
        size_t t1 = line.find('\t'), t2 = t1 == std::string::npos ? t1 : line.find('\t', t1 + 1);
        if (t2 == std::string::npos) continue;
        g_hdrMods.push_back({ line.substr(0, t1), line.substr(t1 + 1, t2 - t1 - 1), line.substr(t2 + 1) == "1" });
    }
}

std::string FetchHdrMods(const std::function<void(const std::string &)> &progress)
{
    const long long now = (long long)time(nullptr);
    {
        std::ifstream in{fs::path(HdrModsPath())};
        std::string first;
        if (std::getline(in, first) && now - atoll(first.c_str()) < 86400LL) return {};
    }
    if (progress) progress("Looking up HDR mods (RenoDX, Luma)...");
    std::vector<HdrModEntry> found;
    std::string err, body, e;
    bool any = false;
    if (HttpGet(L"https://raw.githubusercontent.com/wiki/clshortfuse/renodx/Mods.md", body, e)) { ParseRenoDx(body, found); any = true; }
    else err = "RenoDX mods list: " + e;
    std::set<std::string> assets;
    body.clear(); e.clear();
    if (HttpGet(L"https://api.github.com/repos/Filoppi/Luma-Framework/releases/latest", body, e))
    {
        Jv root; size_t i = 0;
        if (JsonParse(body, i, root))
            if (const Jv *as = root.get("assets")) for (auto &x : as->a) { std::string n = LowerA(x.str("name")); if (!n.empty()) assets.insert(n); }
    }
    body.clear(); e.clear();
    if (HttpGet(L"https://raw.githubusercontent.com/wiki/Filoppi/Luma-Framework/Home.md", body, e)) { ParseLuma(body, assets, found); any = true; }
    else err += std::string(err.empty() ? "" : "; ") + "Luma mods list: " + e;
    if (!any) return "HDR mods: " + err;                          // keep the old list
    std::lock_guard<std::mutex> l(g_hdrModsLock);
    g_hdrMods = found;
    g_hdrModsLoaded = true;
    std::ofstream out{fs::path(HdrModsPath()), std::ios::trunc | std::ios::binary};
    out << (err.empty() ? now : now - 86400LL + 3600LL) << '\n';  // a list that failed is tried again within the hour
    for (auto &m : g_hdrMods) out << m.norm << '\t' << m.mod << '\t' << (m.working ? 1 : 0) << '\n';
    return err.empty() ? std::string() : "HDR mods: " + err;
}

static void HdrModApply(Game &g)
{
    std::lock_guard<std::mutex> l(g_hdrModsLock);
    HdrModsLoad();
    g.hdrMods.clear(); g.hdrModWorking = false;
    std::set<std::string> names;
    for (auto &v : PcgwNames(PcgwCleanName(g.name))) names.insert(NormName(v));
    std::vector<std::pair<std::string, bool>> mods;               // a mod listed twice (two tables): working wins
    for (auto &m : g_hdrMods)
    {
        if (!names.count(m.norm)) continue;
        auto it = std::find_if(mods.begin(), mods.end(), [&](const std::pair<std::string, bool> &x) { return x.first == m.mod; });
        if (it == mods.end()) mods.push_back({ m.mod, m.working });
        else it->second = it->second || m.working;
    }
    for (auto &m : mods)
    {
        g.hdrMods += (g.hdrMods.empty() ? "" : "; ") + m.first + (m.second ? "" : " (in progress)");
        if (m.second) g.hdrModWorking = true;
    }
}

// ------------------------------------------------------------------ detection

// ------------------------------------------------------------------ ReShade effects and presets (BFI shader)

// A path from ReShade.ini: relative ones are relative to the folder ReShade.ini is in.
static std::wstring ReShadeIniPath(const std::wstring &base, std::wstring v)
{
    v = W(Trim(U8(v)));
    if (v.size() >= 2 && v.front() == L'"' && v.back() == L'"') v = v.substr(1, v.size() - 2);
    while (!v.empty() && (v.back() == L'*' || v.back() == L'\\' || v.back() == L'/')) v.pop_back();   // "...\Shaders\**"
    if (v.empty()) return base;
    if (v.size() > 1 && v[1] == L':') return v;
    if (v[0] == L'\\' || v[0] == L'/') return v;
    if (v[0] == L'.' && (v.size() == 1 || v[1] == L'\\' || v[1] == L'/')) v = v.size() > 2 ? v.substr(2) : L"";
    return v.empty() ? base : Join(base, v);
}

// Where ReShade loads effects from (the first EffectSearchPaths entry) and its active preset.
static void ReShadeEffectPaths(const std::wstring &reshadeDir, std::wstring &shaderDir, std::wstring &preset)
{
    std::wstring ini = Join(reshadeDir, L"ReShade.ini");
    wchar_t buf[4096]{};
    GetPrivateProfileStringW(L"GENERAL", L"EffectSearchPaths", L"", buf, 4096, ini.c_str());
    std::wstring first = buf;
    size_t c = first.find(L',');
    if (c != std::wstring::npos) first = first.substr(0, c);
    shaderDir = Trim(U8(first)).empty() ? Join(reshadeDir, L"reshade-shaders\\Shaders") : ReShadeIniPath(reshadeDir, first);
    buf[0] = 0;
    GetPrivateProfileStringW(L"GENERAL", L"PresetPath", L"", buf, 4096, ini.c_str());
    preset = Trim(U8(buf)).empty() ? Join(reshadeDir, L"ReShadePreset.ini") : ReShadeIniPath(reshadeDir, buf);
}

static std::vector<std::wstring> SubDirs(const std::wstring &d);
static const char *kShaderTech = "BFIPresenter_Shader@BFIPresenter_Shader.fx";

// The preset's "Techniques=" / "TechniqueSorting=" lines (before the first [section]).
static std::vector<std::string> ReadLines(const std::wstring &path)
{
    std::vector<std::string> out;
    std::ifstream in{fs::path(path), std::ios::binary};
    std::string l;
    while (std::getline(in, l)) { if (!l.empty() && l.back() == '\r') l.pop_back(); out.push_back(l); }
    return out;
}

static bool PresetHasShader(const std::wstring &preset)
{
    for (auto &l : ReadLines(preset))
    {
        if (!l.empty() && l[0] == '[') break;
        if (l.rfind("Techniques=", 0) == 0)
        {
            std::string v = "," + l.substr(11) + ",";
            return v.find(std::string(",") + kShaderTech + ",") != std::string::npos;
        }
    }
    return false;
}

// Turns the shader on (listed last, so it runs after every other effect) or off in the preset.
static bool PresetSetShader(const std::wstring &preset, bool on)
{
    std::vector<std::string> lines = ReadLines(preset);
    auto edit = [&](const char *key) {
        size_t kl = strlen(key);
        size_t at = std::string::npos, firstSection = lines.size();
        for (size_t i = 0; i < lines.size(); i++)
        {
            if (!lines[i].empty() && lines[i][0] == '[') { firstSection = i; break; }
            if (lines[i].rfind(key, 0) == 0) { at = i; break; }
        }
        std::vector<std::string> items;
        if (at != std::string::npos)
        {
            std::string v = lines[at].substr(kl);
            size_t p = 0;
            while (p <= v.size())
            {
                size_t c = v.find(',', p);
                std::string it = v.substr(p, c == std::string::npos ? std::string::npos : c - p);
                if (!it.empty() && it != kShaderTech) items.push_back(it);
                if (c == std::string::npos) break;
                p = c + 1;
            }
        }
        if (on) items.push_back(kShaderTech);
        std::string line = key;
        for (size_t i = 0; i < items.size(); i++) line += (i ? "," : "") + items[i];
        if (at != std::string::npos) lines[at] = line;
        else if (on) lines.insert(lines.begin() + firstSection, line);
    };
    edit("Techniques=");
    edit("TechniqueSorting=");
    std::ofstream o{fs::path(preset), std::ios::binary | std::ios::trunc};
    if (!o) return false;
    for (auto &l : lines) o << l << "\r\n";
    return (bool)o;
}

static void DetectShader(Game &g)
{
    g.shaderPath.clear(); g.shaderVersion.clear(); g.shaderOn = false; g.shaderDir.clear(); g.presetPath.clear();
    if (!g.reshade) return;
    ReShadeEffectPaths(DirOf(g.reshadeDll.path), g.shaderDir, g.presetPath);
    std::wstring f = Join(g.shaderDir, kShaderFile);
    if (!Exists(f)) return;
    g.shaderPath = f;
    g.shaderVersion = ShaderVersionOf(f);
    g.shaderOn = PresetHasShader(g.presetPath);
}

const Effect kEffect[kEffects] = {
    { "CRT-Standalone", L"CRT-Standalone.fx", "artzox/CRT-Standalone", "CRT_Standalone", "CRT look" },
    { "Film-Standalone", L"Film-Standalone.fx", "artzox/Film-Standalone", "Film_Standalone", "film look" } };
static const wchar_t *kFxh = L"ReShade.fxh";

static std::wstring EffectDir(int i)             // downloaded copies: effects\<name>\<version>\<file>
{
    std::wstring d = Join(DataDir(), L"effects");
    CreateDirectoryW(d.c_str(), nullptr);
    if (i < 0) return d;
    d = Join(d, W(kEffect[i].name));
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}
static std::wstring EffectCopy(int i, const std::string &ver) { return Join(Join(EffectDir(i), W(ver)), kEffect[i].file); }
static std::wstring LatestKey(int i) { return L"Latest_" + W(kEffect[i].name); }
std::string LatestEffect(int i) { return U8(LoadSetting(LatestKey(i).c_str())); }

// "CRT-Standalone.fx  --  v1.6.1" at the top of the file; a file without that line is compared with the downloaded copies.
static std::string EffectVersionOf(const std::wstring &file, int i)
{
    const std::vector<char> v = ReadBytes(file, 4096);
    const std::string t(v.begin(), v.end());
    size_t p = t.find(U8(kEffect[i].file));
    const size_t nl = p == std::string::npos ? p : t.find('\n', p);
    if (p != std::string::npos && (p = t.find(" v", p)) != std::string::npos && p < nl)
    {
        std::string out;
        for (p += 2; p < t.size() && (isdigit((unsigned char)t[p]) || t[p] == '.'); p++) out += t[p];
        while (!out.empty() && out.back() == '.') out.pop_back();
        if (!out.empty()) return out;
    }
    std::string best;
    std::error_code ec;
    for (auto &e : fs::directory_iterator(fs::path(EffectDir(i)), ec))
    {
        const std::string ver = U8(e.path().filename().wstring());
        if (CompareVersions(ver, best) > 0 && SameContent(file, Join(e.path().wstring(), kEffect[i].file))) best = ver;
    }
    return best.empty() ? "?" : best;
}

// ReShade's folder for the game: next to its DLL, or next to the .exe where its Vulkan layer loads it ("" = no ReShade).
static std::wstring ReShadeBase(const Game &g)
{
    if (g.route == Route::Vulkan) return g.reshadeVkIni && !g.exe.empty() ? DirOf(g.exe) : std::wstring();
    return g.reshade ? DirOf(g.reshadeDll.path) : std::wstring();
}
bool EffectsPossible(const Game &g) { return !ReShadeBase(g).empty(); }
bool EffectOutdated(const Game &g, int i)
{
    const std::string n = LatestEffect(i);
    return !g.fx[i].path.empty() && !n.empty() && (g.fx[i].version == "?" || CompareVersions(g.fx[i].version, n) < 0);
}

// Every folder of EffectSearchPaths ("**" = with the folders below), for the two shaders and ReShade.fxh.
static void FindEffects(const std::wstring &base, std::wstring found[kEffects], std::wstring &fxh)
{
    wchar_t buf[8192]{};
    GetPrivateProfileStringW(L"GENERAL", L"EffectSearchPaths", L"", buf, 8192, Join(base, L"ReShade.ini").c_str());
    std::wstring v = buf;
    if (Trim(U8(v)).empty()) v = L".\\reshade-shaders\\Shaders\\**";
    int budget = 4000;
    std::function<void(const std::wstring &, int)> look = [&](const std::wstring &d, int depth) {
        for (int i = 0; i < kEffects; i++) if (found[i].empty() && Exists(Join(d, kEffect[i].file))) found[i] = Join(d, kEffect[i].file);
        if (fxh.empty() && Exists(Join(d, kFxh))) fxh = Join(d, kFxh);
        if (depth <= 0 || budget <= 0) return;
        for (auto &s : SubDirs(d)) if (--budget > 0) look(Join(d, s), depth - 1);
    };
    for (size_t p = 0; p <= v.size();)
    {
        size_t c = v.find(L',', p);
        if (c == std::wstring::npos) c = v.size();
        const std::wstring one = v.substr(p, c - p);
        p = c + 1;
        if (Trim(U8(one)).empty()) continue;
        look(ReShadeIniPath(base, one), one.find(L"**") != std::wstring::npos ? 6 : 0);
    }
}

// The CRT shader's own strobe (ENABLE_DECAY=1, in the preset or in ReShade.ini) on top of the presenter's
static bool DecayOn(const std::wstring &ini)
{
    for (const std::string &l : ReadLines(ini))
        if (l.rfind("PreprocessorDefinitions=", 0) == 0)
            for (size_t p = 0; (p = l.find("ENABLE_DECAY=", p)) != std::string::npos; p += 13)
                if (p + 13 < l.size() && l[p + 13] != '0') return true;
    return false;
}

static void DetectEffects(Game &g)
{
    for (auto &f : g.fx) f = EffectState();
    const std::wstring base = ReShadeBase(g);
    if (base.empty()) return;
    std::wstring found[kEffects], fxh;
    FindEffects(base, found, fxh);
    for (int i = 0; i < kEffects; i++)
        if (!found[i].empty()) { g.fx[i].path = found[i]; g.fx[i].version = EffectVersionOf(found[i], i); }
    if (g.fx[0].path.empty()) return;
    std::wstring sd, preset;
    ReShadeEffectPaths(base, sd, preset);
    if (DecayOn(preset) || DecayOn(Join(base, L"ReShade.ini")))
        g.notes.push_back("CRT-Standalone has its own BFI switched on (ENABLE_DECAY=1): set it to 0 in ReShade's list, or both strobe at once.");
}

static bool SteamOnline(const std::string &appid);
static std::string FindAntiCheat(const std::wstring &root, const std::wstring &exeDir);

void Detect(Game &g)
{
    g.notes.clear();
    g.reshade = g.optiscaler = g.dxvk = g.dgvoodoo = g.specialK = false;
    g.reshadeDll = {};
    g.addonPath.clear(); g.addonVersion.clear(); g.addonWrongBits = false;
    g.ini = false; g.iniPath.clear();
    g.bits = 0; g.apis = 0;
    g.route = Route::Unknown;
    if (g.exe.empty())
    {
        g.notes.push_back("No game executable found in this folder.");
        return;
    }
    ExeFacts ef = AnalyzeExe(g.exe);
    g.bits = ef.bits;
    g.exeApis = ef.apis;
    PcgwApply(g);
    HdrModApply(g);
    g.apis = (g.pcgwKnown && g.pcgwApis) ? g.pcgwApis : g.exeApis;
    if (Lower(NameOf(g.exe)) == L"scummvm.exe") g.apis = g.exeApis;    // (a page tells of the game's original, not of ScummVM)
    g.tested = TestedFor(g.name);
    // Emulators and other folder games are often named after their release folder ("rpcs3-v0.0.38-18291_win64"): the
    // executable's name then says what it is ("rpcs3.exe", "pcsx2-qt.exe", "shadPS4.exe").
    if (g.tested.empty() && !g.exe.empty()) g.tested = TestedForExe(U8(NameOf(g.exe)));
    std::wstring dir = DirOf(g.exe);
    g.online = g.store == "Steam" && !g.appid.empty() && SteamOnline(g.appid);
    g.antiCheat = FindAntiCheat(g.root, dir);

    for (auto n : kReShadeNames)
    {
        std::wstring p = Join(dir, n);
        if (!Exists(p)) continue;
        DllInfo d = ReadDllInfo(p);
        if (InfoHas(d, "ReShade"))
        {
            if (!g.reshade) { g.reshade = true; g.reshadeDll = d; g.reshadeDll.version = ShortVersion(d.version); }
        }
        else if (InfoHas(d, "OptiScaler")) g.optiscaler = true;
        else if (InfoHas(d, "Special K")) g.specialK = true;
        else if (InfoHas(d, "dgVoodoo")) g.dgvoodoo = true;
    }
    if (Exists(Join(dir, L"OptiScaler.ini")) || Exists(Join(dir, L"OptiScaler.dll"))) g.optiscaler = true;
    // RE Engine and REFramework
    g.reEngine = Exists(Join(dir, L"re_chunk_000.pak")) || Exists(Join(g.root, L"re_chunk_000.pak"));
    g.reframework = false; g.reframeworkVersion.clear(); g.dinput8Other.clear();
    {
        const std::wstring di = Join(dir, L"dinput8.dll");
        if (Exists(di))
        {
            const DllInfo d = ReadDllInfo(di);
            const std::wstring rec = LoadSetting((L"REF_" + PathKey(g.root)).c_str());
            if (InfoHas(d, "REFramework") || DirExists(Join(dir, L"reframework")) || !rec.empty())
            {
                g.reframework = true;
                g.reframeworkVersion = U8(rec);
            }
            else g.dinput8Other = InfoHas(d, "OptiScaler") ? "OptiScaler" : !d.product.empty() ? d.product : "another program";
        }
    }
    if (Exists(Join(dir, L"dgVoodoo.conf"))) g.dgvoodoo = true;
    for (auto n : { L"d3d11.dll", L"dxgi.dll", L"d3d9.dll", L"d3d10core.dll" })
    {
        std::wstring p = Join(dir, n);
        if (!Exists(p) || (g.reshade && Lower(g.reshadeDll.path) == Lower(p))) continue;
        DllInfo d = ReadDllInfo(p);
        if (InfoHas(d, "ReShade") || InfoHas(d, "OptiScaler") || InfoHas(d, "dgVoodoo") || InfoHas(d, "Special K")) continue;
        Mapped m(p);
        if (FindNoCase(m.view(), "dxvk")) { g.dxvk = true; break; }
    }
    if (g.dgvoodoo) g.apis = (g.apis & ~(ApiD3D8 | ApiD3D9 | ApiD3D10)) | ApiD3D11;   // dgVoodoo hands ReShade a D3D11 device

    // Where ReShade looks for add-ons: [ADDON] AddonPath in ReShade.ini, else next to ReShade's DLL.
    std::wstring addonDir = g.reshade ? DirOf(g.reshadeDll.path) : dir;
    std::wstring rsIni = Join(addonDir, L"ReShade.ini");
    if (Exists(rsIni))
    {
        wchar_t buf[2048]{};
        GetPrivateProfileStringW(L"ADDON", L"AddonPath", L"", buf, 2048, rsIni.c_str());
        std::wstring ap = buf;
        if (!ap.empty())
        {
            if (ap.size() > 1 && ap[0] == L'.' ) ap = Join(addonDir, ap.substr(ap[1] == L'\\' || ap[1] == L'/' ? 2 : 1));
            else if (ap.find(L':') == std::wstring::npos && ap[0] != L'\\') ap = Join(addonDir, ap);
            if (DirExists(ap)) { addonDir = ap; g.notes.push_back("ReShade.ini sets an add-on folder: " + U8(ap)); }
        }
    }
    for (auto n : { L"BFIPresenter.addon64", L"BFIPresenter.addon32", L"BFIPresenter.addon" })
    {
        std::wstring p = Join(addonDir, n);
        if (!Exists(p)) continue;
        if (g.addonPath.empty()) { g.addonPath = p; g.addonVersion = BfiVersionOf(p, false); }
        bool is64 = Lower(std::wstring(n)) == L"bfipresenter.addon64";
        if ((is64 && g.bits == 32) || (!is64 && g.bits == 64)) g.addonWrongBits = true;
    }
    // RTX Remix (Half-Life 2 RTX, Portal RTX): the game's own .exe is Direct3D 9, and the picture is drawn through Vulkan
    // by NvRemixBridge.exe in .trex (bin\.trex next to hl2.exe). The Vulkan layer runs there, so its ini goes there.
    g.remixDir.clear();
    for (const std::wstring &d : { Join(dir, L".trex"), Join(Join(g.root, L"bin"), L".trex"), Join(g.root, L".trex") })
        if (Exists(Join(d, L"NvRemixBridge.exe"))) { g.remixDir = d; break; }
    if (!g.remixDir.empty()) g.notes.push_back("RTX Remix: drawn through Vulkan by NvRemixBridge.exe; BFIPresenter.ini goes next to it (" + U8(g.remixDir) + ")");
    for (auto d : { g.remixDir, addonDir, dir })
    {
        if (d.empty()) continue;
        std::wstring p = Join(d, L"BFIPresenter.ini");
        if (Exists(p)) { g.ini = true; g.iniPath = p; break; }
    }
    g.selfResize = g.ini ? (int)GetPrivateProfileIntW(L"BFI", L"PresenterResize", -1, g.iniPath.c_str()) : -1;

    // Route
    std::wstring ro = LoadSetting(RouteKey(g.root).c_str(), L"");
    unsigned dxApis = g.apis & (ApiD3D8 | ApiD3D9 | ApiD3D11 | ApiD3D12 | ApiGL);   // Direct3D 8 through d3d8to9 (Direct3D 9)
    DetectShader(g);
    g.reshadeVkIni = Exists(Join(dir, L"ReShade.ini"));
    g.shaderRecommended = g.tested.find("BFI shader recommended") != std::string::npos;
    g.selfResizeRecommended = g.tested.find("PresenterResize") != std::string::npos;
    g.selfResizeValue = g.tested.find("PresenterResize=2") != std::string::npos ? 2 : 1;
    if (ro == L"vulkan") g.route = Route::Vulkan;
    else if (ro == L"dx") g.route = g.bits == 32 ? Route::Addon32 : Route::Addon64;
    else if (ro == L"shader") g.route = Route::Shader;
    else if (!g.shaderPath.empty() && g.addonPath.empty()) g.route = Route::Shader;       // installed that way
    else if (g.shaderRecommended && g.addonPath.empty() && (g.apis & (ApiD3D8 | ApiD3D9 | ApiD3D11 | ApiD3D12 | ApiGL)))
        g.route = Route::Shader;                                                          // the tested list suggests it
    else if (g.dxvk || !g.remixDir.empty()) g.route = Route::Vulkan;
    // The executable itself can only load Vulkan: that beats a store page or wiki listing Direct3D too (PT-PC).
    else if ((g.exeApis & ApiVulkan) && !(g.exeApis & (ApiD3D8 | ApiD3D9 | ApiD3D11 | ApiD3D12 | ApiGL))) g.route = Route::Vulkan;
    else if ((g.apis & ApiVulkan) && g.tested.find("(Vulkan") != std::string::npos) g.route = Route::Vulkan;
    else if (dxApis) g.route = g.bits == 32 ? Route::Addon32 : Route::Addon64;
    else if (g.apis & ApiVulkan) g.route = Route::Vulkan;
    else if (g.apis & ApiD3D10) g.route = Route::Unsupported;
    else g.route = g.bits == 32 ? Route::Addon32 : g.bits == 64 ? Route::Addon64 : Route::Unknown;

    DetectEffects(g);
    if (g.route == Route::Vulkan && (g.reshade || !g.addonPath.empty()))
    {
        std::string what = g.reshade ? "ReShade as " + U8(NameOf(g.reshadeDll.path)) : "";
        if (!g.addonPath.empty()) what += (what.empty() ? "" : " and ") + std::string("the DX add-on");
        g.notes.push_back("Vulkan game with " + what + " in its folder: remove them (Remove, Undo or by hand). They hook the "
                          "hidden DXGI swap chain NVIDIA's Vulkan driver presents through, next to the Vulkan layer -- PT-PC crashed "
                          "this way. For ReShade effects use ReShade's own setup with its Vulkan option.");
    }
    if (Exists(Join(dir, L"FNA.dll")))
        g.notes.push_back("FNA game: add --graphics D3D11 to its launch options so ReShade (as dxgi.dll) and BFI Presenter run "
                          "on Direct3D 11 (the game's log.txt shows the driver in use).");
    else if (!g.exe.empty() && FileSize(g.exe) < (100ll << 20))
    {
        Mapped m(g.exe);
        if (ReadPe(m.view()).dotnet && FindNoCase(m.view(), "Microsoft.Xna.Framework"))
            g.notes.push_back("XNA game: Direct3D 9 runs through Microsoft's shared XNA runtime, which doesn't load ReShade from "
                              "the game folder. Use an FNA build if the game has one (Celeste: Steam beta \"opengl\").");
    }
    if (g.bits == 0) g.notes.push_back("Couldn't read the executable's header; pick the game's .exe below.");
    if (!g.apis)
        g.notes.push_back(std::string("The graphics API wasn't recognised: ") +
                          (g.pcgwKnown ? (g.pcgwText.empty() ? std::string("PCGamingWiki's page lists none")
                                                             : "PCGamingWiki lists only " + g.pcgwText + ", which BFI Presenter doesn't support")
                                       : std::string("PCGamingWiki didn't find this game (or wasn't reached; Scan tries again)")) +
                          ", and the executable doesn't show it (a launcher, or an API loaded at run time). The route below is a guess; "
                          "pick the game's own .exe below if this one is a launcher.");
    if (g.pcgwKnown && g.pcgwApis && g.exeApis && !(g.pcgwApis & g.exeApis & (ApiD3D8 | ApiD3D9 | ApiD3D11 | ApiD3D12 | ApiGL | ApiVulkan)))
        g.notes.push_back("PCGamingWiki lists " + ApiText(g.pcgwApis) + "; the executable looked like " + ApiText(g.exeApis) +
                          ". The route follows PCGamingWiki.");
    if ((g.apis & ApiD3D12) && (g.apis & ApiVulkan) && !g.dxvk)
        g.notes.push_back("The game supports both Direct3D 12 and Vulkan: the route follows the API you run it with (change it below).");
    if (g.route == Route::Unsupported) g.notes.push_back("Direct3D 10 games aren't supported (try DXVK and the Vulkan layer).");
    if ((g.route == Route::Addon64 || g.route == Route::Addon32) && !g.reshade)
        g.notes.push_back("ReShade isn't installed for this game. Install ReShade (with full add-on support) first: reshade.me");
    if (g.reEngine && !g.reframework && UsesReShadeRoute(g.route))
        g.notes.push_back("RE Engine game: ReShade usually needs REFramework here, or the game crashes at start or ReShade's overlay "
                          "never shows (so BFI can't start either). Install the latest REFramework nightly in the REFramework row below; "
                          "skip it if your setup already works.");
    if ((g.route == Route::Addon64 || g.route == Route::Addon32) && g.reshade && (g.apis & (ApiD3D8 | ApiD3D9)) &&
        !(g.apis & (ApiD3D11 | ApiD3D12)) && CompareVersions(g.reshadeDll.version, "6.8") < 0)
        g.notes.push_back("Direct3D 9 needs ReShade 6.8 or newer (installed: " + g.reshadeDll.version + ").");
    // Direct3D 8: ReShade and the presenter work on Direct3D 9, so the game needs crosire's d3d8to9 (a d3d8.dll that
    // turns its Direct3D 8 calls into Direct3D 9) next to the exe, with ReShade as d3d9.dll.
    if ((g.apis & ApiD3D8) && !(g.apis & (ApiD3D9 | ApiD3D11 | ApiD3D12)) && !g.dgvoodoo && !g.exe.empty())
    {
        if (Exists(Join(DirOf(g.exe), L"d3d8.dll")))
            g.notes.push_back("Direct3D 8 game: a d3d8.dll is next to the executable (d3d8to9, if it's crosire's), so it runs "
                              "through Direct3D 9 with ReShade as d3d9.dll and the DX add-on.");
        else
            g.notes.push_back("Direct3D 8 game: BFI Presenter works through Direct3D 9. Download the "
                              "[d3d8to9 converter](https://github.com/crosire/d3d8to9) by crosire and put the d3d8.dll next to the "
                              "executable to translate DX8 to DX9. The \"Install ReShade\" button then adds the d3d9.dll file, "
                              "necessary for ReShade to hook into the game. Or run ReShade's own setup and pick Direct3D 8, which "
                              "downloads d3d8to9 for you. Needs ReShade 6.8 or newer.");
    }
    if (g.reshade && Lower(NameOf(g.reshadeDll.path)).rfind(L"reshade", 0) == 0)
        g.notes.push_back("ReShade is loaded as " + U8(NameOf(g.reshadeDll.path)) + (g.optiscaler ? " by OptiScaler." : " by another loader."));
    if (g.optiscaler) g.notes.push_back("OptiScaler is installed. Resident Evil 4 hung its GPU with OptiScaler and the presenter.");
    if (g.dxvk && g.bits == 32) g.notes.push_back("DXVK in a 32-bit game: the 32-bit add-on without DXVK usually works better (Twelve Minutes, Alan Wake flickered through DXVK).");
    if (g.dgvoodoo) g.notes.push_back("dgVoodoo is installed: ReShade sees a Direct3D 11 game; use the DX add-on.");
    if (g.apis & ApiGL && !(g.apis & (ApiD3D11 | ApiD3D12 | ApiD3D9 | ApiD3D8)) && !g.dgvoodoo)
        g.notes.push_back("OpenGL needs an NVIDIA GPU. Old OpenGL games may need the NVIDIA profile setting Vulkan/OpenGL present method = Prefer layered on DXGI swapchain.");
    if (g.addonWrongBits) g.notes.push_back("An add-on for the wrong bitness is installed; Install replaces it with the right one.");
    if (g.route == Route::Vulkan && ExeRunsAsAdmin(g.exe))
        g.notes.push_back("The game is set to run as administrator: the Vulkan layer only loads there when it is installed for "
                          "all users (Vulkan layer: All users).");
}

// ------------------------------------------------------------------ discovery

static Game *AddGame(std::vector<Game> &out, std::set<std::wstring> &seen, const std::string &name,
                     const std::string &store, const std::wstring &root)
{
    if (root.empty() || !DirExists(root)) return nullptr;
    std::wstring key = Lower(root);
    while (!key.empty() && (key.back() == L'\\' || key.back() == L'/')) key.pop_back();
    if (seen.count(key)) return nullptr;
    seen.insert(key);
    Game g;
    g.name = name.empty() ? U8(NameOf(root)) : name;
    g.store = store;
    g.root = root;
    out.push_back(g);
    return &out.back();
}

static std::string VdfValue(const std::string &text, const std::string &key)
{
    std::string k = "\"" + key + "\"";
    size_t p = LowerA(text).find(LowerA(k));
    if (p == std::string::npos) return {};
    size_t a = text.find('"', p + k.size());
    if (a == std::string::npos) return {};
    size_t b = text.find('"', a + 1);
    std::string v = text.substr(a + 1, b - a - 1);
    std::string out;
    for (size_t i = 0; i < v.size(); i++)
    {
        if (v[i] == '\\' && i + 1 < v.size() && v[i + 1] == '\\') { out += '\\'; i++; }
        else out += v[i];
    }
    return out;
}

// Steam's local app info cache (appcache\appinfo.vdf, binary KeyValues): for each app it lists,
// whether "common/onlyvrsupport" is set, and whether "common/category" has a multiplayer or online
// category. Formats 27-29 (29 keeps key names in a string table).
struct SteamFlags { bool vr = false, online = false; };
static bool OnlineCategory(const std::string &k)
{
    // Multi-player, MMO, Cross-Platform Multiplayer, Online PvP, Online Co-op, PvP
    static const char *ids[] = { "category_1", "category_20", "category_27", "category_36", "category_38", "category_49" };
    for (const char *id : ids) if (k == id) return true;
    return false;
}
static std::map<std::string, SteamFlags> SteamAppFlags(const std::wstring &steam)
{
    std::map<std::string, SteamFlags> out;
    std::ifstream f(fs::path(Join(steam, L"appcache\\appinfo.vdf")), std::ios::binary);
    if (!f) return out;
    std::vector<unsigned char> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    auto u32 = [&](size_t p) { uint32_t v = 0; if (p + 4 <= d.size()) memcpy(&v, &d[p], 4); return v; };
    if (d.size() < 16) return out;
    const uint32_t magic = u32(0);
    if (magic != 0x07564427 && magic != 0x07564428 && magic != 0x07564429) return out;
    const bool v29 = magic == 0x07564429;
    std::vector<std::string> strs;
    size_t p = 8;
    if (v29)
    {
        uint64_t off = 0;
        memcpy(&off, &d[8], 8);
        p = 16;
        if (off + 4 > d.size()) return out;
        size_t q = (size_t)off;
        const uint32_t n = u32(q);
        q += 4;
        for (uint32_t i = 0; i < n && q < d.size(); i++)
        {
            size_t e = q;
            while (e < d.size() && d[e]) e++;
            strs.emplace_back((const char *)&d[q], e - q);
            q = e + 1;
        }
    }
    const size_t head = 4 + 4 + 8 + 20 + 4 + (magic == 0x07564427 ? 0 : 20);   // state, updated, token, sha1, change, binary sha1
    while (p + 8 <= d.size())
    {
        const uint32_t appid = u32(p), size = u32(p + 4);
        if (appid == 0) break;
        const size_t end = p + 8 + (size_t)size;
        if (end > d.size()) break;
        size_t q = p + 8 + head;
        bool vr = false, online = false, ok = true;
        std::vector<std::string> path;
        auto key = [&](std::string &k) {
            if (v29)
            {
                if (q + 4 > end) return false;
                const uint32_t i = u32(q);
                q += 4;
                if (i >= strs.size()) return false;
                k = strs[i];
                return true;
            }
            size_t e = q;
            while (e < end && d[e]) e++;
            if (e >= end) return false;
            k.assign((const char *)&d[q], e - q);
            q = e + 1;
            return true;
        };
        while (ok && q < end)
        {
            const unsigned char t = d[q++];
            if (t == 8 || t == 11)
            {
                if (path.empty()) break;
                path.pop_back();
                continue;
            }
            std::string k;
            if (!key(k)) { ok = false; break; }
            const bool want = path.size() >= 1 && LowerA(path.back()) == "common" && LowerA(k) == "onlyvrsupport";
            const bool cat = path.size() >= 2 && LowerA(path.back()) == "category" && LowerA(path[path.size() - 2]) == "common" &&
                             OnlineCategory(LowerA(k));
            switch (t)
            {
            case 0: path.push_back(k); break;
            case 1:
            {
                size_t e = q;
                while (e < end && d[e]) e++;
                if (e >= end) { ok = false; break; }
                const bool one = std::string((const char *)&d[q], e - q) == "1";
                if (want) vr = one;
                if (cat && one) online = true;
                q = e + 1;
                break;
            }
            case 2: case 3: case 4: case 6:
                if (want) vr = u32(q) == 1;
                if (cat && u32(q) == 1) online = true;
                q += 4;
                break;
            case 7: case 10: q += 8; break;
            case 5:
                while (q + 1 < end && (d[q] || d[q + 1])) q += 2;
                q += 2;
                break;
            default: ok = false; break;
            }
        }
        out[std::to_string(appid)] = { vr, online };
        p = end;
    }
    return out;
}

static std::wstring SteamDir()
{
    std::wstring steam = RegString(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath");
    if (steam.empty()) steam = RegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath");
    for (auto &c : steam) if (c == L'/') c = L'\\';
    return steam;
}

// Online flag for a Steam game, from appinfo.vdf (read once per run; Detect runs on worker threads).
static bool SteamOnline(const std::string &appid)
{
    static std::mutex m;
    static bool loaded = false;
    static std::map<std::string, SteamFlags> flags;
    std::lock_guard<std::mutex> l(m);
    if (!loaded)
    {
        loaded = true;
        const std::wstring steam = SteamDir();
        if (!steam.empty()) flags = SteamAppFlags(steam);
    }
    auto it = flags.find(appid);
    return it != flags.end() && it->second.online;
}

// Anti-cheat in the game's folder or next to its exe (Easy Anti-Cheat, BattlEye and others).
static std::string FindAntiCheat(const std::wstring &root, const std::wstring &exeDir)
{
    std::string found;
    auto look = [&](const std::wstring &dir) {
        if (dir.empty() || !found.empty()) return;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(Join(dir, L"*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return;
        do
        {
            const std::string n = LowerA(U8(fd.cFileName));
            if (n.find("easyanticheat") != std::string::npos || n == "start_protected_game.exe" || n.find("eac_launcher") == 0)
                found = "Easy Anti-Cheat";
            else if (n.find("battleye") != std::string::npos || n.find("beservice") == 0)
                found = "BattlEye";
            else if (n.find("anticheat") != std::string::npos || n.find("anti-cheat") != std::string::npos)
                found = "anti-cheat";
        } while (found.empty() && FindNextFileW(h, &fd));
        FindClose(h);
    };
    look(root);
    if (Lower(exeDir) != Lower(root)) look(exeDir);
    if (found.empty() && !exeDir.empty()) look(DirOf(exeDir));
    return found;
}

// A title with "VR" as a word of its own (Skyrim VR, Fallout 4 VR): the fallback where Steam's cache
// doesn't say (other stores, folders).
static bool VrName(const std::string &name)
{
    for (size_t i = 0; i + 1 < name.size(); i++)
        if (name[i] == 'V' && name[i + 1] == 'R' && (i == 0 || !isalnum((unsigned char)name[i - 1])) &&
            (i + 2 == name.size() || !isalnum((unsigned char)name[i + 2])))
            return true;
    return false;
}

static void FindSteam(std::vector<Game> &out, std::set<std::wstring> &seen)
{
    std::wstring steam = RegString(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath");
    if (steam.empty()) steam = RegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath");
    if (steam.empty()) return;
    for (auto &c : steam) if (c == L'/') c = L'\\';
    std::vector<std::wstring> libs = { steam };
    std::string vdf = ReadText(Join(steam, L"steamapps\\libraryfolders.vdf"));
    for (size_t p = 0; (p = LowerA(vdf).find("\"path\"", p)) != std::string::npos; p += 6)
    {
        std::string rest = vdf.substr(p);
        std::string v = VdfValue(rest, "path");
        if (!v.empty()) libs.push_back(W(v));
    }
    const std::map<std::string, SteamFlags> vrOnly = SteamAppFlags(steam);
    std::set<std::wstring> libSeen;
    for (auto &lib : libs)
    {
        if (!libSeen.insert(Lower(lib)).second) continue;
        std::wstring apps = Join(lib, L"steamapps");
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(Join(apps, L"appmanifest_*.acf").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do
        {
            std::string acf = ReadText(Join(apps, fd.cFileName));
            std::string name = VdfValue(acf, "name"), dir = VdfValue(acf, "installdir");
            std::string ln = LowerA(name);
            if (dir.empty() || ln.find("redistributable") != std::string::npos || ln.find("proton") == 0 ||
                ln.find("steamvr") == 0 || ln.find("steam linux runtime") == 0 || ln.find("wallpaper engine") == 0)
                continue;
            Game *g = AddGame(out, seen, name, "Steam", Join(Join(apps, L"common"), W(dir)));
            if (g)
            {
                g->appid = VdfValue(acf, "appid");
                if (g->appid.empty())
                {
                    std::wstring f = fd.cFileName;   // appmanifest_<id>.acf
                    g->appid = U8(f.substr(12, f.size() - 16));
                }
                auto it = vrOnly.find(g->appid);
                g->vrOnly = it != vrOnly.end() ? it->second.vr : VrName(g->name);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
}

static std::string JsonString(const std::string &json, const std::string &key)
{
    size_t p = json.find("\"" + key + "\"");
    if (p == std::string::npos) return {};
    p = json.find(':', p);
    if (p == std::string::npos) return {};
    p = json.find('"', p);
    if (p == std::string::npos) return {};
    std::string out;
    for (size_t i = p + 1; i < json.size() && json[i] != '"'; i++)
    {
        if (json[i] == '\\' && i + 1 < json.size())
        {
            char c = json[++i];
            out += c == 'n' ? '\n' : c == 't' ? '\t' : c;
        }
        else out += json[i];
    }
    return out;
}

static void FindEpic(std::vector<Game> &out, std::set<std::wstring> &seen)
{
    std::wstring dir = L"C:\\ProgramData\\Epic\\EpicGamesLauncher\\Data\\Manifests";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Join(dir, L"*.item").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do
    {
        std::string j = ReadText(Join(dir, fd.cFileName));
        std::string name = JsonString(j, "DisplayName"), loc = JsonString(j, "InstallLocation");
        if (j.find("\"bIsIncompleteInstall\": true") != std::string::npos) continue;
        if (LowerA(JsonString(j, "AppCategories")).find("engines") != std::string::npos) continue;
        if (Game *g = AddGame(out, seen, name, "Epic", W(loc))) g->vrOnly = VrName(g->name);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static void FindGog(std::vector<Game> &out, std::set<std::wstring> &seen)
{
    const wchar_t *base = L"SOFTWARE\\WOW6432Node\\GOG.com\\Games";
    for (auto &id : RegSubkeys(HKEY_LOCAL_MACHINE, base))
    {
        std::wstring k = std::wstring(base) + L"\\" + id;
        std::wstring name = RegString(HKEY_LOCAL_MACHINE, k.c_str(), L"gameName");
        std::wstring path = RegString(HKEY_LOCAL_MACHINE, k.c_str(), L"path");
        if (RegString(HKEY_LOCAL_MACHINE, k.c_str(), L"dependsOn").size()) continue;   // DLC
        if (Game *g = AddGame(out, seen, U8(name), "GOG", path)) g->vrOnly = VrName(g->name);
    }
}

static void FindXbox(std::vector<Game> &out, std::set<std::wstring> &seen)
{
    DWORD drives = GetLogicalDrives();
    for (int d = 0; d < 26; d++)
    {
        if (!(drives & (1u << d))) continue;
        wchar_t root[] = { (wchar_t)(L'A' + d), L':', L'\\', 0 };
        if (GetDriveTypeW(root) != DRIVE_FIXED) continue;
        std::wstring xb = std::wstring(root) + L"XboxGames";
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(Join(xb, L"*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do
        {
            std::wstring n = fd.cFileName;
            if (n == L"." || n == L".." || !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || Lower(n) == L"gamesave") continue;
            std::wstring c = Join(Join(xb, n), L"Content");
            if (Game *g = AddGame(out, seen, U8(n), "Xbox", DirExists(c) ? c : Join(xb, n))) g->vrOnly = VrName(g->name);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
}

// Battle.net games register an uninstaller entry pointing at Blizzard's uninstaller (Activision's games too).
static void FindBattleNet(std::vector<Game> &out, std::set<std::wstring> &seen, int *count = nullptr)
{
    const wchar_t *base = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall";
    for (HKEY root : { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER })
        for (REGSAM view : { (REGSAM)KEY_WOW64_32KEY, (REGSAM)KEY_WOW64_64KEY })
            for (auto &id : RegSubkeysView(root, base, view))
            {
                const std::wstring k = std::wstring(base) + L"\\" + id;
                const DWORD flag = view == KEY_WOW64_32KEY ? RRF_SUBKEY_WOW6432KEY : RRF_SUBKEY_WOW6464KEY;
                const std::wstring un = Lower(RegString(root, k.c_str(), L"UninstallString", flag));
                if (un.find(L"blizzard uninstaller") == std::wstring::npos && un.find(L"battle.net\\agent") == std::wstring::npos) continue;
                const std::wstring name = RegString(root, k.c_str(), L"DisplayName", flag);
                if (Lower(name) == L"battle.net") continue;
                std::wstring loc = RegString(root, k.c_str(), L"InstallLocation", flag);
                while (!loc.empty() && (loc.back() == L'"' || loc.back() == L' ')) loc.pop_back();
                if (!loc.empty() && loc.front() == L'"') loc.erase(0, 1);
                if (count) { if (DirExists(loc) && seen.insert(Lower(loc)).second) (*count)++; continue; }
                if (Game *g = AddGame(out, seen, U8(name), "Battle.net", loc)) g->vrOnly = VrName(g->name);
            }
}

static bool DirHasExe(const std::wstring &dir)
{
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Join(dir, L"*.exe").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool any = false;
    do { if (!SkipExe(Lower(fd.cFileName))) any = true; } while (!any && FindNextFileW(h, &fd));
    FindClose(h);
    return any;
}

static void FindInFolder(const std::wstring &folder, std::vector<Game> &out, std::set<std::wstring> &seen)
{
    if (!DirExists(folder)) return;
    if (DirHasExe(folder))
    {
        if (Game *g = AddGame(out, seen, U8(NameOf(folder)), "Folder", folder)) g->vrOnly = VrName(g->name);
        return;
    }
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Join(folder, L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do
    {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L".." || !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        std::wstring l = Lower(n);
        if (l == L"steamapps" || l == L"$recycle.bin" || l == L"system volume information") continue;
        if (Game *g = AddGame(out, seen, U8(n), "Folder", Join(folder, n))) g->vrOnly = VrName(g->name);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

ScanOptions LoadScanOptions()
{
    ScanOptions o;
    auto get = [](const wchar_t *k) { return GetPrivateProfileIntW(L"Libraries", k, 1, SettingsPath().c_str()) != 0; };
    o.steam = get(L"Steam"); o.epic = get(L"Epic"); o.gog = get(L"GOG"); o.xbox = get(L"Xbox");
    o.bnet = get(L"BattleNet"); o.skipVr = get(L"SkipVR");
    o.folders = LoadFolders();
    return o;
}

void SaveScanOptions(const ScanOptions &o)
{
    auto put = [](const wchar_t *k, bool v) { WritePrivateProfileStringW(L"Libraries", k, v ? L"1" : L"0", SettingsPath().c_str()); };
    put(L"Steam", o.steam); put(L"Epic", o.epic); put(L"GOG", o.gog); put(L"Xbox", o.xbox);
    put(L"BattleNet", o.bnet); put(L"SkipVR", o.skipVr);
    SaveFolders(o.folders);
}

LibraryInfo FindLibraries()
{
    LibraryInfo li;
    std::wstring steam = RegString(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath");
    if (steam.empty()) steam = RegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath");
    for (auto &c : steam) if (c == L'/') c = L'\\';
    if (!steam.empty() && DirExists(steam))
    {
        std::string vdf = ReadText(Join(steam, L"steamapps\\libraryfolders.vdf"));
        int libs = 0;
        std::set<std::string> libSeen;
        li.steamLibs.push_back(U8(steam));
        libSeen.insert(LowerA(U8(steam)));
        for (size_t p = 0; (p = LowerA(vdf).find("\"path\"", p)) != std::string::npos; p += 6)
        {
            libs++;
            std::string v = VdfValue(vdf.substr(p), "path");
            for (auto &ch : v) if (ch == '/') ch = '\\';
            if (!v.empty() && libSeen.insert(LowerA(v)).second) li.steamLibs.push_back(v);
        }
        li.steam = true;
        li.steamText = U8(steam) + (libs > 1 ? " and " + std::to_string(libs - 1) + " more librar" + (libs > 2 ? "ies" : "y") : "");
    }
    else li.steamText = "not installed";
    {
        int n = 0;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(L"C:\\ProgramData\\Epic\\EpicGamesLauncher\\Data\\Manifests\\*.item", &fd);
        if (h != INVALID_HANDLE_VALUE) { do n++; while (FindNextFileW(h, &fd)); FindClose(h); }
        li.epic = n > 0;
        li.epicText = n ? std::to_string(n) + " installed item" + (n > 1 ? "s" : "") : "no installed games found";
    }
    {
        size_t n = RegSubkeys(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\GOG.com\\Games").size();
        li.gog = n > 0;
        li.gogText = n ? std::to_string(n) + " game" + (n > 1 ? "s" : "") + " registered" : "no installed games found";
    }
    {
        std::string drives;
        DWORD mask = GetLogicalDrives();
        for (int d = 0; d < 26; d++)
        {
            if (!(mask & (1u << d))) continue;
            wchar_t root[] = { (wchar_t)(L'A' + d), L':', L'\\', 0 };
            if (GetDriveTypeW(root) == DRIVE_FIXED && DirExists(std::wstring(root) + L"XboxGames"))
                drives += (drives.empty() ? "" : ", ") + std::string(1, (char)('A' + d)) + ":";
        }
        li.xbox = !drives.empty();
        li.xboxText = drives.empty() ? "no XboxGames folder found" : "XboxGames on " + drives;
    }
    {
        std::vector<Game> none;
        std::set<std::wstring> seen;
        int n = 0;
        FindBattleNet(none, seen, &n);
        li.bnet = n > 0;
        li.bnetText = n ? std::to_string(n) + " game" + (n > 1 ? "s" : "") + " installed" : "no installed games found";
    }
    return li;
}

std::vector<Game> FindGames(const ScanOptions &opt, const std::function<void(const std::string &)> &progress, int *vrSkipped)
{
    std::vector<Game> out;
    out.reserve(4096);   // AddGame hands out pointers into the vector
    std::set<std::wstring> seen;
    if (progress) progress("Reading game libraries...");
    if (opt.steam) FindSteam(out, seen);
    if (opt.epic) FindEpic(out, seen);
    if (opt.gog) FindGog(out, seen);
    if (opt.xbox) FindXbox(out, seen);
    if (opt.bnet) FindBattleNet(out, seen);
    for (auto &f : opt.folders) FindInFolder(f, out, seen);
    if (Exists(MotionTestExe())) AddGame(out, seen, "BFI Motion Test", "Tool", MotionTestDir());
    if (Exists(TestGameExe())) AddGame(out, seen, "BFI Test Game", "Tool", TestGameDir());
    if (opt.skipVr)
    {
        const size_t before = out.size();
        out.erase(std::remove_if(out.begin(), out.end(), [](const Game &g) { return g.vrOnly; }), out.end());
        if (vrSkipped) *vrSkipped = (int)(before - out.size());
    }
    int i = 0;
    for (auto &g : out)
    {
        if (progress) progress("Reading " + g.name + " (" + std::to_string(++i) + " of " + std::to_string(out.size()) + ")");
        std::vector<std::wstring> exes;
        CollectExes(g.root, 0, exes);
        g.exes = RankExes(exes, g.name, g.root);
        SkipLauncher(g.exes);
        std::wstring ov = LoadExeOverride(g.root);
        if (!ov.empty() && Exists(ov)) { g.exe = ov; g.exeOverride = true; }
        else if (!g.exes.empty()) g.exe = g.exes[0];
        Detect(g);
    }
    SaveCache();
    // folders without a game executable (tools, redistributables, empty installs) can't be acted on
    out.erase(std::remove_if(out.begin(), out.end(), [](const Game &g) { return g.exe.empty(); }), out.end());
    std::sort(out.begin(), out.end(), [](const Game &a, const Game &b) { return LowerA(a.name) < LowerA(b.name); });
    return out;
}

static std::wstring ListPath() { return Join(DataDir(), L"games.txt"); }

void SaveGameList(const std::vector<Game> &games)
{
    std::ofstream o{fs::path(ListPath()), std::ios::trunc | std::ios::binary};
    for (auto &g : games)
    {
        o << g.store << '\t' << g.appid << '\t' << g.name << '\t' << U8(g.root) << '\t';
        for (size_t k = 0; k < g.exes.size(); k++) o << (k ? "|" : "") << U8(g.exes[k]);
        o << '\n';
    }
}

bool LoadGameList(std::vector<Game> &games)
{
    std::ifstream in{fs::path(ListPath())};
    if (!in) return false;
    games.clear();
    std::string line;
    while (std::getline(in, line))
    {
        std::vector<std::string> c;
        size_t a = 0, b;
        while ((b = line.find('\t', a)) != std::string::npos) { c.push_back(line.substr(a, b - a)); a = b + 1; }
        c.push_back(line.substr(a));
        if (c.size() < 5) continue;
        Game g;
        g.store = c[0]; g.appid = c[1]; g.name = c[2]; g.root = W(c[3]);
        for (size_t p = 0, q; p < c[4].size(); p = q + 1)
        {
            q = c[4].find('|', p);
            if (q == std::string::npos) q = c[4].size();
            std::wstring e = W(c[4].substr(p, q - p));
            if (Exists(e)) g.exes.push_back(e);
        }
        if (!DirExists(g.root) || g.exes.empty()) continue;   // uninstalled since
        SkipLauncher(g.exes);                                 // (lists from before 1.3.28)
        std::wstring ov = LoadExeOverride(g.root);
        if (!ov.empty() && Exists(ov)) { g.exe = ov; g.exeOverride = true; }
        else g.exe = g.exes[0];
        games.push_back(g);
    }
    return true;
}

void DetectAll(std::vector<Game> &games, const std::function<void(const std::string &)> &progress)
{
    int i = 0;
    for (auto &g : games)
    {
        if (progress && (++i % 10) == 0) progress("Checking games (" + std::to_string(i) + " of " + std::to_string(games.size()) + ")");
        Detect(g);
    }
    SaveCache();
}

bool IsElevated()
{
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    TOKEN_ELEVATION e{};
    DWORD n = 0;
    const bool ok = GetTokenInformation(tok, TokenElevation, &e, sizeof(e), &n) && e.TokenIsElevated;
    CloseHandle(tok);
    return ok;
}

// ---------------------------------------------------------------- Realtime GPU priority
// The presenter's GPU queue runs at "global realtime" priority only in a process whose token holds
// SeIncreaseBasePriorityPrivilege ("Increase scheduling priority"). Games normally run without it.
static const wchar_t kIncBasePrio[] = L"SeIncreaseBasePriorityPrivilege";

PrioState RealtimeGpuPriorityState()
{
    PrioState st;
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return st;
    LUID want{};
    LookupPrivilegeValueW(nullptr, kIncBasePrio, &want);
    DWORD n = 0;
    GetTokenInformation(tok, TokenPrivileges, nullptr, 0, &n);
    std::vector<BYTE> buf(n ? n : 1);
    if (n && GetTokenInformation(tok, TokenPrivileges, buf.data(), n, &n))
    {
        auto *tp = (TOKEN_PRIVILEGES *)buf.data();
        for (DWORD i = 0; i < tp->PrivilegeCount; i++)
            if (tp->Privileges[i].Luid.LowPart == want.LowPart && tp->Privileges[i].Luid.HighPart == want.HighPart) st.held = true;
    }
    TOKEN_STATISTICS ts{};
    if (GetTokenInformation(tok, TokenStatistics, &ts, sizeof(ts), &n))
        st.logon = ((unsigned long long)(unsigned)ts.AuthenticationId.HighPart << 32) | ts.AuthenticationId.LowPart;
    // the user's SID, as text (the elevated helper grants the right to it, not to the administrator account)
    GetTokenInformation(tok, TokenUser, nullptr, 0, &n);
    std::vector<BYTE> ub(n ? n : 1);
    if (n && GetTokenInformation(tok, TokenUser, ub.data(), n, &n))
    {
        wchar_t *s = nullptr;
        if (ConvertSidToStringSidW(((TOKEN_USER *)ub.data())->User.Sid, &s)) { st.sid = s; LocalFree(s); }
    }
    CloseHandle(tok);
    return st;
}

// Run elevated: adds (or, with remove, takes away) "Increase scheduling priority" for the account with this SID. "" = done.
std::string GrantRealtimeGpuPriority(const std::wstring &sid, bool remove)
{
    PSID psid = nullptr;
    if (!ConvertStringSidToSidW(sid.c_str(), &psid)) return "Unknown account.";
    LSA_OBJECT_ATTRIBUTES oa{};
    LSA_HANDLE pol = nullptr;
    NTSTATUS r = LsaOpenPolicy(nullptr, &oa, POLICY_CREATE_ACCOUNT | POLICY_LOOKUP_NAMES, &pol);
    std::string err;
    if (r != 0) err = "Couldn't open the local security policy (error " + std::to_string(LsaNtStatusToWinError(r)) + ").";
    else
    {
        LSA_UNICODE_STRING right;
        right.Buffer = (PWSTR)kIncBasePrio;
        right.Length = (USHORT)(wcslen(kIncBasePrio) * sizeof(wchar_t));
        right.MaximumLength = right.Length + sizeof(wchar_t);
        r = remove ? LsaRemoveAccountRights(pol, psid, FALSE, &right, 1) : LsaAddAccountRights(pol, psid, &right, 1);
        const DWORD we = LsaNtStatusToWinError(r);
        if (r != 0 && !(remove && we == ERROR_FILE_NOT_FOUND))     // removing a right the account doesn't have: done
            err = std::string(remove ? "Couldn't remove the right" : "Couldn't add the right") + " (error " + std::to_string(we) + ").";
        LsaClose(pol);
    }
    LocalFree(psid);
    return err;
}

static bool RegDword(HKEY root, const wchar_t *sub, const wchar_t *val, DWORD &out)
{
    DWORD sz = sizeof(out);
    return RegGetValueW(root, sub, val, RRF_RT_REG_DWORD, nullptr, &out, &sz) == ERROR_SUCCESS;
}

// Windows' compatibility setting "Run this program as an administrator" for an exe.
bool ExeRunsAsAdmin(const std::wstring &exe)
{
    if (exe.empty()) return false;
    for (HKEY root : { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE })
    {
        const std::wstring v = RegString(root, L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers", exe.c_str());
        if (Lower(v).find(L"runasadmin") != std::wstring::npos) return true;
    }
    return false;
}

// Signs that games on this PC run elevated, where the Vulkan loader ignores per-user layers.
static std::string ElevatedWhy()
{
    DWORD lua = 1;
    if (RegDword(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System", L"EnableLUA", lua) && lua == 0)
        return "User Account Control is turned off, so programs run as administrator";
    std::wstring steamExe = RegString(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamExe");
    for (auto &c : steamExe) if (c == L'/') c = L'\\';
    if (!steamExe.empty())
    {
        // The compatibility key is the exe's path as Windows spells it; try both spellings of the drive letter.
        std::wstring alt = steamExe;
        if (!alt.empty()) alt[0] = (wchar_t)(iswlower(alt[0]) ? towupper(alt[0]) : towlower(alt[0]));
        if (ExeRunsAsAdmin(steamExe) || ExeRunsAsAdmin(alt)) return "Steam is set to run as administrator, so its games do too";
    }
    if (IsElevated()) return "the Manager itself runs as administrator, so games may too";
    return {};
}

VulkanLayerState DetectVulkanLayer()
{
    VulkanLayerState s;
    // The loader lists machine-wide layers first, then per-user ones; earlier = nearer the game.
    int idx = 0, ourIdx = -1, reshadeIdx = -1;
    for (HKEY root : { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER })
        for (auto &v : RegValueNames(root, L"SOFTWARE\\Khronos\\Vulkan\\ImplicitLayers"))
        {
            idx++;
            const std::wstring l = Lower(v);
            if (l.find(L"vklayer_bfi_presenter.json") != std::wstring::npos && Exists(v))
            {
                const std::wstring dll = Join(DirOf(v), L"BFIPresenterVK.dll");
                if (!Exists(dll)) continue;
                (root == HKEY_LOCAL_MACHINE ? s.machine : s.user) = true;
                if (ourIdx < 0) ourIdx = idx;
                if (!s.installed || root == HKEY_CURRENT_USER) { s.dir = DirOf(v); s.version = BfiVersionOf(dll, true); }
                s.installed = true;
            }
            else if (l.find(L"reshade") != std::wstring::npos && Exists(v))
            {
                s.reshadeLayer = true;
                if (reshadeIdx < 0) reshadeIdx = idx;
                std::wstring dll = Join(DirOf(v), L"ReShade64.dll");
                if (Exists(dll)) s.reshadeVersion = ShortVersion(ReadDllInfo(dll).version);
            }
        }
    s.reshadeAfter = ourIdx >= 0 && reshadeIdx > ourIdx;
    s.elevatedWhy = ElevatedWhy();
    return s;
}

// ------------------------------------------------------------------ sources

static std::wstring FindFileUnder(const std::wstring &dir, const wchar_t *name, int depth)
{
    if (Exists(Join(dir, name))) return dir;
    if (depth <= 0) return {};
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Join(dir, L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return {};
    std::wstring found;
    do
    {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L".." || !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        found = FindFileUnder(Join(dir, n), name, depth - 1);
    } while (found.empty() && FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

Source SourceFromFolder(const std::wstring &dir)
{
    Source s;
    s.dxDir = FindFileUnder(dir, L"BFIPresenter.addon64", 2);
    if (s.dxDir.empty()) s.dxDir = FindFileUnder(dir, L"BFIPresenter.addon32", 2);
    s.vkDir = FindFileUnder(dir, L"BFIPresenterVK.dll", 2);
    if (!s.dxDir.empty())
    {
        std::wstring a = Join(s.dxDir, L"BFIPresenter.addon64");
        if (!Exists(a)) a = Join(s.dxDir, L"BFIPresenter.addon32");
        s.dxVersion = BfiVersionOf(a, false);
    }
    if (!s.vkDir.empty())
    {
        // The layer needs its manifests too; a folder with only the DLL (a hand-made test folder) can still
        // serve the DX add-on, but not a Vulkan layer install.
        std::string missing;
        for (auto n : { L"BFIPresenterVK.dll", L"BFIPresenterVK32.dll", L"VkLayer_BFI_presenter.json",
                        L"VkLayer_BFI_presenter32.json", L"BFIPresenter.ini" })
            if (!Exists(Join(s.vkDir, n))) missing += (missing.empty() ? "" : ", ") + U8(n);
        if (missing.empty()) s.vkVersion = BfiVersionOf(Join(s.vkDir, L"BFIPresenterVK.dll"), true);
        else { s.vkMissing = missing; s.vkDir.clear(); }
    }
    std::wstring shDir = FindFileUnder(dir, kShaderFile, 2);
    if (!shDir.empty()) { s.shaderFile = Join(shDir, kShaderFile); s.shaderVersion = ShaderVersionOf(s.shaderFile); }
    UseBundledShader(s);
    s.label = U8(dir);
    return s;
}

// ------------------------------------------------------------------ backups and log

std::wstring BackupDir() { std::wstring d = Join(DataDir(), L"backups"); CreateDirectoryW(d.c_str(), nullptr); return d; }
std::wstring LogPath() { return Join(DataDir(), L"manager_log.csv"); }

static std::string Now(bool forFile)
{
    time_t t = time(nullptr);
    tm lt{};
    localtime_s(&lt, &t);
    char b[32];
    strftime(b, 32, forFile ? "%Y%m%d-%H%M%S" : "%Y-%m-%d %H:%M:%S", &lt);
    return b;
}

static void Log(const std::string &action, const std::string &game, const std::wstring &file,
                const std::string &oldV, const std::string &newV)
{
    bool fresh = !Exists(LogPath());
    std::ofstream o(fs::path(LogPath()), std::ios::app | std::ios::binary);
    if (fresh) o << "time,action,game,file,old_version,new_version\r\n";
    auto q = [](std::string s) { std::string r = "\""; for (char c : s) { if (c == '"') r += '"'; r += c; } return r + "\""; };
    o << Now(false) << "," << action << "," << q(game) << "," << q(U8(file)) << "," << q(oldV) << "," << q(newV) << "\r\n";
}

static std::wstring GameBackupRoot(const Game &g)
{
    std::wstring safe;
    for (wchar_t c : W(g.name)) safe += (iswalnum(c) ? c : L'_');
    if (safe.size() > 40) safe.resize(40);
    std::wstring d = Join(BackupDir(), safe + L"_" + PathKey(g.root).substr(0, 8));
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}

std::atomic<unsigned> g_backupGen{1};         // changes with every backup made or deleted (the window counts them again)
// How many changes back each game can be undone (BackupsToKeep in manager.ini; 0 = all are kept).
int BackupsToKeep() { return std::max(0, std::min(100, _wtoi(LoadSetting(L"BackupsToKeep", L"3").c_str()))); }

static std::vector<std::wstring> SubDirs(const std::wstring &d)
{
    std::vector<std::wstring> v;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Join(d, L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return v;
    do
    {
        const std::wstring n = fd.cFileName;
        if (n != L"." && n != L".." && (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            v.push_back(n);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(v.begin(), v.end());
    return v;
}
// The files of one backup (it has no folders inside), then its folder. Returns the bytes freed.
static unsigned long long DeleteBackup(const std::wstring &dir)
{
    unsigned long long freed = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Join(dir, L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    std::vector<std::pair<std::wstring, unsigned long long>> f;
    do if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
           f.push_back({ fd.cFileName, ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow });
    while (FindNextFileW(h, &fd));
    FindClose(h);
    // the list last: a backup only partly deleted (a file in use) still has it and is tried again next time
    std::stable_sort(f.begin(), f.end(), [](auto &a, auto &b) { return (a.first == L"manifest.txt") < (b.first == L"manifest.txt"); });
    for (auto &e : f)
    {
        const std::wstring p = Join(dir, e.first);
        SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
        if (!DeleteFileW(p.c_str())) return freed;
        freed += e.second;
    }
    RemoveDirectoryW(dir.c_str());
    return freed;
}
// One game's backups are folders named by date and time, each with a manifest.txt: only those are touched. The order is
// LastTxn's (the one Undo last change takes is the last). keep 0 = nothing is deleted.
static unsigned long long PruneBackups(const std::wstring &root, int keep)
{
    if (keep <= 0) return 0;
    std::vector<std::wstring> b;
    for (auto &n : SubDirs(root)) if (Exists(Join(Join(root, n), L"manifest.txt"))) b.push_back(n);
    unsigned long long freed = 0;
    for (size_t i = 0; i + (size_t)keep < b.size(); i++) freed += DeleteBackup(Join(root, b[i]));
    return freed;
}
BackupTotals CountBackups(int keep)
{
    BackupTotals t;
    for (auto &g : SubDirs(BackupDir()))
    {
        const std::wstring root = Join(BackupDir(), g);
        std::vector<unsigned long long> sizes;
        for (auto &n : SubDirs(root))
        {
            const std::wstring d = Join(root, n);
            if (!Exists(Join(d, L"manifest.txt"))) continue;
            unsigned long long sz = 0;
            WIN32_FIND_DATAW fd;
            HANDLE h = FindFirstFileW(Join(d, L"*").c_str(), &fd);
            if (h != INVALID_HANDLE_VALUE)
            {
                do if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) sz += ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
                while (FindNextFileW(h, &fd));
                FindClose(h);
            }
            sizes.push_back(sz);
        }
        t.count += (int)sizes.size();
        for (size_t i = 0; i < sizes.size(); i++)
        {
            t.bytes += sizes[i];
            if (keep > 0 && i + (size_t)keep < sizes.size()) { t.oldCount++; t.oldBytes += sizes[i]; }
        }
    }
    return t;
}
unsigned long long DeleteOldBackups(int keep)
{
    unsigned long long freed = 0;
    for (auto &g : SubDirs(BackupDir())) freed += PruneBackups(Join(BackupDir(), g), keep);
    g_backupGen++;
    return freed;
}
unsigned long long DeleteAllBackups()
{
    unsigned long long freed = 0;
    for (auto &g : SubDirs(BackupDir()))
    {
        const std::wstring root = Join(BackupDir(), g);
        for (auto &n : SubDirs(root)) if (Exists(Join(Join(root, n), L"manifest.txt"))) freed += DeleteBackup(Join(root, n));
        RemoveDirectoryW(root.c_str());                      // only when empty
    }
    g_backupGen++;
    return freed;
}

// One "transaction" per action: every file it touches is listed in manifest.txt
// (destination \t backup copy, or \t* when the file didn't exist before).
struct Txn {
    std::wstring dir, root;
    std::ofstream manifest;
    int n = 0, entries = 0;                                 // files copied; files listed
    explicit Txn(const Game &g)
    {
        root = GameBackupRoot(g);
        // always after the newest one by name, also within the same second or with the clock set back (summer time): the
        // names are the order Undo last change and the number of backups kept go by
        std::wstring name = W(Now(true)), last;
        for (auto &d : SubDirs(root)) if (Exists(Join(Join(root, d), L"manifest.txt")) && d > last) last = d;
        if (name <= last) name = last + L"_1";
        dir = Join(root, name);
        CreateDirectoryW(dir.c_str(), nullptr);
        manifest.open(fs::path(Join(dir, L"manifest.txt")), std::ios::binary);
    }
    // call before changing or deleting dest
    bool Keep(const std::wstring &dest)
    {
        entries++;
        if (Exists(dest))
        {
            std::wstring b = Join(dir, std::to_wstring(n++) + L"_" + NameOf(dest));
            if (!CopyFileW(dest.c_str(), b.c_str(), FALSE)) return false;
            manifest << U8(dest) << '\t' << U8(b) << '\n';
        }
        else manifest << U8(dest) << "\t*\n";
        manifest.flush();
        return true;
    }
    // ok: the action went through -- then this game's oldest backups beyond the number kept go. A failed action never pushes
    // a good backup out, and one that failed at its first file (the game is running) changed nothing: its backup goes.
    void Finish(bool ok)
    {
        manifest.close();
        g_backupGen++;
        if (!ok && entries <= 1) { DeleteBackup(dir); return; }
        if (n == 0)
        {
            // nothing to put back but new files: still keep it so Revert can delete them
            std::ifstream in{fs::path(Join(dir, L"manifest.txt"))};
            if (in.peek() == EOF) { in.close(); DeleteFileW(Join(dir, L"manifest.txt").c_str()); RemoveDirectoryW(dir.c_str()); return; }
        }
        if (ok) PruneBackups(root, BackupsToKeep());
    }
};

static std::string LastError(const char *what, const std::wstring &p)
{
    DWORD e = GetLastError();
    wchar_t *m = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, e, 0, (wchar_t *)&m, 0, nullptr);
    std::string msg = m ? Trim(U8(m)) : std::to_string(e);
    if (m) LocalFree(m);
    std::string extra = (e == ERROR_SHARING_VIOLATION || e == ERROR_ACCESS_DENIED) ? " Close the game and try again." : "";
    return std::string(what) + " " + U8(p) + ": " + msg + extra;
}

static std::string CopyIn(Txn &t, const std::wstring &src, const std::wstring &dest)
{
    if (!Exists(src)) return "Missing in the release: " + U8(src);
    if (Exists(dest) && SameContent(src, dest)) return {};
    if (!t.Keep(dest)) return LastError("Couldn't back up", dest);
    if (!CopyFileW(src.c_str(), dest.c_str(), FALSE)) return LastError("Couldn't copy to", dest);
    return {};
}

static std::string DeleteKept(Txn &t, const std::wstring &dest)
{
    if (!Exists(dest)) return {};
    if (!t.Keep(dest)) return LastError("Couldn't back up", dest);
    if (!DeleteFileW(dest.c_str())) return LastError("Couldn't delete", dest);
    return {};
}

// Takes the shader out of the game (file and preset entry), as part of transaction t.
static std::string RemoveShader(Txn &t, Game &g)
{
    std::string err;
    if (!g.presetPath.empty() && Exists(g.presetPath) && PresetHasShader(g.presetPath))
    {
        if (!t.Keep(g.presetPath)) return LastError("Couldn't back up", g.presetPath);
        if (!PresetSetShader(g.presetPath, false)) return LastError("Couldn't write", g.presetPath);
    }
    if (!g.shaderPath.empty()) err = DeleteKept(t, g.shaderPath);
    return err;
}

static void MakeDirs(const std::wstring &d)
{
    std::error_code ec;
    fs::create_directories(fs::path(d), ec);
}

std::string InstallOrUpdate(Game &g, const Source &src)
{
    std::string err;
    if (g.route == Route::Shader)
    {
        if (src.shaderFile.empty()) return "The selected release has no BFI shader (it comes with releases from 1.0.5 on).";
        if (!g.reshade) return "Install ReShade for this game first.";
        if (g.shaderDir.empty()) DetectShader(g);
        std::string oldV = g.shaderVersion;
        Txn t(g);
        MakeDirs(g.shaderDir);
        std::wstring dest = Join(g.shaderDir, kShaderFile);
        err = CopyIn(t, src.shaderFile, dest);
        if (err.empty() && !PresetHasShader(g.presetPath))
        {
            if (!t.Keep(g.presetPath)) err = LastError("Couldn't back up", g.presetPath);
            else if (!PresetSetShader(g.presetPath, true)) err = LastError("Couldn't write", g.presetPath);
        }
        // never both: the add-on would strobe the shader's strobe
        if (!g.addonPath.empty())
            for (auto n : { L"BFIPresenter.addon64", L"BFIPresenter.addon32", L"BFIPresenter.addon" })
                if (err.empty()) err = DeleteKept(t, Join(DirOf(g.addonPath), n));
        t.Finish(err.empty());
        if (err.empty()) Log(oldV.empty() ? "install shader" : "update shader", g.name, dest, oldV, src.shaderVersion);
    }
    else if (g.route == Route::Addon64 || g.route == Route::Addon32)
    {
        if (src.dxDir.empty()) return "The selected release has no DX add-on.";
        if (!g.reshade) return "Install ReShade (with full add-on support) for this game first.";
        bool is64 = g.route == Route::Addon64;
        std::wstring dir = g.addonPath.empty() ? DirOf(g.reshadeDll.path) : DirOf(g.addonPath);
        std::wstring name = is64 ? L"BFIPresenter.addon64" : L"BFIPresenter.addon32";
        std::wstring other = Join(dir, is64 ? L"BFIPresenter.addon32" : L"BFIPresenter.addon64");
        std::string oldV = g.addonVersion;
        Txn t(g);
        err = CopyIn(t, Join(src.dxDir, name), Join(dir, name));
        if (err.empty()) err = DeleteKept(t, other);
        if (err.empty()) err = DeleteKept(t, Join(dir, L"BFIPresenter.addon"));
        if (err.empty()) err = RemoveShader(t, g);
        t.Finish(err.empty());
        if (err.empty()) Log(oldV.empty() ? "install" : "update", g.name, Join(dir, name), oldV, src.dxVersion);
        // Games the tested list says never resize their swap chain on their own: BFI starts only with PresenterResize.
        // Set once; a value the user chose (0, 1 or 2) is left alone. 2 where the list says so: the game recreates its
        // swap chain after starting and doesn't resize that one either (Onimusha).
        // 1 becomes 2 where the list now says 2 (Pragmata): 2 only adds the recreated swap chain to what 1 does.
        if (err.empty() && g.selfResizeRecommended && (g.selfResize < 0 || (g.selfResize == 1 && g.selfResizeValue == 2)))
        {
            const std::wstring ini = Join(dir, L"BFIPresenter.ini");
            const wchar_t *v = g.selfResizeValue == 2 ? L"2" : L"1";
            if (WritePrivateProfileStringW(L"BFI", L"PresenterResize", v, ini.c_str()))
                Log(g.selfResizeValue == 2 ? "PresenterResize=2 (tested list)" : "PresenterResize=1 (tested list)", g.name, ini, "", "");
        }
    }
    else if (g.route == Route::Vulkan)
    {
        if (src.vkDir.empty()) return "The selected release has no Vulkan layer.";
        VulkanLayerState vs = DetectVulkanLayer();
        if (!vs.installed || CompareVersions(vs.version, src.vkVersion) < 0)
        {
            err = InstallVulkanLayer(src);
            if (!err.empty()) return err;
        }
        if (!g.ini)
        {
            Txn t(g);
            std::wstring dest = Join(g.remixDir.empty() ? DirOf(g.exe) : g.remixDir, L"BFIPresenter.ini");
            err = CopyIn(t, Join(src.vkDir, L"BFIPresenter.ini"), dest);
            t.Finish(err.empty());
            if (err.empty()) Log("install", g.name, dest, "", src.vkVersion);
        }
    }
    else return "Nothing to install: the game's route is " + std::string(RouteText(g.route)) + ".";
    Detect(g);
    return err;
}

std::string Remove(Game &g, bool alsoIni)
{
    Txn t(g);
    std::string err;
    std::string oldV = g.addonVersion;
    if (!g.addonPath.empty())
    {
        std::wstring dir = DirOf(g.addonPath);
        for (auto n : { L"BFIPresenter.addon64", L"BFIPresenter.addon32", L"BFIPresenter.addon" })
            if (err.empty()) err = DeleteKept(t, Join(dir, n));
    }
    if (err.empty() && g.ini && (alsoIni || g.route == Route::Vulkan)) err = DeleteKept(t, g.iniPath);
    std::wstring shader = g.shaderPath;
    if (err.empty()) err = RemoveShader(t, g);
    t.Finish(err.empty());
    if (err.empty()) Log("remove", g.name, !g.addonPath.empty() ? g.addonPath : !shader.empty() ? shader : g.iniPath, oldV, "");
    Detect(g);
    return err;
}

static std::wstring LastTxn(const Game &g)
{
    std::wstring root = GameBackupRoot(g), best;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Join(root, L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return {};
    do
    {
        std::wstring n = fd.cFileName;
        if (n != L"." && n != L".." && (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
            Exists(Join(Join(root, n), L"manifest.txt")) && n > best)
            best = n;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return best.empty() ? best : Join(root, best);
}

bool CanRevert(const Game &g) { return !LastTxn(g).empty(); }

std::string Revert(Game &g)
{
    std::wstring dir = LastTxn(g);
    if (dir.empty()) return "Nothing to revert for this game.";
    std::ifstream in{fs::path(Join(dir, L"manifest.txt"))};
    std::vector<std::pair<std::wstring, std::wstring>> items;
    std::string line8;
    while (std::getline(in, line8))
    {
        std::wstring line = W(line8);
        size_t t = line.find(L'\t');
        if (t != std::wstring::npos) items.push_back({ line.substr(0, t), line.substr(t + 1) });
    }
    in.close();
    std::string oldV = g.addonVersion;
    for (auto it = items.rbegin(); it != items.rend(); ++it)
    {
        if (it->second == L"*")
        {
            if (Exists(it->first) && !DeleteFileW(it->first.c_str())) return LastError("Couldn't delete", it->first);
        }
        else if (!CopyFileW(it->second.c_str(), it->first.c_str(), FALSE)) return LastError("Couldn't restore", it->first);
    }
    // done: drop this backup so the next Revert steps back one more
    for (auto &i : items) if (i.second != L"*") DeleteFileW(i.second.c_str());
    DeleteFileW(Join(dir, L"manifest.txt").c_str());
    RemoveDirectoryW(dir.c_str());
    g_backupGen++;
    Detect(g);
    Log("revert", g.name, items.empty() ? L"" : items[0].first, oldV, g.addonVersion);
    return {};
}

// ------------------------------------------------------------------ Vulkan layer

static const wchar_t *kVkKey = L"SOFTWARE\\Khronos\\Vulkan\\ImplicitLayers";

std::string SetPresenterResize(Game &g, bool on)
{
    if (g.route != Route::Addon64 && g.route != Route::Addon32) return "Only for the DX add-on.";
    std::wstring dir = !g.addonPath.empty() ? DirOf(g.addonPath) : g.reshade ? DirOf(g.reshadeDll.path) : DirOf(g.exe);
    std::wstring ini = g.ini ? g.iniPath : Join(dir, L"BFIPresenter.ini");
    // on: 1, or 2 where the tested list says the game also recreates its swap chain
    const bool two = on && g.selfResizeRecommended && g.selfResizeValue == 2;
    if (!WritePrivateProfileStringW(L"BFI", L"PresenterResize", !on ? L"0" : two ? L"2" : L"1", ini.c_str()))
        return LastError("Couldn't write", ini);
    Log(!on ? "PresenterResize=0" : two ? "PresenterResize=2" : "PresenterResize=1", g.name, ini, "", "");
    return {};
}

std::string InstallVulkanLayer(const Source &src)
{
    if (src.vkDir.empty()) return "The selected release has no Vulkan layer.";
    std::wstring dest = Join(DataDir(), L"Vulkan");
    CreateDirectoryW(dest.c_str(), nullptr);
    Game pseudo;
    pseudo.name = "Vulkan layer";
    pseudo.root = dest;
    std::string oldV = DetectVulkanLayer().version;
    Txn t(pseudo);
    std::string err;
    for (auto n : { L"BFIPresenterVK.dll", L"BFIPresenterVK32.dll", L"VkLayer_BFI_presenter.json", L"VkLayer_BFI_presenter32.json" })
        if (err.empty()) err = CopyIn(t, Join(src.vkDir, n), Join(dest, n));
    t.Finish(err.empty());
    if (!err.empty()) return err;
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kVkKey, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &k, nullptr) != ERROR_SUCCESS)
        return "Couldn't open the Vulkan layer registry key.";
    // delete and add again so the layer is listed last, after ReShade (closer to the driver)
    for (auto n : { L"VkLayer_BFI_presenter.json", L"VkLayer_BFI_presenter32.json" })
    {
        std::wstring v = Join(dest, n);
        RegDeleteValueW(k, v.c_str());
        DWORD zero = 0;
        RegSetValueExW(k, v.c_str(), 0, REG_DWORD, (const BYTE *)&zero, sizeof(zero));
    }
    RegCloseKey(k);
    // Running as administrator (User Account Control off, or started that way): register for all
    // users too, so games run as administrator load it as well.
    if (IsElevated()) RegisterVulkanLayerMachine(true, dest);
    Log(oldV.empty() ? "install" : "update", "Vulkan layer", Join(dest, L"BFIPresenterVK.dll"), oldV, src.vkVersion);
    return {};
}

std::string RegisterVulkanLayerMachine(bool add, const std::wstring &dir)
{
    HKEY k;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kVkKey, 0, nullptr, 0, KEY_READ | KEY_WRITE | KEY_WOW64_64KEY, nullptr, &k, nullptr) != ERROR_SUCCESS)
        return "Couldn't open the all-users Vulkan layer registry key (needs administrator rights).";
    // Ours removed (any folder), then added again so it is listed last, after ReShade.
    for (auto &v : RegValueNames(HKEY_LOCAL_MACHINE, kVkKey))
        if (Lower(v).find(L"vklayer_bfi_presenter") != std::wstring::npos) RegDeleteValueW(k, v.c_str());
    if (add)
        for (auto n : { L"VkLayer_BFI_presenter.json", L"VkLayer_BFI_presenter32.json" })
        {
            const std::wstring v = Join(dir, n);
            DWORD zero = 0;
            RegSetValueExW(k, v.c_str(), 0, REG_DWORD, (const BYTE *)&zero, sizeof(zero));
        }
    RegCloseKey(k);
    Log(add ? "install" : "remove", "Vulkan layer (all users)", Join(dir, L"BFIPresenterVK.dll"), "", "");
    return {};
}

std::string UninstallVulkanLayer()
{
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kVkKey, 0, KEY_READ | KEY_WRITE, &k) == ERROR_SUCCESS)
    {
        for (auto &v : RegValueNames(HKEY_CURRENT_USER, kVkKey))
            if (Lower(v).find(L"vklayer_bfi_presenter") != std::wstring::npos) RegDeleteValueW(k, v.c_str());
        RegCloseKey(k);
    }
    if (IsElevated()) RegisterVulkanLayerMachine(false, Join(DataDir(), L"Vulkan"));   // else the caller asks for rights
    Log("remove", "Vulkan layer", Join(DataDir(), L"Vulkan"), DetectVulkanLayer().version, "");
    return {};
}

// ------------------------------------------------------------------ GitHub

// The SHA-256 GitHub gives for each release file (its API's "digest"), by download address: noted whenever a release is
// looked up, checked when that file is downloaded (1.3.25).
static std::mutex g_digestLock;
static std::map<std::string, std::string> g_digests;
void NoteDigests(const std::string &json)
{
    std::lock_guard<std::mutex> l(g_digestLock);
    size_t prev = 0;
    for (size_t p = 0; (p = json.find("\"browser_download_url\"", p)) != std::string::npos; prev = p, p += 10)
    {
        const size_t d = json.rfind("\"digest\"", p);
        const std::string u = JsonString(json.substr(p, 2048), "browser_download_url");
        if (u.empty()) continue;
        const std::string v = d != std::string::npos && d >= prev ? LowerA(JsonString(json.substr(d, 200), "digest")) : "";
        if (v.rfind("sha256:", 0) == 0 && v.size() == 71) g_digests[u] = v.substr(7);
        else g_digests.erase(u);                             // none given for this file: only its size is checked
    }
}
std::string Sha256(const std::string &data)
{
    BCRYPT_ALG_HANDLE a = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    unsigned char out[32] = {};
    bool ok = BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
              BCryptCreateHash(a, &h, nullptr, 0, nullptr, 0, 0) == 0;
    for (size_t p = 0; ok && p < data.size(); p += 1u << 20)
        ok = BCryptHashData(h, (PUCHAR)data.data() + p, (ULONG)std::min<size_t>(data.size() - p, 1u << 20), 0) == 0;
    ok = ok && BCryptFinishHash(h, out, 32, 0) == 0;
    if (h) BCryptDestroyHash(h);
    if (a) BCryptCloseAlgorithmProvider(a, 0);
    if (!ok) return {};
    std::string s;
    char b[4];
    for (unsigned char c : out) { snprintf(b, sizeof(b), "%02x", c); s += b; }
    return s;
}
// "" = the download is whole; else what is wrong with it. total: the size the server announced (0 = it didn't).
std::string CheckDownload(const std::string &url, const std::string &body, size_t total, bool broken)
{
    if (broken || (total && body.size() != total))
        return "the download was cut off (" + std::to_string(body.size()) + (total ? " of " + std::to_string(total) : std::string()) + " bytes). Try again.";
    std::string want;
    {
        std::lock_guard<std::mutex> l(g_digestLock);
        auto it = g_digests.find(url);
        if (it != g_digests.end()) want = it->second;
    }
    if (want.empty()) return {};
    const std::string got = Sha256(body);
    if (got.empty() || got == want) return {};               // no SHA-256 on this Windows: the size was right
    return "the downloaded file isn't the one GitHub lists (its SHA-256 differs). Try again.";
}

// redirectTo: don't follow a redirect; a 3xx answer returns true with its Location here (empty if none).
static bool HttpGet(const std::wstring &url, std::string &body, std::string &err,
                    const std::function<void(size_t, size_t)> &prog, const std::wstring &extraHeaders,
                    std::wstring *redirectTo)
{
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    std::vector<wchar_t> pathBuf(url.size() + 1);   // the path with its query (PCGamingWiki's can be long)
    wchar_t *path = pathBuf.data();
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = (DWORD)pathBuf.size();
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) { err = "Bad URL"; return false; }
    // Wikis (PCGamingWiki) block or throttle clients that don't say who they are: name, version and a contact.
    static const wchar_t *kAgent = L"BFIPresenterManager/" MANAGER_VERSION_W L" (https://github.com/artzox/BFI-Presenter)";
    HINTERNET s = WinHttpOpen(kAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (!s) s = WinHttpOpen(kAgent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    HINTERNET c = s ? WinHttpConnect(s, host, uc.nPort, 0) : nullptr;
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, nullptr, nullptr,
                                         uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    bool ok = false;
    if (r)
    {
        if (redirectTo)
        {
            DWORD off = WINHTTP_DISABLE_REDIRECTS;
            WinHttpSetOption(r, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off));
        }
        const bool gh = Lower(host).find(L"github") != std::wstring::npos;
        std::wstring hdrs = std::wstring(gh ? L"Accept: application/vnd.github+json, application/octet-stream\r\n"
                                            : L"Accept: application/json, text/html;q=0.8, */*;q=0.5\r\n") + extraHeaders;
        const wchar_t *hdr = hdrs.c_str();
        if (WinHttpSendRequest(r, hdr, (DWORD)-1, nullptr, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr))
        {
            DWORD status = 0, sz = sizeof(status);
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr);
            wchar_t lenBuf[32]{};
            DWORD lsz = sizeof(lenBuf);
            size_t total = 0;
            bool broken = false;
            if (WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, nullptr, lenBuf, &lsz, nullptr)) total = (size_t)_wtoi64(lenBuf);
            for (;;)
            {
                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(r, &avail)) { broken = true; break; }
                if (avail == 0) break;
                size_t old = body.size();
                body.resize(old + avail);
                DWORD got = 0;
                if (!WinHttpReadData(r, body.data() + old, avail, &got)) { body.resize(old); broken = true; break; }
                body.resize(old + got);
                if (prog) prog(body.size(), total);
            }
            ok = status == 200;
            if (redirectTo && status >= 300 && status < 400)
            {
                wchar_t loc[2048]{};
                DWORD lz = sizeof(loc);
                redirectTo->clear();
                if (WinHttpQueryHeaders(r, WINHTTP_QUERY_LOCATION, nullptr, loc, &lz, nullptr)) *redirectTo = loc;
                ok = true;
            }
            if (!ok) err = "HTTP " + std::to_string(status);
            else if (!redirectTo)
            {
                err = CheckDownload(U8(url), body, total, broken);
                if (!err.empty()) { ok = false; body.clear(); }
                else if (Lower(host) == L"api.github.com") NoteDigests(body);
            }
        }
        else err = "Couldn't reach " + U8(host) + " (error " + std::to_string(GetLastError()) + ")";
    }
    else err = "Couldn't connect";
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    return ok;
}

RemoteRelease ParseRelease(const std::string &body)
{
    RemoteRelease rr;
    rr.tag = JsonString(body, "tag_name");
    rr.notesUrl = JsonString(body, "html_url");
    for (size_t p = 0; (p = body.find("\"browser_download_url\"", p)) != std::string::npos; p += 10)
    {
        std::string u = JsonString(body.substr(p), "browser_download_url");
        std::string l = LowerA(u);
        if (l.size() < 4 || l.compare(l.size() - 4, 4, ".zip") != 0) continue;
        if (l.find("bfipresentermanager") != std::string::npos)
        {
            rr.mgrUrl = u;
            const size_t v = l.rfind("-v");
            if (v != std::string::npos) rr.mgrVersion = u.substr(v + 2, u.size() - 4 - (v + 2));
        }
        else if (l.find("bfipresenter-tools") != std::string::npos)
        {
            rr.toolsUrl = u;
            const size_t v = l.rfind("-v");
            if (v != std::string::npos) rr.toolsVersion = u.substr(v + 2, u.size() - 4 - (v + 2));
        }
        // by the file name: BFIPresenter-DX-v1.0.71.zip up to 1.0.71, BFIPresenter-1.0.72-DX.zip since (the DX zip was missed)
        else if (const std::string f = l.substr(l.find_last_of('/') + 1); f.find("-dx") != std::string::npos) rr.dxUrl = u;
        else if (l.find("vulkan") != std::string::npos) rr.vkUrl = u;
    }
    rr.ok = !rr.tag.empty() && (!rr.dxUrl.empty() || !rr.vkUrl.empty());
    if (!rr.ok) rr.error = "The latest release has no BFI Presenter zips.";
    return rr;
}

// ---------------------------------------------------------------- What's new (CHANGELOG.md)
// Sections: "## [1.0.24] — date", "## [1.0.12] — date (Manager 1.3.4)", "## [Manager 1.3.8] — date".
// Entries: "- **[DX] [Vulkan] Title.** text" with indented sub-points; tags in brackets at the start.
static std::string StripMarkdown(std::string t)
{
    std::string o;
    for (size_t i = 0; i < t.size(); i++)
    {
        // 1.3.24: the fraction characters U+2153-U+215E (e.g. 3/5, 2/3) written out -- the window's font has no glyph for
        // them and showed "?" (the CHANGELOG.md in a release's zips keeps them)
        if ((unsigned char)t[i] == 0xE2 && i + 2 < t.size() && (unsigned char)t[i + 1] == 0x85 &&
            (unsigned char)t[i + 2] >= 0x93 && (unsigned char)t[i + 2] <= 0x9E)
        {
            static const char *const kFr[] = { "1/3", "2/3", "1/5", "2/5", "3/5", "4/5", "1/6", "5/6", "1/8", "3/8", "5/8", "7/8" };
            o += kFr[(unsigned char)t[i + 2] - 0x93];
            i += 2;
            continue;
        }
        if (t.compare(i, 2, "**") == 0) { i++; continue; }
        if (t[i] == '`') continue;
        if (t[i] == '[')   // [text](url) -> text
        {
            const size_t e = t.find("](", i);
            const size_t c = e == std::string::npos ? e : t.find(')', e);
            if (e != std::string::npos && c != std::string::npos && t.find('\n', i) > c)
            {
                o += t.substr(i + 1, e - i - 1);
                i = c;
                continue;
            }
        }
        o += t[i];
    }
    return o;
}

std::vector<ChangeItem> WhatsNew(const std::wstring &changelog, const char *tag, const std::string &from, const std::string &to)
{
    std::vector<ChangeItem> out;
    FILE *f = _wfopen(changelog.c_str(), L"rb");
    if (!f) return out;
    std::string all;
    char buf[65536];
    for (size_t n; (n = fread(buf, 1, sizeof(buf), f)) > 0;) all.append(buf, n);
    fclose(f);
    const bool mgr = strcmp(tag, "Manager") == 0;
    std::string ver;          // version of the current section for this part ("" = not this part)
    std::string cur;          // the entry being read
    auto flush = [&]() {
        if (cur.empty() || ver.empty()) { cur.clear(); return; }
        // tags at the start: "**[DX] [Vulkan] Title.**" or "**[DX]** text" or "[Docs] text"
        std::string t = cur; cur.clear();
        size_t p = 0;
        bool bold = t.compare(0, 2, "**") == 0;
        if (bold) p = 2;
        std::vector<std::string> tags;
        while (p < t.size() && t[p] == '[')
        {
            const size_t e = t.find(']', p);
            if (e == std::string::npos) break;
            tags.push_back(t.substr(p + 1, e - p - 1));
            p = e + 1;
            while (p < t.size() && t[p] == ' ') p++;
            if (t.compare(p, 2, "**") == 0 && p + 2 < t.size() && t[p + 2] == ' ') { p += 3; bold = false; break; }   // "**[DX]** text"
        }
        bool want = false;
        for (auto &g : tags)
            if (g == tag || (!mgr && strcmp(tag, "Shader") != 0 && g == "Both")) want = true;
        if (!want) return;
        ChangeItem it;
        it.version = ver;
        std::string rest = t.substr(p);
        if (rest.compare(0, 10, "No changes") == 0) return;   // "No changes; version number only."
        const size_t be = bold ? rest.find("**") : std::string::npos;
        std::string bt = (be != std::string::npos && be > 0 && be < 200 && rest.find('\n') > be) ? StripMarkdown(rest.substr(0, be)) : "";
        while (!bt.empty() && bt.back() == ' ') bt.pop_back();
        if (!bt.empty() && (bt.back() == '.' || bt.back() == ':' || bt.back() == ')'))
        {
            it.title = bt;
            it.text = StripMarkdown(rest.substr(be + 2));
        }
        else
        {
            // no bold title (or one that runs on into the text): the first sentence, not split at "e.g." / "i.e."
            std::string plain = StripMarkdown(rest);
            size_t e = 0;
            for (;;)
            {
                e = plain.find(". ", e);
                if (e == std::string::npos) break;
                if (e >= 3 && (plain.compare(e - 3, 3, "e.g") == 0 || plain.compare(e - 3, 3, "i.e") == 0)) { e++; continue; }
                break;
            }
            size_t cut;              // the title's length
            bool more = false;       // cut inside a sentence: "..." after the title
            if (e != std::string::npos && e <= 140) cut = e + 1;
            else
            {
                // 1.3.24: at the last space before 120 characters (or the line's end), not inside a word -- "dropped" was
                // shown as "drop" in the title and "ped" in the text below it
                const size_t nl = plain.find('\n');
                cut = std::min<size_t>(nl, 120);
                if (cut >= plain.size()) cut = plain.size();
                else if (cut != nl)
                {
                    const size_t sp = plain.rfind(' ', cut);
                    if (sp != std::string::npos && sp > 40) cut = sp;
                    more = true;
                }
            }
            it.title = plain.substr(0, cut);
            if (cut < plain.size()) it.text = plain.substr(cut);
            if (more) { while (!it.title.empty() && (it.title.back() == ',' || it.title.back() == ' ')) it.title.pop_back(); it.title += "..."; it.text = "..." + it.text.substr(it.text.find_first_not_of(' ') == std::string::npos ? 0 : it.text.find_first_not_of(' ')); }
        }
        while (!it.title.empty() && (it.title.back() == ' ' || it.title.back() == '\n')) it.title.pop_back();
        while (!it.text.empty() && (it.text[0] == ' ' || it.text[0] == '\n')) it.text.erase(0, 1);
        out.push_back(it);
    };
    size_t pos = 0;
    while (pos < all.size())
    {
        size_t e = all.find('\n', pos);
        if (e == std::string::npos) e = all.size();
        std::string line = all.substr(pos, e - pos);
        pos = e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.compare(0, 4, "## [") == 0)
        {
            flush();
            const size_t c = line.find(']');
            std::string in = c == std::string::npos ? std::string() : line.substr(4, c - 4);
            std::string v;
            if (mgr)
            {
                size_t m = in.find("Manager ");
                if (m != std::string::npos) v = in.substr(m + 8);
                else if ((m = line.find("(Manager ")) != std::string::npos)
                {
                    const size_t q = line.find(')', m);
                    v = line.substr(m + 9, q == std::string::npos ? std::string::npos : q - m - 9);
                }
            }
            else if (!in.empty() && isdigit((unsigned char)in[0])) v = in;
            ver = (!v.empty() && CompareVersions(v, from) > 0 && (to.empty() || CompareVersions(v, to) <= 0)) ? v : "";
            continue;
        }
        if (line.compare(0, 2, "- ") == 0) { flush(); cur = line.substr(2); continue; }
        if (!cur.empty() && !line.empty() && (line[0] == ' ' || line[0] == '\t'))
        {
            size_t k = line.find_first_not_of(" \t");
            std::string sub = line.substr(k);
            if (sub.compare(0, 2, "- ") == 0) sub = "\xE2\x80\xA2 " + sub.substr(2);   // bullet
            cur += "\n" + sub;
            continue;
        }
        if (line.empty()) flush();
    }
    flush();
    return out;
}

RemoteRelease FetchLatestRelease()
{
    RemoteRelease rr;
    std::string body;
    if (!HttpGet(L"https://api.github.com/repos/artzox/BFI-Presenter/releases/latest", body, rr.error))
    {
        if (rr.error == "HTTP 404") rr.error = "No published release on GitHub yet (or the repository isn't public).";
        else if (rr.error == "HTTP 403" || rr.error == "HTTP 429")
            rr.error = "GitHub refused the request (" + rr.error + "), usually its hourly limit for anonymous checks. Try again later.";
        else rr.error = "Couldn't check GitHub: " + rr.error;
        return rr;
    }
    return ParseRelease(body);
}

static std::string Extract(const std::wstring &zip, const std::wstring &dir)
{
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring tar = Join(sys, L"tar.exe");
    std::wstring cmd;
    if (Exists(tar)) cmd = L"\"" + tar + L"\" -xf \"" + zip + L"\" -C \"" + dir + L"\"";
    else cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \"Expand-Archive -Force -LiteralPath '" + zip +
               L"' -DestinationPath '" + dir + L"'\"";
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return "Couldn't start the unzip tool.";
    WaitForSingleObject(pi.hProcess, 120000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return code == 0 ? std::string() : "Unzipping " + U8(NameOf(zip)) + " failed.";
}

std::string DownloadRelease(const RemoteRelease &r, Source &out, const std::function<void(const std::string &)> &progress)
{
    std::wstring rel = Join(DataDir(), L"releases");
    CreateDirectoryW(rel.c_str(), nullptr);
    std::wstring dir = Join(rel, W(r.tag));
    CreateDirectoryW(dir.c_str(), nullptr);
    for (auto &u : { r.dxUrl, r.vkUrl })
    {
        if (u.empty()) continue;
        std::string name = u.substr(u.find_last_of('/') + 1), body, err;
        if (progress) progress("Downloading " + name);
        if (!HttpGet(W(u), body, err, [&](size_t got, size_t total) {
                if (progress && total) progress("Downloading " + name + " (" + std::to_string(got * 100 / total) + " %)");
            }))
            return "Download of " + name + " failed: " + err;
        std::wstring zip = Join(dir, W(name));
        std::ofstream(fs::path(zip), std::ios::binary).write(body.data(), (std::streamsize)body.size());
        if (progress) progress("Unpacking " + name);
        std::string e = Extract(zip, dir);
        if (!e.empty()) return e;
    }
    out = SourceFromFolder(dir);
    out.label = "GitHub " + r.tag;
    return out.ok() ? std::string() : "The downloaded release has no BFI Presenter files.";
}

static std::wstring FindFileBelow(const std::wstring &dir, const wchar_t *name, int depth)
{
    std::wstring f = Join(dir, name);
    if (Exists(f)) return f;
    if (depth <= 0) return {};
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Join(dir, L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return {};
    std::wstring found;
    do
    {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L".." || !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        found = FindFileBelow(Join(dir, n), name, depth - 1);
    } while (found.empty() && FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

static std::wstring SelfExe()
{
    wchar_t p[MAX_PATH * 2]{};
    GetModuleFileNameW(nullptr, p, MAX_PATH * 2);
    return p;
}

void CleanupOldManagerExe()
{
    std::wstring old = SelfExe() + L".old";
    if (Exists(old)) DeleteFileW(old.c_str());   // fails harmlessly while the old process is still closing
}

std::string UpdateManagerExe(const RemoteRelease &r, const std::function<void(const std::string &)> &progress)
{
    if (r.mgrUrl.empty()) return "The latest release has no Manager zip.";
    std::wstring dir = Join(DataDir(), L"manager");
    CreateDirectoryW(dir.c_str(), nullptr);
    dir = Join(dir, W(r.mgrVersion.empty() ? r.tag : r.mgrVersion));
    CreateDirectoryW(dir.c_str(), nullptr);
    std::string name = r.mgrUrl.substr(r.mgrUrl.find_last_of('/') + 1), body, err;
    if (progress) progress("Downloading " + name);
    if (!HttpGet(W(r.mgrUrl), body, err, [&](size_t got, size_t total) {
            if (progress && total) progress("Downloading " + name + " (" + std::to_string(got * 100 / total) + " %)");
        }))
        return "Download of " + name + " failed: " + err;
    std::wstring zip = Join(dir, W(name));
    std::ofstream(fs::path(zip), std::ios::binary).write(body.data(), (std::streamsize)body.size());
    if (progress) progress("Unpacking " + name);
    std::string e = Extract(zip, dir);
    if (!e.empty()) return e;
    std::wstring neu = FindFileBelow(dir, L"BFIPresenterManager.exe", 2);
    if (neu.empty()) return "The Manager zip has no BFIPresenterManager.exe.";
    // A running exe can't be overwritten, but it can be renamed: the new one takes its name and place.
    const std::wstring self = SelfExe(), old = self + L".old";
    DeleteFileW(old.c_str());
    if (!MoveFileExW(self.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING))
        return "Couldn't replace the Manager in its folder (error " + std::to_string(GetLastError()) +
               "; a protected folder?). The new version is in " + U8(DirOf(neu)) + ".";
    if (!CopyFileW(neu.c_str(), self.c_str(), FALSE))
    {
        const DWORD ce = GetLastError();
        MoveFileExW(old.c_str(), self.c_str(), MOVEFILE_REPLACE_EXISTING);
        return "Couldn't copy the new Manager (error " + std::to_string(ce) + "). The new version is in " + U8(DirOf(neu)) + ".";
    }
    return {};
}

// ---------------------------------------------------------------- tools
std::wstring ToolsDir()
{
    std::wstring d = Join(DataDir(), L"tools");
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}
std::wstring MotionTestDir() { return Join(ToolsDir(), L"BFIMotionTest"); }
std::wstring MotionTestExe() { return Join(MotionTestDir(), L"BFIMotionTest.exe"); }
std::wstring TestGameDir() { return Join(ToolsDir(), L"BFITestGame"); }
std::wstring TestGameExe() { return Join(TestGameDir(), L"BFITestGame.exe"); }
std::wstring LogAnalyzerHtml() { return Join(ToolsDir(), L"BFIPresenter-LogAnalyzer.html"); }
std::string CachedToolsVersion()
{
    if (!Exists(MotionTestExe()) && !Exists(TestGameExe()) && !Exists(LogAnalyzerHtml())) return {};
    std::string v = ReadText(Join(ToolsDir(), L"version.txt"));
    while (!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' ')) v.pop_back();
    return v.empty() ? "0" : v;
}
// The tools zip isn't in every release (only when the tools change): the newest release that has one.
static bool FindToolsAsset(std::string &url, std::string &ver, std::string &err)
{
    std::string body;
    if (!HttpGet(L"https://api.github.com/repos/artzox/BFI-Presenter/releases?per_page=20", body, err)) return false;
    for (size_t p = 0; (p = body.find("\"browser_download_url\"", p)) != std::string::npos; p += 10)
    {
        std::string u = JsonString(body.substr(p), "browser_download_url"), l = LowerA(u);
        if (l.size() < 4 || l.compare(l.size() - 4, 4, ".zip") != 0 || l.find("bfipresenter-tools") == std::string::npos) continue;
        url = u;
        const size_t v = l.rfind("-v");
        if (v != std::string::npos) ver = u.substr(v + 2, u.size() - 4 - (v + 2));
        return true;      // releases come newest first
    }
    err = "No release on GitHub has a tools zip.";
    return false;
}
// A tools zip next to the Manager (a test build's, or for a PC without internet): the newest one there.
static std::wstring LocalToolsZip(std::string &ver)
{
    wchar_t self[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH * 2 - 1);
    const std::wstring dir = DirOf(self);
    std::wstring best;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Join(dir, L"BFIPresenter-Tools-v*.zip").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return best;
    do
    {
        const std::string n = U8(fd.cFileName);
        const size_t v = LowerA(n).rfind("-v");      // of the whole name, "1.0.78-t1" keeps its suffix
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || v == std::string::npos || n.size() < v + 7) continue;
        const std::string x = n.substr(v + 2, n.size() - 4 - (v + 2));
        if (best.empty() || CompareVersions(x, ver) > 0) { best = Join(dir, fd.cFileName); ver = x; }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return best;
}
std::string EnsureTools(const RemoteRelease &r, const std::function<void(const std::string &)> &progress, std::string *note)
{
    const std::string have = CachedToolsVersion();
    std::string url = r.toolsUrl, ver = r.toolsVersion, err, localVer;
    const std::wstring local = LocalToolsZip(localVer);
    const bool useLocal = !local.empty() && (have.empty() || CompareVersions(have, localVer) < 0) &&
                          (ver.empty() || CompareVersions(localVer, ver) > 0);
    if (useLocal) { url.clear(); ver = localVer; }
    else if (url.empty())
    {
        if (progress) progress("Checking GitHub for the tools...");
        if (!FindToolsAsset(url, ver, err))
        {
            if (!have.empty()) { if (note) *note = "Couldn't check GitHub for newer tools; using the copy here."; return {}; }
            return "Couldn't get the tools: " + err;
        }
    }
    if (!have.empty() && !ver.empty() && CompareVersions(have, ver) >= 0) return {};
    const std::string name = useLocal ? U8(NameOf(local)) : url.substr(url.find_last_of('/') + 1);
    if (progress) progress((useLocal ? "Reading " : "Downloading ") + name);
    std::string body;
    if (!useLocal && !HttpGet(W(url), body, err, [&](size_t got, size_t total) {
            if (progress && total) progress("Downloading " + name + " (" + std::to_string(got * 100 / total) + " %)");
        }))
    {
        if (!have.empty()) { if (note) *note = "Download of the new tools failed (" + err + "); using the copy here."; return {}; }
        return "Download of " + name + " failed: " + err;
    }
    std::wstring dl = Join(ToolsDir(), L"download");
    CreateDirectoryW(dl.c_str(), nullptr);
    dl = Join(dl, W(ver.empty() ? std::string("latest") : ver));
    CreateDirectoryW(dl.c_str(), nullptr);
    const std::wstring zip = useLocal ? local : Join(dl, W(name));
    if (!useLocal) std::ofstream(fs::path(zip), std::ios::binary).write(body.data(), (std::streamsize)body.size());
    if (progress) progress("Unpacking " + name);
    std::string e = Extract(zip, dl);
    if (!e.empty()) return e;
    const std::wstring exe = FindFileBelow(dl, L"BFIMotionTest.exe", 2), html = FindFileBelow(dl, L"BFIPresenter-LogAnalyzer.html", 2),
                       game = FindFileBelow(dl, L"BFITestGame.exe", 3);
    if (exe.empty() && html.empty() && game.empty()) return "The tools zip has none of the tools in it.";
    CreateDirectoryW(MotionTestDir().c_str(), nullptr);
    std::string failed;
    auto put = [&](const std::wstring &from, const std::wstring &to) {
        if (!from.empty() && !CopyFileW(from.c_str(), to.c_str(), FALSE)) failed += (failed.empty() ? "" : ", ") + U8(NameOf(to));
    };
    put(exe, MotionTestExe());
    if (!exe.empty()) put(Join(DirOf(exe), L"MotionTest_README.md"), Join(MotionTestDir(), L"MotionTest_README.md"));
    if (!game.empty())
    {
        CreateDirectoryW(TestGameDir().c_str(), nullptr);
        put(game, TestGameExe());
        put(Join(DirOf(game), L"nvngx.dll"), Join(TestGameDir(), L"nvngx.dll"));     // the game's stand-in for DLSS: it doesn't start without it
        put(Join(DirOf(game), L"TestGame_README.md"), Join(TestGameDir(), L"TestGame_README.md"));
    }
    put(html, LogAnalyzerHtml());
    if (!html.empty()) put(Join(DirOf(html), L"LogAnalyzer_README.md"), Join(ToolsDir(), L"LogAnalyzer_README.md"));
    if (!failed.empty())
        return "Couldn't replace " + failed + " (is the motion test or the test game still running?). Close it and try again.";
    std::ofstream(fs::path(Join(ToolsDir(), L"version.txt")), std::ios::binary) << ver;
    if (note) *note = have.empty() ? "Tools " + ver + " downloaded." : "Tools updated to " + ver + ".";
    return {};
}
// ---------------------------------------------------------------- Settings guide PDF
std::string EnsureGuide(const std::function<void(const std::string &)> &progress, std::wstring *pdf, std::string *note)
{
    CreateDirectoryW(ToolsDir().c_str(), nullptr);
    const std::wstring path = Join(ToolsDir(), L"BFIPresenter-Settings-Guide.pdf"), verFile = Join(ToolsDir(), L"guide_version.txt");
    std::string have = Exists(path) ? ReadText(verFile) : std::string();
    while (!have.empty() && (have.back() == '\n' || have.back() == '\r' || have.back() == ' ')) have.pop_back();
    // The 1.0.49 release was tagged "v.10.49" for a few hours: a guide saved then reads as 10.49, newer than every 1.0.x
    // release after it, and would never be replaced. That one tag is taken as 1.0.49.
    if (have == "v.10.49") have = "v.1.0.49";
    if (pdf) *pdf = path;
    if (progress) progress("Checking GitHub for the settings guide...");
    std::string body, err, url, ver;
    if (HttpGet(L"https://api.github.com/repos/artzox/BFI-Presenter/releases?per_page=20", body, err))
    {
        for (size_t p = 0; (p = body.find("\"browser_download_url\"", p)) != std::string::npos; p += 10)
        {
            std::string u = JsonString(body.substr(p), "browser_download_url"), l = LowerA(u);
            if (l.size() < 4 || l.compare(l.size() - 4, 4, ".pdf") != 0 || l.find("settings-guide") == std::string::npos) continue;
            url = u;
            const size_t t = body.rfind("\"tag_name\"", p);     // the release's tag comes before its assets
            ver = t == std::string::npos ? std::string("latest") : JsonString(body.substr(t), "tag_name");
            break;        // releases come newest first
        }
        if (url.empty()) err = "no release on GitHub has the settings guide";
    }
    if (url.empty())
    {
        if (!have.empty()) { if (note) *note = "Couldn't check GitHub for a newer settings guide; opening the copy here."; return {}; }
        return "Couldn't get the settings guide: " + err + ".";
    }
    if (!have.empty() && (have == ver || CompareVersions(have, ver) >= 0)) return {};
    if (progress) progress("Downloading the settings guide");
    std::string pdfBody;
    if (!HttpGet(W(url), pdfBody, err, [&](size_t got, size_t total) {
            if (progress && total) progress("Downloading the settings guide (" + std::to_string(got * 100 / total) + " %)");
        }) || pdfBody.size() < 1000 || pdfBody.compare(0, 4, "%PDF") != 0)
    {
        if (!have.empty()) { if (note) *note = "Download of the new settings guide failed; opening the copy here."; return {}; }
        return "Download of the settings guide failed" + (err.empty() ? std::string(".") : ": " + err + ".");
    }
    const std::wstring tmp = path + L".tmp";
    { std::ofstream(fs::path(tmp), std::ios::binary).write(pdfBody.data(), (std::streamsize)pdfBody.size()); }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
    {
        DeleteFileW(tmp.c_str());
        if (!have.empty()) { if (note) *note = "Couldn't replace the settings guide (is it open in a PDF viewer?); opening the copy here."; return {}; }
        return "Couldn't save the settings guide (error " + std::to_string(GetLastError()) + ").";
    }
    std::ofstream(fs::path(verFile), std::ios::binary) << ver;
    if (note) *note = have.empty() ? "" : "Settings guide updated to " + ver + ".";
    return {};
}

Game ToolGame(bool testGame)
{
    std::vector<Game> v;
    const std::wstring exe = testGame ? TestGameExe() : MotionTestExe();
    if (!Exists(exe)) return Game();
    Game g;
    g.name = testGame ? "BFI Test Game" : "BFI Motion Test";
    g.store = "Tool";
    g.root = DirOf(exe);
    g.exes = { exe };   // the scan picks the exe; this entry is made outside it
    g.exe = exe;
    v.push_back(g);
    DetectAll(v);
    return v.empty() ? Game() : v[0];
}

Source CachedRelease()
{
    std::wstring rel = Join(DataDir(), L"releases");
    Source best;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Join(rel, L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return best;
    do
    {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L".." || !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        Source s = SourceFromFolder(Join(rel, n));
        if (!s.ok()) continue;
        std::string v = s.dxVersion.empty() ? s.vkVersion : s.dxVersion;
        std::string bv = best.dxVersion.empty() ? best.vkVersion : best.dxVersion;
        if (!best.ok() || CompareVersions(v, bv) > 0) { best = s; best.label = "GitHub " + U8(n); }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return best;
}

// ------------------------------------------------------------------ ReShade

std::string FetchReShadeVersions(std::vector<std::string> &out)
{
    out.clear();
    std::string body, err;
    if (!HttpGet(L"https://api.github.com/repos/crosire/reshade/tags?per_page=100", body, err))
        return "Couldn't get the list of ReShade versions: " + err;
    for (size_t p = 0; (p = body.find("\"name\"", p)) != std::string::npos; p += 6)
    {
        std::string n = JsonString(body.substr(p, 80), "name");
        if (n.size() > 1 && (n[0] == 'v' || n[0] == 'V')) n = n.substr(1);
        bool ok = !n.empty() && isdigit((unsigned char)n[0]) && n.find_first_not_of("0123456789.") == std::string::npos;
        if (ok && CompareVersions(n, "5.0") >= 0 && std::find(out.begin(), out.end(), n) == out.end()) out.push_back(n);
    }
    std::sort(out.begin(), out.end(), [](const std::string &a, const std::string &b) { return CompareVersions(a, b) > 0; });
    if (out.empty()) return "No ReShade versions found.";
    return {};
}

std::wstring ReShadeCacheDir(const std::string &version)
{
    std::wstring d = Join(DataDir(), L"reshade");
    CreateDirectoryW(d.c_str(), nullptr);
    d = Join(d, W(version));
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}

std::vector<std::string> CachedReShadeVersions()
{
    std::vector<std::string> out;
    std::wstring root = Join(DataDir(), L"reshade");
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(Join(root, L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do
    {
        std::wstring n = fd.cFileName;
        if (n != L"." && n != L".." && (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
            Exists(Join(Join(root, n), L"ReShade64.dll")))
            out.push_back(U8(n));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end(), [](const std::string &a, const std::string &b) { return CompareVersions(a, b) > 0; });
    return out;
}

// The add-on build of ReShade's setup carries ReShade32.dll and ReShade64.dll in a zip appended to the exe.
std::string EnsureReShade(const std::string &version, const std::function<void(const std::string &)> &progress)
{
    std::wstring dir = ReShadeCacheDir(version);
    if (Exists(Join(dir, L"ReShade64.dll")) && Exists(Join(dir, L"ReShade32.dll"))) return {};
    std::wstring setup = Join(dir, W("ReShade_Setup_" + version + "_Addon.exe"));
    if (!Exists(setup))
    {
        std::string body, err;
        std::wstring url = W("https://reshade.me/downloads/ReShade_Setup_" + version + "_Addon.exe");
        if (progress) progress("Downloading ReShade " + version + " (with add-on support)");
        if (!HttpGet(url, body, err, [&](size_t got, size_t total) {
                if (progress && total) progress("Downloading ReShade " + version + " (" + std::to_string(got * 100 / total) + " %)");
            }, L"Referer: https://reshade.me/\r\n"))
            return "Download of ReShade " + version + " failed: " + err;
        if (body.size() < 100000 || body[0] != 'M' || body[1] != 'Z') return "reshade.me didn't send the ReShade " + version + " setup.";
        std::ofstream(fs::path(setup), std::ios::binary).write(body.data(), (std::streamsize)body.size());
    }
    if (progress) progress("Unpacking ReShade " + version);
    {
        std::string all = ReadText(setup), dll;
        for (auto n : { "ReShade64.dll", "ReShade32.dll" })
            if (ZipExtract(all, n, dll)) std::ofstream(fs::path(Join(dir, W(n))), std::ios::binary).write(dll.data(), (std::streamsize)dll.size());
    }
    if (!Exists(Join(dir, L"ReShade64.dll"))) Extract(setup, dir);
    if (!Exists(Join(dir, L"ReShade64.dll")))
    {
        // tar didn't take the exe: let .NET's zip reader try a copy named .zip
        std::wstring zip = Join(dir, L"setup.zip");
        CopyFileW(setup.c_str(), zip.c_str(), FALSE);
        Extract(zip, dir);
        DeleteFileW(zip.c_str());
    }
    if (!Exists(Join(dir, L"ReShade64.dll")) || !InfoHas(ReadDllInfo(Join(dir, L"ReShade64.dll")), "ReShade"))
        return "Couldn't unpack ReShade from its setup. Install it with the setup from reshade.me instead.";
    return {};
}

std::string InstallReShade(Game &g, const std::string &version, std::string *note)
{
    if (g.exe.empty()) return "No game executable.";
    if (g.route == Route::Vulkan)
        return "Vulkan games: ReShade installs as a system-wide Vulkan layer; use the setup from reshade.me for those.";
    std::wstring dir = DirOf(g.exe);
    std::wstring cache = ReShadeCacheDir(version);
    std::wstring src = Join(cache, g.bits == 32 ? L"ReShade32.dll" : L"ReShade64.dll");
    if (!Exists(src)) return "ReShade " + version + " isn't downloaded yet.";
    std::wstring dest;
    std::string oldV;
    if (g.reshade) { dest = g.reshadeDll.path; oldV = g.reshadeDll.version; }    // change version: same file
    else
    {
        std::wstring name;
        if (g.optiscaler) name = g.bits == 32 ? L"ReShade32.dll" : L"ReShade64.dll";   // OptiScaler loads it (LoadReshade=true)
        else if ((g.apis & (ApiD3D8 | ApiD3D9)) && !(g.apis & (ApiD3D11 | ApiD3D12))) name = L"d3d9.dll";   // D3D8: through d3d8to9
        else if ((g.apis & ApiGL) && !(g.apis & (ApiD3D8 | ApiD3D9 | ApiD3D11 | ApiD3D12))) name = L"opengl32.dll";
        else name = L"dxgi.dll";
        dest = Join(dir, name);
        if (Exists(dest))
        {
            DllInfo d = ReadDllInfo(dest);
            std::string what = d.product.empty() ? std::string("another program") : d.product;
            return U8(name) + " in the game folder belongs to " + what + ". Remove it first, or install ReShade with its own setup.";
        }
    }
    Txn t(g);
    std::string err = CopyIn(t, src, dest);
    t.Finish(err.empty());
    if (!err.empty()) return err;
    Log(oldV.empty() ? "install ReShade" : "change ReShade", g.name, dest, oldV, version);
    if (g.optiscaler && !g.reshade && note)
        *note = "ReShade copied as " + U8(NameOf(dest)) + ". Set LoadReshade=true in OptiScaler.ini so OptiScaler loads it.";
    Detect(g);
    return {};
}

// ReShade's setup keeps the games it installed its Vulkan layer for in %ProgramData%\ReShade\ReShadeApps.ini
// ("Apps=path,path,..." before any section). Only the setup reads it (to offer Uninstall); the layer itself loads
// in any game that has a ReShade.ini next to its exe.
static bool ReShadeAppsEdit(const std::wstring &exe, bool add)
{
    wchar_t pd[MAX_PATH] = {};
    if (!GetEnvironmentVariableW(L"ProgramData", pd, MAX_PATH)) return false;
    std::wstring f = Join(Join(pd, L"ReShade"), L"ReShadeApps.ini");
    if (!Exists(f)) return false;
    std::vector<std::string> lines = ReadLines(f);
    std::string target = U8(exe);
    bool changed = false, found = false;
    for (auto &l : lines)
    {
        if (!l.empty() && l[0] == '[') break;
        if (l.rfind("Apps=", 0) != 0) continue;
        found = true;
        std::vector<std::string> items;
        std::string v = l.substr(5);
        size_t p = 0;
        while (p <= v.size())
        {
            size_t c = v.find(',', p);
            std::string it = v.substr(p, c == std::string::npos ? std::string::npos : c - p);
            if (!it.empty() && LowerA(it) != LowerA(target)) items.push_back(it);
            else if (!it.empty()) changed |= !add;
            if (c == std::string::npos) break;
            p = c + 1;
        }
        if (add) { items.push_back(target); changed = true; }
        l = "Apps=";
        for (size_t i = 0; i < items.size(); i++) l += (i ? "," : "") + items[i];
        break;
    }
    if (!found && add) { lines.insert(lines.begin(), "Apps=" + target); changed = true; }
    if (!changed) return true;
    std::ofstream o{fs::path(f), std::ios::binary | std::ios::trunc};
    if (!o) return false;
    for (auto &l : lines) o << l << "\r\n";
    return (bool)o;
}

std::string SetReShadeVulkan(Game &g, bool on, std::string *note)
{
    if (g.exe.empty()) return "No game executable.";
    std::wstring dir = DirOf(g.exe), ini = Join(dir, L"ReShade.ini");
    Txn t(g);
    std::string err;
    if (on && !Exists(ini))
    {
        if (!t.Keep(ini)) err = LastError("Couldn't back up", ini);
        else
        {
            // what ReShade's setup writes for a game, minus its download of the standard shaders
            std::ofstream o{fs::path(ini), std::ios::binary};
            o << "[GENERAL]\r\nEffectSearchPaths=.\\reshade-shaders\\Shaders\\**\r\nTextureSearchPaths=.\\reshade-shaders\\Textures\\**\r\n"
                 "PresetPath=.\\ReShadePreset.ini\r\n\r\n[INPUT]\r\nKeyOverlay=36,0,0,0\r\n";
            if (!o) err = LastError("Couldn't write", ini);
            std::error_code ec;
            fs::create_directories(fs::path(Join(dir, L"reshade-shaders\\Shaders")), ec);
            fs::create_directories(fs::path(Join(dir, L"reshade-shaders\\Textures")), ec);
        }
    }
    else if (!on) err = DeleteKept(t, ini);
    t.Finish(err.empty());
    if (!err.empty()) return err;
    if (!ReShadeAppsEdit(g.exe, on) && note)
        *note = "(ReShade's setup list ReShadeApps.ini wasn't updated -- it needs administrator rights or doesn't exist; "
                "ReShade works anyway, only its setup won't list the game.)";
    Log(on ? "ReShade Vulkan on" : "ReShade Vulkan off", g.name, ini, "", "");
    Detect(g);
    return {};
}

// ------------------------------------------------------------------ CRT-Standalone and Film-Standalone

// The newest release, from where github.com/<repo>/releases/latest leads (.../releases/tag/v.1.6.1): no API call, so none of
// the 60 an hour GitHub allows without an account.
static std::string NewestTag(int i, std::string &tag)
{
    std::string body, err;
    std::wstring to;
    if (!HttpGet(W("https://github.com/" + std::string(kEffect[i].repo) + "/releases/latest"), body, err, nullptr, L"", &to)) return err;
    const std::string u = U8(to);
    const size_t p = u.rfind("/tag/");
    if (p == std::string::npos) return "no release found";
    tag = u.substr(p + 5);
    for (unsigned char c : tag) if (!isalnum(c) && c != '.' && c != '-' && c != '_') return "no release found";   // (it becomes a folder's name)
    return tag.find_first_of("0123456789") == std::string::npos ? "no release found" : "";
}
static std::string TagVersion(const std::string &tag)
{
    size_t p = 0;
    while (p < tag.size() && !isdigit((unsigned char)tag[p])) p++;
    return tag.substr(p);
}

void CheckEffectVersions()
{
    for (int i = 0; i < kEffects; i++)
    {
        std::string tag;
        if (NewestTag(i, tag).empty() && !TagVersion(tag).empty()) SaveSetting(LatestKey(i).c_str(), W(TagVersion(tag)));
    }
}

static bool SaveWhole(const std::wstring &file, const std::string &body)
{
    const std::wstring tmp = file + L".tmp";
    {
        std::ofstream o{fs::path(tmp), std::ios::binary | std::ios::trunc};
        o << body;
        o.close();
        if (!o) { DeleteFileW(tmp.c_str()); return false; }
    }
    return MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

std::string EnsureEffects(int mask, const std::function<void(const std::string &)> &progress)
{
    for (int i = 0; i < kEffects; i++)
    {
        if (!(mask & (1 << i))) continue;
        const std::string name = kEffect[i].name;
        if (progress) progress("Getting " + name + " from GitHub...");
        std::string tag, err = NewestTag(i, tag);
        const std::string ver = TagVersion(tag);
        if (err.empty() && !Exists(EffectCopy(i, ver)))
        {
            std::string body;
            if (HttpGet(W("https://raw.githubusercontent.com/" + std::string(kEffect[i].repo) + "/" + tag + "/") + kEffect[i].file, body, err))
            {
                if (body.find(std::string("technique ") + kEffect[i].technique) == std::string::npos) err = "the downloaded file isn't the shader";
                else
                {
                    CreateDirectoryW(Join(EffectDir(i), W(ver)).c_str(), nullptr);
                    if (!SaveWhole(EffectCopy(i, ver), body)) err = "couldn't save it";
                }
            }
        }
        if (err.empty()) { SaveSetting(LatestKey(i).c_str(), W(ver)); continue; }
        const std::string last = LatestEffect(i);            // GitHub out of reach: the one downloaded before
        if (last.empty() || !Exists(EffectCopy(i, last))) return "Couldn't get " + name + ": " + err;
    }
    const std::wstring fxh = Join(EffectDir(-1), kFxh);
    if (mask && !Exists(fxh))
    {
        std::string body, err;
        if (!HttpGet(L"https://raw.githubusercontent.com/crosire/reshade-shaders/slim/Shaders/ReShade.fxh", body, err))
            return "Couldn't get ReShade.fxh, which the shaders need: " + err;
        if (body.find("namespace ReShade") == std::string::npos || !SaveWhole(fxh, body)) return "Couldn't get ReShade.fxh, which the shaders need.";
    }
    return {};
}

std::string InstallEffects(Game &g, int mask)
{
    const std::wstring base = ReShadeBase(g);
    if (base.empty()) return g.route == Route::Vulkan ? "the shaders need ReShade turned on for this game." : "the shaders need ReShade in this game.";
    std::wstring found[kEffects], fxh, sd, preset;
    FindEffects(base, found, fxh);
    ReShadeEffectPaths(base, sd, preset);
    Txn t(g);
    std::string err, what;
    bool put = false;
    for (int i = 0; i < kEffects && err.empty(); i++)
    {
        if (!(mask & (1 << i))) continue;
        const std::string ver = LatestEffect(i);
        if (ver.empty()) { err = std::string(kEffect[i].name) + " isn't downloaded yet."; break; }
        std::wstring dest = found[i];
        std::string oldV;
        if (!dest.empty())
        {
            oldV = EffectVersionOf(dest, i);
            if (oldV != "?" && CompareVersions(oldV, ver) > 0) continue;   // a newer one of the user's own
        }
        else { MakeDirs(sd); dest = Join(sd, kEffect[i].file); }
        err = CopyIn(t, EffectCopy(i, ver), dest);
        if (err.empty()) { put = true; Log(std::string(oldV.empty() ? "install " : "update ") + kEffect[i].name, g.name, dest, oldV, ver); }
    }
    if (err.empty() && put && fxh.empty()) { MakeDirs(sd); err = CopyIn(t, Join(EffectDir(-1), kFxh), Join(sd, kFxh)); }
    // ReShade only looks in this folder when its ini says so: a game it hasn't run in yet has none
    const std::wstring ini = Join(base, L"ReShade.ini");
    wchar_t buf[16]{};
    GetPrivateProfileStringW(L"GENERAL", L"EffectSearchPaths", L"", buf, 16, ini.c_str());
    if (err.empty() && put && !buf[0])
    {
        if (!t.Keep(ini)) err = LastError("Couldn't back up", ini);
        else if (!WritePrivateProfileStringW(L"GENERAL", L"EffectSearchPaths", L".\\reshade-shaders\\Shaders\\**", ini.c_str()) ||
                 !WritePrivateProfileStringW(L"GENERAL", L"TextureSearchPaths", L".\\reshade-shaders\\Textures\\**", ini.c_str()))
            err = LastError("Couldn't write", ini);
    }
    t.Finish(err.empty());
    Detect(g);
    return err;
}

std::string RemoveEffect(Game &g, int i)
{
    if (g.fx[i].path.empty()) return {};
    Txn t(g);
    const std::wstring f = g.fx[i].path;
    const std::string v = g.fx[i].version, err = DeleteKept(t, f);
    t.Finish(err.empty());
    if (err.empty()) Log(std::string("remove ") + kEffect[i].name, g.name, f, v, "");
    Detect(g);
    return err;
}

// ------------------------------------------------------------------ REFramework

std::string EnsureREFramework(std::string *tag, const std::function<void(const std::string &)> &progress)
{
    if (progress) progress("Looking up the latest REFramework nightly...");
    std::string body, err;
    if (!HttpGet(L"https://api.github.com/repos/praydog/REFramework-nightly/releases/latest", body, err))
        return "Couldn't find the latest REFramework nightly: " + err;
    std::string t = JsonString(body, "tag_name"), url;
    {
        Jv root; size_t i = 0;
        if (JsonParse(body, i, root))
            if (const Jv *as = root.get("assets"))
                for (auto &a : as->a)
                    if (LowerA(a.str("name")) == "reframework.zip") url = a.str("browser_download_url");
    }
    if (t.empty() || url.empty()) return "The latest REFramework nightly has no REFramework.zip.";
    // "nightly-01394-ec6c81fd..." -> "nightly-01394"
    std::string shortTag = t;
    { size_t d = t.find('-', 8); if (t.rfind("nightly-", 0) == 0 && d != std::string::npos) shortTag = t.substr(0, d); }
    if (tag) *tag = shortTag;
    std::wstring dir = Join(DataDir(), L"reframework");
    CreateDirectoryW(dir.c_str(), nullptr);
    dir = Join(dir, W(shortTag));
    CreateDirectoryW(dir.c_str(), nullptr);
    const std::wstring dll = Join(dir, L"dinput8.dll");
    if (Exists(dll)) return {};
    body.clear();
    if (progress) progress("Downloading REFramework " + shortTag);
    if (!HttpGet(W(url), body, err, [&](size_t got, size_t total) {
            if (progress && total) progress("Downloading REFramework " + shortTag + " (" + std::to_string(got * 100 / total) + " %)");
        }))
        return "Download of REFramework " + shortTag + " failed: " + err;
    std::string data;
    if (!ZipExtract(body, "dinput8.dll", data) || data.size() < 100000 || data[0] != 'M' || data[1] != 'Z')
        return "REFramework.zip of " + shortTag + " has no dinput8.dll.";
    std::ofstream(fs::path(dll), std::ios::binary).write(data.data(), (std::streamsize)data.size());
    if (!Exists(dll)) return LastError("Couldn't write", dll);
    return {};
}

std::string InstallREFramework(Game &g, const std::string &tag)
{
    if (g.exe.empty()) return "No game executable.";
    if (!g.reEngine) return "Not an RE Engine game (no re_chunk_000.pak next to the exe).";
    if (g.bits == 32) return "REFramework is 64-bit only.";
    if (!g.dinput8Other.empty())
        return "dinput8.dll in the game folder belongs to " + g.dinput8Other + ". Load that under another name first "
               "(OptiScaler: e.g. d3d12.dll or winmm.dll), then install REFramework.";
    const std::wstring src = Join(Join(Join(DataDir(), L"reframework"), W(tag)), L"dinput8.dll");
    if (!Exists(src)) return "REFramework " + tag + " isn't downloaded yet.";
    const std::wstring dest = Join(DirOf(g.exe), L"dinput8.dll");
    const std::string oldV = g.reframework ? (g.reframeworkVersion.empty() ? "REFramework" : g.reframeworkVersion) : "";
    Txn t(g);
    std::string err = CopyIn(t, src, dest);
    t.Finish(err.empty());
    if (!err.empty()) return err;
    SaveSetting((L"REF_" + PathKey(g.root)).c_str(), W(tag));
    Log(oldV.empty() ? "install REFramework" : "update REFramework", g.name, dest, oldV, tag);
    Detect(g);
    return {};
}

void OpenInExplorer(const std::wstring &path, bool select)
{
    if (select)
    {
        std::wstring args = L"/select,\"" + path + L"\"";
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
    }
    else ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

} // namespace bfi

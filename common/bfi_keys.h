// BFI Presenter -- the shortcut keys and what the settings window remembers for all games (1.0.80).
// Copyright (C) 2026 artzox. SPDX-License-Identifier: GPL-3.0-or-later
//
// Each shortcut is looked up in this order: the game's own BFIPresenter.ini (e.g. KeyFrameWarp=F9, that game only), then
// %LOCALAPPDATA%\BFI Presenter\user.ini (every game: what the settings window writes), then the default (Ctrl+Shift+...).
// "none" switches a shortcut off. A shortcut fires only with exactly its own Ctrl, Alt and Shift.
#pragma once
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace keys
{
enum Id { Bfi, Warp, OsdShow, Split, Mark, Method, Rolling, OsdReset, Cost, Capture, Reload, Rebuild, Count };
struct Def { const char *ini, *label, *tag; char vk; };
static const Def kDef[Count] = {
    { "KeyBfi",         "BFI on or off",           "{bfi}",    'B' },
    { "KeyFrameWarp",   "Frame warp on or off",    "{warp}",   'W' },
    { "KeyOsd",         "On-screen display",       "{osd}",    'F' },
    { "KeySplit",       "Split screen",            "{split}",  'C' },
    { "KeyMarker",      "Mark this moment",        "{mark}",   'K' },
    { "KeyMethod",      "Variable MPRT or BFI",    "{method}", 'M' },
    { "KeyRollingScan", "Rolling scan",            "{roll}",   'S' },
    { "KeyOsdReset",    "Reset display totals",    "{zero}",   'Z' },
    { "KeyCostTest",    "Cost test",               "{cost}",   'T' },
    { "KeyCapture",     "Frame capture (DX only)", "{cap}",    'G' },
    { "KeyReloadIni",   "Reload the ini",          "{ini}",    'R' },
    { "KeyRebuild",     "Rebuild (Vulkan only)",   "{vk}",     'O' },
};
enum { kCtrl = 0x100, kAlt = 0x200, kShift = 0x400 };
static std::atomic<int> combo[Count];                 // virtual key and modifiers; 0 = off
static std::atomic<int> from[Count];                  // 0 default, 1 the user's file, 2 this game's ini
static std::atomic<int> listening{-1};                // the settings window waits for a new key for this one: none fires
static std::atomic<bool> loaded{false};

static int Default(int i) { return kCtrl | kShift | (unsigned char)kDef[i].vk; }

struct Named { const char *name; int vk; };
static const Named kNamed[] = {
    { "Insert", VK_INSERT }, { "End", VK_END }, { "PageUp", VK_PRIOR }, { "PageDown", VK_NEXT }, { "Pause", VK_PAUSE },
    { "Up", VK_UP }, { "Down", VK_DOWN }, { "Left", VK_LEFT }, { "Right", VK_RIGHT }, { "Space", VK_SPACE },
    { "Num0", VK_NUMPAD0 }, { "Num1", VK_NUMPAD1 }, { "Num2", VK_NUMPAD2 }, { "Num3", VK_NUMPAD3 }, { "Num4", VK_NUMPAD4 },
    { "Num5", VK_NUMPAD5 }, { "Num6", VK_NUMPAD6 }, { "Num7", VK_NUMPAD7 }, { "Num8", VK_NUMPAD8 }, { "Num9", VK_NUMPAD9 },
};
static std::string KeyName(int vk)
{
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return std::string(1, (char)vk);
    if (vk >= VK_F1 && vk <= VK_F24) { char b[8]; snprintf(b, sizeof(b), "F%d", vk - VK_F1 + 1); return b; }
    for (const Named &n : kNamed) if (n.vk == vk) return n.name;
    return "";
}
static std::string Name(int c)
{
    if (!c) return "none";
    std::string s;
    if (c & kCtrl)  s += "Ctrl+";
    if (c & kAlt)   s += "Alt+";
    if (c & kShift) s += "Shift+";
    return s + KeyName(c & 0xFF);
}
// "Ctrl+Shift+B", "f9", "none". -1 = not understood.
static int Parse(const char *t)
{
    int c = 0;
    std::string w;
    for (const char *p = t;; p++)
    {
        if (*p && *p != '+' && *p != ';') { if (*p != ' ' && *p != '\t') w += *p; continue; }
        if (_stricmp(w.c_str(), "none") == 0 && !c) return 0;
        if (_stricmp(w.c_str(), "ctrl") == 0) c |= kCtrl;
        else if (_stricmp(w.c_str(), "alt") == 0) c |= kAlt;
        else if (_stricmp(w.c_str(), "shift") == 0) c |= kShift;
        else
        {
            int vk = 0;
            if (w.size() == 1 && ((w[0] | 32) >= 'a' && (w[0] | 32) <= 'z')) vk = w[0] & ~32;
            else if (w.size() == 1 && w[0] >= '0' && w[0] <= '9') vk = w[0];
            else if (w.size() >= 2 && (w[0] | 32) == 'f' && atoi(w.c_str() + 1) >= 1 && atoi(w.c_str() + 1) <= 24) vk = VK_F1 + atoi(w.c_str() + 1) - 1;
            else for (const Named &n : kNamed) if (_stricmp(n.name, w.c_str()) == 0) vk = n.vk;
            if (!vk || (c & 0xFF)) return -1;
            c |= vk;
        }
        w.clear();
        if (*p != '+') break;
    }
    return (c & 0xFF) ? c : -1;
}

// ---------------------------------------------------------------- the user's file
static const char *UserPath()
{
    static const std::string path = []
    {
        char d[MAX_PATH] = "";
        const DWORD n = GetEnvironmentVariableA("LOCALAPPDATA", d, MAX_PATH);
        if (!n || n >= MAX_PATH - 40) return std::string();
        return std::string(d) + "\\BFI Presenter\\user.ini";
    }();
    return path.c_str();
}
static bool UserText(const char *sec, const char *key, char *out, DWORD size)
{
    out[0] = 0;
    if (!UserPath()[0]) return false;
    GetPrivateProfileStringA(sec, key, "\x01", out, size, UserPath());
    if (out[0] == 1) { out[0] = 0; return false; }
    return true;
}
static bool UserWrite(const char *sec, const char *key, const char *v)     // v null: the key taken out
{
    if (!UserPath()[0]) return false;
    std::string dir = UserPath();
    dir.resize(dir.rfind('\\'));
    CreateDirectoryA(dir.c_str(), nullptr);
    return WritePrivateProfileStringA(sec, key, v, UserPath()) != 0;
}
static int UserInt(const char *sec, const char *key, int def)
{
    char b[32];
    return UserText(sec, key, b, sizeof(b)) && b[0] ? atoi(b) : def;
}
static bool UserWriteInt(const char *sec, const char *key, int v) { char b[16]; snprintf(b, sizeof(b), "%d", v); return UserWrite(sec, key, b); }

// ---------------------------------------------------------------- loading and use
// gameText(key, out, size): the value in the game's own settings; false when it has none.
template <class G> static void Load(G gameText)
{
    for (int i = 0; i < Count; i++)
    {
        char b[64];
        int c = Default(i), f = 0, p;
        if (UserText("Keys", kDef[i].ini, b, sizeof(b)) && (p = Parse(b)) >= 0) { c = p; f = 1; }
        if (gameText(kDef[i].ini, b, (DWORD)sizeof(b)) && b[0] && (p = Parse(b)) >= 0) { c = p; f = 2; }
        from[i].store(f);
        combo[i].store(c);
    }
    loaded = true;
}
static bool Set(int i, int c)
{
    const bool ok = UserWrite("Keys", kDef[i].ini, c == Default(i) ? nullptr : Name(c).c_str());
    combo[i].store(c);
    from[i].store(c == Default(i) ? 0 : 1);
    return ok;
}
static bool Down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }
static int Mods() { return (Down(VK_CONTROL) ? kCtrl : 0) | (Down(VK_MENU) ? kAlt : 0) | (Down(VK_SHIFT) ? kShift : 0); }
static bool Pressed(int i)
{
    if (listening.load() >= 0) return false;
    const int c = loaded.load() ? combo[i].load() : Default(i);
    return c && Down(c & 0xFF) && Mods() == (c & ~0xFF);
}
// {warp} and the like in a text replaced by the keys in use
static std::string Expand(const char *t)
{
    std::string s = t;
    for (int i = 0; i < Count; i++)
        for (size_t p; (p = s.find(kDef[i].tag)) != std::string::npos;)
            s.replace(p, strlen(kDef[i].tag), combo[i].load() ? Name(combo[i].load()) : std::string("no key set"));
    return s;
}
}   // namespace keys

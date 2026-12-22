// BFI Presenter -- keeping the settings in memory and BFIPresenter.ini in step (1.0.77).
// Copyright (C) 2026 artzox. SPDX-License-Identifier: GPL-3.0-or-later
//
// The settings are compared as text, key by key, in three versions: what the file held when it was last read or written
// (base), what is in use (cur) and what the file holds now (file).
//   Save        writes only the keys changed since base, so an edit made in the file by hand and not loaded yet stays.
//   Auto-reload takes only the keys changed in the file since base, so what was changed in the menu and not saved stays.
#pragma once
#include <windows.h>
#include <string>
#include <utility>
#include <vector>

struct IniSync
{
    typedef std::vector<std::pair<std::string, std::string>> Keys;

    static const std::string *Find(const Keys &k, const std::string &name)
    {
        for (auto &e : k) if (_stricmp(e.first.c_str(), name.c_str()) == 0) return &e.second;
        return nullptr;
    }
    static void Set(Keys &k, const std::string &name, const std::string &v)
    {
        for (auto &e : k) if (_stricmp(e.first.c_str(), name.c_str()) == 0) { e.second = v; return; }
        k.push_back({ name, v });
    }
    // What a Save has to write: the keys that differ from base, and those the file (present) doesn't have.
    template <class Has> static Keys ToSave(const Keys &base, const Keys &cur, Has present)
    {
        Keys out;
        for (auto &e : cur)
        {
            const std::string *b = Find(base, e.first);
            if (!b || *b != e.second || !present(e.first.c_str())) out.push_back(e);
        }
        return out;
    }
    // An edited file: use = cur with the keys changed in the file since base taken from it; base becomes the file's.
    // A key no longer in the file changes nothing. Returns the names taken, for the log.
    template <class Has> static std::string Merge(Keys &base, const Keys &cur, const Keys &file, Has present, Keys &use)
    {
        std::string names;
        use = cur;
        for (auto &e : file)
        {
            if (!present(e.first.c_str())) continue;
            const std::string *b = Find(base, e.first);
            if (b && *b == e.second) continue;
            const std::string *c = Find(cur, e.first);
            Set(base, e.first, e.second);
            if (c && *c == e.second) continue;                       // already in use (a Save, or the same change in the menu)
            Set(use, e.first, e.second);
            names += (names.empty() ? "" : ", ") + e.first + "=" + e.second;
        }
        return names;
    }

    // Looks at the file's time and size once a second. A change counts once two looks in a row agree, so a file an
    // editor is still writing isn't read half done.
    struct Watch
    {
        double nextT = 0.0;
        unsigned long long seen = 0, pend = 0;
        bool first = true;
        static unsigned long long Stamp(const char *path)
        {
            WIN32_FILE_ATTRIBUTE_DATA d;
            if (!GetFileAttributesExA(path, GetFileExInfoStandard, &d)) return 0;
            const unsigned long long t = ((unsigned long long)d.ftLastWriteTime.dwHighDateTime << 32) | d.ftLastWriteTime.dwLowDateTime;
            return (t ^ ((unsigned long long)d.nFileSizeLow << 40)) | 1ull;
        }
        bool Changed(const char *path, double now)
        {
            if (now < nextT) return false;
            nextT = now + 0.5;
            const unsigned long long s = Stamp(path);
            if (first) { first = false; seen = pend = s; return false; }
            if (!s || s == seen) { pend = s ? s : pend; return false; }
            if (s != pend) { pend = s; return false; }
            seen = s;
            return true;
        }
    };
};

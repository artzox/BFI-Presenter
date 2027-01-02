// BFI Presenter -- the building blocks of the settings window (1.0.80).
// Copyright (C) 2026 artzox. SPDX-License-Identifier: GPL-3.0-or-later
//
// One row per setting: its name, its control, "reset" while it isn't at its default. Rows are grouped in sections that fold.
// Simple shows the main rows of each section, with their explanation under them, and "+ N more" for the rest; Full shows
// every row, and the explanation of the one under the mouse in a help area. A row changed from its default is always shown.
#pragma once
#include <imgui.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace ui
{
// ---- functions that return ImVec2. ReShade is built with MSVC, which returns ImVec2 (it has constructors) through a hidden
// pointer; MinGW expects it in registers, so a plain call through ReShade's function table crashes. Called the MSVC way.
static inline float TextW(const char *t)
{
    typedef ImVec2 *(*F)(ImVec2 *, const char *, const char *, bool, float);
    ImVec2 r(0.0f, 0.0f);
    reinterpret_cast<F>(imgui_function_table_instance()->CalcTextSize)(&r, t, nullptr, false, -1.0f);
    return r.x;
}
static inline ImVec2 Avail()
{
    typedef ImVec2 *(*F)(ImVec2 *);
    ImVec2 r(0.0f, 0.0f);
    reinterpret_cast<F>(imgui_function_table_instance()->GetContentRegionAvail)(&r);
    return r;
}
static inline ImVec2 ScreenPos()
{
    typedef ImVec2 *(*F)(ImVec2 *);
    ImVec2 r(0.0f, 0.0f);
    reinterpret_cast<F>(imgui_function_table_instance()->GetCursorScreenPos)(&r);
    return r;
}

static const ImVec4 kTabOn(0.49f, 0.75f, 0.96f, 1.0f), kTabOff(0.17f, 0.30f, 0.44f, 1.0f), kTabText(0.03f, 0.08f, 0.13f, 1.0f);   // the tabs
static const ImVec4 kAccent(0.49f, 0.75f, 0.96f, 1.0f), kOn(0.14f, 0.41f, 0.62f, 1.0f), kOnHover(0.18f, 0.49f, 0.73f, 1.0f),
                    kGreen(0.50f, 0.82f, 0.63f, 1.0f), kAmber(1.0f, 0.75f, 0.2f, 1.0f), kRed(1.0f, 0.42f, 0.35f, 1.0f),
                    kWhite(1.0f, 1.0f, 1.0f, 1.0f);

struct State
{
    bool full = true;
    std::map<std::string, bool> more, shut;      // sections opened with "+ N more" (Simple), sections folded
    std::string at, helpHead, helpText;          // the row the help area is about
    // the section being drawn
    std::string sec;
    bool secShut = false, secHead = false, secMore = false;
    int  secHidden = 0;
    // the row being drawn
    bool vis = false, noteOpen = false;
    float x0 = 0.0f, w = 0.0f, ctlX = 0.0f, ctlW = 0.0f, resetX = 0.0f;
    const char *help = nullptr;
    const char *off = nullptr;                   // the rows that follow don't apply now: why (see Only)
    std::string (*expand)(const char *) = nullptr;   // fills the shortcut keys into a text ("{warp}")
};
static State g;

static inline float Em() { return ImGui::GetFontSize(); }
static inline std::string Expand(const char *t) { return !t ? std::string() : g.expand && strchr(t, '{') ? g.expand(t) : std::string(t); }
static inline ImVec4 Dim() { return ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]; }
// Explanations: between the text and the disabled colour, so they can be read
static inline ImVec4 Soft()
{
    const ImVec4 a = ImGui::GetStyle().Colors[ImGuiCol_Text], b = Dim();
    return ImVec4(a.x * 0.45f + b.x * 0.55f, a.y * 0.45f + b.y * 0.55f, a.z * 0.45f + b.z * 0.55f, 1.0f);
}
static inline void Wrapped(const ImVec4 &c, const char *t)
{
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(t);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}
static inline void PushOn(bool on)
{
    ImGui::PushStyleColor(ImGuiCol_Button, on ? kOn : ImGui::GetStyle().Colors[ImGuiCol_FrameBg]);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, on ? kOnHover : ImGui::GetStyle().Colors[ImGuiCol_FrameBgHovered]);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, on ? kOnHover : ImGui::GetStyle().Colors[ImGuiCol_FrameBgActive]);
    ImGui::PushStyleColor(ImGuiCol_Text, on ? kWhite : ImGui::GetStyle().Colors[ImGuiCol_Text]);
}
static inline void PopOn() { ImGui::PopStyleColor(4); }
// A button that looks like a link
static inline bool Link(const char *label, const ImVec4 &c)
{
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    const bool r = ImGui::SmallButton(label);
    ImGui::PopStyleColor(2);
    return r;
}

// ---------------------------------------------------------------- sections
static inline void SecHeader()
{
    if (g.secHead) return;
    g.secHead = true;
    ImGui::Dummy(ImVec2(0.0f, Em() * 0.25f));
    const std::string t = std::string(g.secShut ? "+ " : "- ") + g.sec;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, ImGui::GetStyle().FramePadding.y));
    if (Link(t.c_str(), kAccent)) g.shut[g.sec] = !g.secShut;
    ImGui::PopStyleVar();
    ImGui::Separator();
}
static inline void Section(const char *title)
{
    g.sec = title;
    g.secShut = g.shut.count(title) && g.shut[title];
    g.secMore = g.more.count(title) && g.more[title];
    g.secHead = false; g.secHidden = 0; g.vis = false; g.noteOpen = false;
    ImGui::PushID(title);
}
static inline void EndSection()
{
    if (g.secHidden > 0 && !g.secShut)
    {
        char b[96];
        // nothing of it shown: one button with the section's name in place of the section
        if (!g.secHead) snprintf(b, sizeof(b), "+ %s", g.sec.c_str());
        else            snprintf(b, sizeof(b), "+ %d more", g.secHidden);
        ImGui::Dummy(ImVec2(0.0f, Em() * 0.1f));
        if (ImGui::Button(b)) g.more[g.sec] = true;
    }
    else if (!g.full && g.secMore && g.secHead && !g.secShut)
    {
        ImGui::Dummy(ImVec2(0.0f, Em() * 0.1f));
        if (ImGui::Button("- Show fewer")) g.more[g.sec] = false;
    }
    ImGui::PopID();
    g.vis = false;
}
// Whether a row is drawn now. full: only in Full (or the section opened, or the setting changed)
static inline bool Shown(bool full, bool changed)
{
    g.vis = false;
    if (g.secShut) { SecHeader(); return false; }
    if (full && !g.full && !g.secMore && !changed) { g.secHidden++; return false; }
    SecHeader();
    g.vis = true;
    return true;
}
static inline void RowGap() { if (!g.full) ImGui::Dummy(ImVec2(0.0f, Em() * 0.15f)); }

// ---------------------------------------------------------------- rows
// Settings that don't apply now. Full shows them greyed out with the reason in place of the control, so nothing looks
// missing; Simple leaves them out. Only o(applies, "why not"); around the rows; of several inside one another the outer counts.
struct Only
{
    const char *was;
    Only(bool applies, const char *why) : was(g.off) { if (!g.off && !applies) g.off = why; }
    ~Only() { g.off = was; }
    Only(const Only &) = delete;
    Only &operator=(const Only &) = delete;
};
static inline void OffRow(const char *label, const char *help)
{
    g.vis = false;
    if (!g.full || g.secShut) { if (g.secShut) SecHeader(); return; }
    SecHeader();
    const float em = Em(), x0 = ImGui::GetCursorPosX(), w = Avail().x, labelW = std::max(em * 9.0f, std::min(em * 19.0f, w * 0.40f));
    const char *cut = strstr(label, "##");
    ImGui::BeginGroup();
    ImGui::PushStyleColor(ImGuiCol_Text, Dim());
    ImGui::AlignTextToFramePadding();
    ImGui::PushTextWrapPos(x0 + labelW - em * 0.4f);
    ImGui::TextUnformatted(label, cut);
    ImGui::PopTextWrapPos();
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::SetCursorPosX(x0 + labelW);
    ImGui::AlignTextToFramePadding();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(g.off);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    ImGui::SameLine(0.0f, 0.0f); ImGui::SetCursorPosX(x0 + w - 1.0f); ImGui::Dummy(ImVec2(1.0f, 1.0f));
    ImGui::EndGroup();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) g.at = label;
    if (g.at == label) { g.helpHead = std::string(label, cut ? (size_t)(cut - label) : strlen(label)); g.helpText = Expand(help); }
}
// Name and place for the control. Then the control(s), then RowEnd.
static inline bool RowBegin(const char *label, bool full, bool changed, const char *help = nullptr)
{
    if (g.off) { OffRow(label, help); return false; }
    if (!Shown(full, changed)) return false;
    RowGap();
    ImGui::PushID(label);
    ImGui::BeginGroup();
    g.x0 = ImGui::GetCursorPosX();
    g.w = Avail().x;
    const float em = Em(), labelW = std::max(em * 9.0f, std::min(em * 19.0f, g.w * 0.40f)), resetW = TextW("reset") + em * 0.8f;
    g.ctlX = g.x0 + labelW;
    g.resetX = g.x0 + g.w - resetW;
    g.ctlW = std::max(em * 6.0f, g.w - labelW - resetW - em * 0.4f);
    ImGui::AlignTextToFramePadding();
    ImGui::PushTextWrapPos(g.ctlX - em * 0.4f);
    if (g.full && g.at == label) ImGui::PushStyleColor(ImGuiCol_Text, kAccent);
    else ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_Text]);
    ImGui::TextUnformatted(label, strstr(label, "##"));     // (null: the whole name)
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::SetCursorPosX(g.ctlX);
    return true;
}
// Returns true when "reset" was clicked.
static inline bool RowEnd(const char *label, const char *help, bool changed)
{
    bool reset = false;
    if (changed)
    {
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::SetCursorPosX(g.resetX);
        reset = Link("reset", Soft());
    }
    else { ImGui::SameLine(0.0f, 0.0f); ImGui::SetCursorPosX(g.x0 + g.w - 1.0f); ImGui::Dummy(ImVec2(1.0f, 1.0f)); }
    ImGui::EndGroup();
    const std::string name(label, strstr(label, "##") ? (size_t)(strstr(label, "##") - label) : strlen(label));
    const std::string h = Expand(help);
    if (g.full)
    {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem | ImGuiHoveredFlags_AllowWhenDisabled)) g.at = label;
        if (g.at == label) { g.helpHead = name; g.helpText = h; }
    }
    ImGui::PopID();
    if (!g.full && !h.empty()) Wrapped(Soft(), h.c_str());
    return reset;
}
// Text beside a control that is narrower than its place (the state of a switch)
static inline void Beside(const char *t, const ImVec4 &c)
{
    if (!t || !*t) return;
    ImGui::SameLine(0.0f, Em() * 0.6f);
    ImGui::AlignTextToFramePadding();
    ImGui::PushTextWrapPos(g.resetX - Em() * 0.3f);
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    ImGui::TextUnformatted(t);
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
}
static const bool kFull = true, kMain = false;

// An on / off switch. state: what it is doing now, beside it.
static inline bool Toggle(const char *label, int &v, int def, bool full, const char *help, const char *state = nullptr, bool idle = false)
{
    const int was = v;
    const bool ch = (v != 0) != (def != 0);
    if (!RowBegin(label, full, ch, help)) return false;
    PushOn(v != 0);
    if (idle) ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * 0.55f);
    if (ImGui::Button(v ? "On##sw" : "Off##sw", ImVec2(Em() * 3.6f, 0.0f))) v = v ? 0 : 1;
    if (idle) ImGui::PopStyleVar();
    PopOn();
    Beside(state, Soft());
    if (RowEnd(label, help, ch)) v = def;
    return v != was;
}
// One of several, side by side (over more lines when they don't fit). names: n labels.
static inline bool Segments(const char *id, int &v, const char *const *names, int n)
{
    bool hit = false;
    const float pad = ImGui::GetStyle().FramePadding.x * 2.0f + Em() * 0.35f, gap = 2.0f;
    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
    for (int i = 0; i < n;)
    {
        int k = i; float sum = 0.0f;
        while (k < n) { const float t = TextW(names[k]) + pad; if (k > i && sum + t + gap * (float)(k - i) > g.ctlW) break; sum += t; k++; }
        const float extra = std::max(0.0f, (g.ctlW - sum - gap * (float)(k - i - 1)) / (float)(k - i));
        if (i) ImGui::SetCursorPosX(g.ctlX);
        for (int j = i; j < k; j++)
        {
            if (j > i) ImGui::SameLine(0.0f, gap);
            PushOn(j == v);
            ImGui::PushID(j);
            if (ImGui::Button(names[j], ImVec2(TextW(names[j]) + pad + extra, 0.0f))) { hit = v != j; v = j; }
            ImGui::PopID();
            PopOn();
        }
        i = k;
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
    return hit;
}
static inline bool Choice(const char *label, int &v, int def, bool full, std::initializer_list<const char *> names, const char *help)
{
    const int was = v;
    const bool ch = v != def;
    if (!RowBegin(label, full, ch, help)) return false;
    Segments("seg", v, names.begin(), (int)names.size());
    if (RowEnd(label, help, ch)) v = def;
    return v != was;
}
static inline bool Slider(const char *label, float &v, float lo, float hi, float def, const char *fmt, bool full, const char *help, float step = 0.0f)
{
    const float was = v;
    const bool ch = std::fabs(v - def) > 0.0005f;
    if (!RowBegin(label, full, ch, help)) return false;
    ImGui::SetNextItemWidth(g.ctlW);
    if (ImGui::SliderFloat("##v", &v, lo, hi, fmt) && step > 0.0f) v = std::round(v / step) * step;
    if (RowEnd(label, help, ch)) v = def;
    return v != was;
}
static inline bool SliderI(const char *label, int &v, int lo, int hi, int def, const char *fmt, bool full, const char *help)
{
    const int was = v;
    const bool ch = v != def;
    if (!RowBegin(label, full, ch, help)) return false;
    ImGui::SetNextItemWidth(g.ctlW);
    ImGui::SliderInt("##v", &v, lo, hi, fmt);
    if (RowEnd(label, help, ch)) v = def;
    return v != was;
}

// ---------------------------------------------------------------- lines and buttons
// A line about the row above it: only while that row is shown.
static inline void NoteC(const ImVec4 &c, const char *fmt, va_list a)
{
    char b[640];
    vsnprintf(b, sizeof(b), fmt, a);
    ImGui::Indent(Em() * 0.8f);
    Wrapped(c, b);
    ImGui::Unindent(Em() * 0.8f);
}
static inline void Note(const char *fmt, ...) { if (!g.vis) return; va_list a; va_start(a, fmt); NoteC(Soft(), fmt, a); va_end(a); }
static inline void Warn(const char *fmt, ...) { if (!g.vis) return; va_list a; va_start(a, fmt); NoteC(kAmber, fmt, a); va_end(a); }
// A line of the section
static inline void Line(bool full, const char *fmt, ...)
{
    if (!Shown(full, false)) return;
    char b[640];
    va_list a; va_start(a, fmt); vsnprintf(b, sizeof(b), fmt, a); va_end(a);
    RowGap();
    Wrapped(ImGui::GetStyle().Colors[ImGuiCol_Text], b);
}
// Buttons one after the other, over more lines when they don't fit. Returns the one clicked, or -1.
static inline int Buttons(bool full, std::initializer_list<const char *> names)
{
    if (!Shown(full, false)) return -1;
    RowGap();
    int hit = -1, i = 0;
    const float w = Avail().x, pad = ImGui::GetStyle().FramePadding.x * 2.0f, gap = Em() * 0.5f;
    float x = 0.0f;
    for (const char *n : names)
    {
        const float t = TextW(n) + pad;
        if (i && x + gap + t <= w) { ImGui::SameLine(0.0f, gap); x += gap + t; }
        else x = t;
        if (ImGui::Button(n)) hit = i;
        i++;
    }
    return hit;
}
}   // namespace ui

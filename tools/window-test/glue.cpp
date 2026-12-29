// The settings window's test: the real Dear ImGui (compiled with its namespace renamed, so ReShade's inline ImGui:: functions
// stay the ones the add-on calls) behind ReShade's function table, with ImVec2 returned as MSVC does, and a small rasterizer.
#define ImGui ImGuiReal
#include "imgui.h"
#include "imgui_internal.h"
#undef ImGui
#include <reshade_overlay.hpp>
#include <cstdio>
#include <vector>
namespace R = ImGuiReal;
static imgui_function_table T;
static ImVec2 *CalcTextSize_(ImVec2 *r, const char *a, const char *b, bool h, float w) { *r = R::CalcTextSize(a, b, h, w); return r; }
static ImVec2 *Avail_(ImVec2 *r) { *r = R::GetContentRegionAvail(); return r; }
static ImVec2 *Pos_(ImVec2 *r) { *r = R::GetCursorScreenPos(); return r; }
static void Trap() { printf("a function of ImGui's table that the test doesn't have was called\n"); fflush(stdout); __builtin_trap(); }
static bool PushedLast = false;
#define F(n) T.n = R::n
void Init(const char *font, float px)
{
    void (**p)() = (void (**)())&T;
    for (size_t i = 0; i < sizeof(T) / sizeof(void *); i++) p[i] = Trap;
    F(GetIO); F(GetStyle); F(IsWindowAppearing); F(EndChild); F(GetFontSize); F(GetFrameHeight); F(GetTextLineHeightWithSpacing); F(GetCursorPosX); F(GetCursorPosY);
    F(SetCursorPosX); F(SetCursorPosY); F(SetCursorScreenPos); F(AlignTextToFramePadding); F(BeginDisabled); F(EndDisabled); F(BeginGroup); F(EndGroup); F(Button);
    F(SmallButton); F(Dummy); F(Indent); F(Unindent); F(IsAnyItemActive); F(IsItemHovered); F(IsKeyDown); F(NewLine); F(PopID); F(PopStyleColor); F(PopStyleVar);
    F(PopTextWrapPos); F(PushTextWrapPos); F(SameLine); F(Separator); F(SetNextItemWidth); F(SetWindowFontScale); F(SliderFloat); F(SliderInt); F(TextUnformatted);
    T.BeginChild = [](const char *a, const ImVec2 &b, ImGuiChildFlags c, ImGuiWindowFlags d) { return R::BeginChild(a, b, c, d); };
    T.PushID = [](const char *a) { R::PushID(a); };
    // the on-screen display
    F(End); F(GetWindowWidth); F(GetWindowHeight); F(SetNextWindowBgAlpha); F(TextV); F(TextDisabledV);
    T.Begin = [](const char *a, bool *b, ImGuiWindowFlags c) { return R::Begin(a, b, c); };
    T.SetNextWindowPos = [](const ImVec2 &a, ImGuiCond b, const ImVec2 &c) { R::SetNextWindowPos(a, b, c); };
    T.TextColoredV = [](const ImVec4 &a, const char *f, va_list v) { R::TextColoredV(a, f, v); };
    T.GetWindowPos = (decltype(T.GetWindowPos))(void *)+[](ImVec2 *r) { *r = R::GetWindowPos(); return r; };
    T.PushID4 = [](int a) { R::PushID(a); };
    T.PushStyleColor2 = [](ImGuiCol a, const ImVec4 &b) { R::PushStyleColor(a, b); };
    T.PushStyleVar = [](ImGuiStyleVar a, float b) { R::PushStyleVar(a, b); };
    T.PushStyleVar2 = [](ImGuiStyleVar a, const ImVec2 &b) { R::PushStyleVar(a, b); };
    T.CalcTextSize = (decltype(T.CalcTextSize))(void *)CalcTextSize_;
    T.GetContentRegionAvail = (decltype(T.GetContentRegionAvail))(void *)Avail_;
    T.GetCursorScreenPos = (decltype(T.GetCursorScreenPos))(void *)Pos_;
    imgui_function_table_instance() = &T;
    R::CreateContext();
    ImGuiIO &io = R::GetIO();
    io.IniFilename = nullptr;
    io.Fonts->AddFontFromFileTTF(font, px);
    unsigned char *a; int w, h;
    io.Fonts->GetTexDataAsAlpha8(&a, &w, &h);
    io.DeltaTime = 1.0f / 60.0f;
}
void Frame(int w, int h, float mx, float my, bool down, float wheel, void (*draw)())
{
    ImGuiIO &io = R::GetIO();
    io.DisplaySize = ImVec2((float)w, (float)h);
    io.AddMousePosEvent(mx, my); io.AddMouseButtonEvent(0, down); if (wheel != 0.0f) io.AddMouseWheelEvent(0, wheel);
    R::NewFrame();
    R::SetNextWindowPos(ImVec2(0, 0)); R::SetNextWindowSize(ImVec2((float)w, (float)h));
    R::Begin("BFI Presenter", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings);
    draw();
    R::End();
    R::Render();
}
void Key(int k, bool d) { R::GetIO().AddKeyEvent((ImGuiKey)k, d); }
int Errors() { return R::GetCurrentContext()->WithinEndChildID; }
// Where a button is (its ID can't be asked for by its text from here): the text's place on the screen, found in the draw data by the test's own log
void Save(const char *path, int w, int h)
{
    ImDrawData *dd = R::GetDrawData();
    std::vector<float> px(w * h * 3, 0.0f);
    unsigned char *a; int tw, th;
    R::GetIO().Fonts->GetTexDataAsAlpha8(&a, &tw, &th);
    for (int n = 0; n < dd->CmdListsCount; n++)
    {
        const ImDrawList *l = dd->CmdLists[n];
        for (const ImDrawCmd &c : l->CmdBuffer)
            for (unsigned i = 0; i + 2 < c.ElemCount; i += 3)
            {
                const ImDrawVert *v[3];
                for (int k = 0; k < 3; k++) v[k] = &l->VtxBuffer[l->IdxBuffer[c.IdxOffset + i + k] + c.VtxOffset];
                const float d = (v[1]->pos.x - v[0]->pos.x) * (v[2]->pos.y - v[0]->pos.y) - (v[2]->pos.x - v[0]->pos.x) * (v[1]->pos.y - v[0]->pos.y);
                if (d == 0.0f) continue;
                auto mn = [&](float ImVec2::*m) { float r = v[0]->pos.*m; for (int k = 1; k < 3; k++) if (v[k]->pos.*m < r) r = v[k]->pos.*m; return r; };
                auto mx = [&](float ImVec2::*m) { float r = v[0]->pos.*m; for (int k = 1; k < 3; k++) if (v[k]->pos.*m > r) r = v[k]->pos.*m; return r; };
                int x0 = (int)ImMax(mn(&ImVec2::x), c.ClipRect.x), x1 = (int)ImMin(ImMin(mx(&ImVec2::x) + 1, c.ClipRect.z), (float)w);
                int y0 = (int)ImMax(mn(&ImVec2::y), c.ClipRect.y), y1 = (int)ImMin(ImMin(mx(&ImVec2::y) + 1, c.ClipRect.w), (float)h);
                for (int y = ImMax(y0, 0); y < y1; y++) for (int x = ImMax(x0, 0); x < x1; x++)
                {
                    const float X = x + 0.5f, Y = y + 0.5f;
                    const float b1 = ((X - v[0]->pos.x) * (v[2]->pos.y - v[0]->pos.y) - (v[2]->pos.x - v[0]->pos.x) * (Y - v[0]->pos.y)) / d;
                    const float b2 = ((v[1]->pos.x - v[0]->pos.x) * (Y - v[0]->pos.y) - (X - v[0]->pos.x) * (v[1]->pos.y - v[0]->pos.y)) / d;
                    const float b0 = 1 - b1 - b2;
                    if (b0 < 0 || b1 < 0 || b2 < 0) continue;
                    const float U = (b0 * v[0]->uv.x + b1 * v[1]->uv.x + b2 * v[2]->uv.x) * tw, V = (b0 * v[0]->uv.y + b1 * v[1]->uv.y + b2 * v[2]->uv.y) * th;
                    const float t = a[ImClamp((int)V, 0, th - 1) * tw + ImClamp((int)U, 0, tw - 1)] / 255.0f;
                    auto ch = [&](int s) { return (b0 * ((v[0]->col >> s) & 255) + b1 * ((v[1]->col >> s) & 255) + b2 * ((v[2]->col >> s) & 255)) / 255.0f; };
                    const float al = ch(24) * t;
                    float *p = &px[(y * w + x) * 3];
                    for (int k = 0; k < 3; k++) p[k] = p[k] * (1 - al) + ch(k * 8) * al;
                }
            }
    }
    FILE *f = fopen(path, "wb");
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (float v : px) fputc((int)(ImClamp(v, 0.0f, 1.0f) * 255 + 0.5f), f);
    fclose(f);
}

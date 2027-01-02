// ============================================================================
// BFI Presenter -- frame warp's ease off when the controller and mouse let go (shared by the DX add-on and the Vulkan
// layer, 64-bit). Copyright (C) 2026 artzox -- GPL-3.0-or-later.
// Needs from the host, before it is included: Now(), LOGI(...), InlineHook64().
// ============================================================================
#pragma once
#ifdef _WIN64
#include <setupapi.h>
// FrameWarpInputEase (1.0.64, off by default): when the sticks are let go and the mouse rests, a filled flash is moved
// less and less, before the game's frames show the camera slowing. The mouse is read where the game reads its raw input
// (GetRawInputData / GetRawInputBuffer), a controller where the game reads XInput, and a DualSense directly (below).
namespace cin
{
static std::atomic<int> g_want{0};                              // set by the host each tick: FrameWarpInputEase is on
static void Want(int on) { g_want.store(on ? 1 : 0); }
static bool g_tried = false;
static std::atomic<double> g_activeT{0.0};                      // the last time a stick was held or the mouse moved
static std::atomic<int> g_anyInput{0};                           // 1 controller read, 2 mouse moved (bits)
static std::atomic<double> g_reverseT{0.0};                      // t7: the last time the right stick was flicked the other way
static std::atomic<long> g_reverses{0}, g_pullBacks{0};
static HANDLE g_seen[64] = {}; static int g_seenI = 0; static SRWLOCK g_seenLk = SRWLOCK_INIT;
typedef UINT (WINAPI *PFN_GRID)(HRAWINPUT, UINT, LPVOID, PUINT, UINT);
typedef UINT (WINAPI *PFN_GRIB)(PRAWINPUT, PUINT, UINT);
typedef DWORD (WINAPI *PFN_XIGS)(DWORD, void *);
static PFN_GRID o_GRID = nullptr; static PFN_GRIB o_GRIB = nullptr; static PFN_XIGS o_XIGS = nullptr;
static void AddMouse(const RAWMOUSE &m)
{
    if (m.usFlags & MOUSE_MOVE_ABSOLUTE) return;
    if (m.lLastX == 0 && m.lLastY == 0) return;
    // t6: only a real move counts as active -- a mouse resting on the desk sends a count now and then (Oblivion: about 9 a
    // second while the controller was used), which kept the ease from ever starting. 4 counts within 50 ms.
    static double winT = 0.0; static long winSum = 0;
    const double t = Now();
    if (t - winT > 0.05) { winT = t; winSum = 0; }
    winSum += labs(m.lLastX) + labs(m.lLastY);
    if (winSum >= 4) { g_activeT.store(t); g_anyInput.fetch_or(2); }
}
static bool FirstRead(HANDLE h)
{
    AcquireSRWLockExclusive(&g_seenLk);
    for (HANDLE s : g_seen) if (s == h) { ReleaseSRWLockExclusive(&g_seenLk); return false; }
    g_seen[g_seenI] = h; g_seenI = (g_seenI + 1) % 64;
    ReleaseSRWLockExclusive(&g_seenLk);
    return true;
}
static UINT WINAPI hk_GRID(HRAWINPUT h, UINT cmd, LPVOID data, PUINT size, UINT hs)
{
    const UINT r = o_GRID(h, cmd, data, size, hs);
    if (cmd == RID_INPUT && data && r != (UINT)-1 && r >= sizeof(RAWINPUTHEADER))
    {
        const RAWINPUT *ri = (const RAWINPUT *)data;
        if (ri->header.dwType == RIM_TYPEMOUSE && FirstRead((HANDLE)h)) AddMouse(ri->data.mouse);
    }
    return r;
}
static UINT WINAPI hk_GRIB(PRAWINPUT data, PUINT size, UINT hs)
{
    const UINT n = o_GRIB(data, size, hs);
    if (data && n != (UINT)-1 && n > 0 && n < 4096)
    {
        const RAWINPUT *ri = data;
        for (UINT i = 0; i < n; i++)
        {
            if (ri->header.dwType == RIM_TYPEMOUSE) AddMouse(ri->data.mouse);
            ri = (const RAWINPUT *)((const BYTE *)ri + ((ri->header.dwSize + sizeof(void *) - 1) & ~(sizeof(void *) - 1)));
        }
    }
    return n;
}
// t7: the right stick (the camera) counts as held only while it isn't being pulled back -- well below its highest in the
// last 100 ms is letting go, before it is back in the middle -- and flicking it the other way is a reversal. t9: one of these
// for XInput and one for a DualSense read directly. Sticks from -1 to 1.
struct StickTrack
{
    double hT[16] = {}, hM[16] = {}; int hI = 0;
    double heldSignT = 0.0; int heldSign = 0;
    void Add(double rx, double ry, double lx, double ly)
    {
        const double now = Now(), mr = std::max(fabs(rx), fabs(ry));
        hT[hI] = now; hM[hI] = mr; hI = (hI + 1) % 16;
        double peak = 0.0;
        for (int i = 0; i < 16; i++) if (now - hT[i] < 0.1 && hM[i] > peak) peak = hM[i];
        const bool releasing = mr < peak - 0.25 && mr < peak * 0.5;   // 1.0.80 t22: and below half of it -- easing a turn isn't letting go
        if (fabs(rx) >= 0.4)
        {
            const int sg = rx > 0 ? 1 : -1;
            if (heldSign != 0 && sg != heldSign && now - heldSignT < 0.3) { g_reverseT.store(now); g_reverses.fetch_add(1); }
            heldSign = sg; heldSignT = now;
        }
        if (releasing && mr >= 0.15) g_pullBacks.fetch_add(1);
        const bool camHeld = mr >= 0.15 && !releasing;
        const bool moveHeld = fabs(lx) >= 0.15 || fabs(ly) >= 0.15;
        if (camHeld || moveHeld) g_activeT.store(now);
    }
};
static void PadState(DWORD r, DWORD idx, void *st);
static PFN_XIGS o_XIGSn[4] = {};
static DWORD WINAPI hk_XIGS(DWORD idx, void *st) { const DWORD r = o_XIGS(idx, st); PadState(r, idx, st); return r; }
static DWORD WINAPI hk_XIGS1(DWORD idx, void *st) { const DWORD r = o_XIGSn[1](idx, st); PadState(r, idx, st); return r; }
static DWORD WINAPI hk_XIGS2(DWORD idx, void *st) { const DWORD r = o_XIGSn[2](idx, st); PadState(r, idx, st); return r; }
static DWORD WINAPI hk_XIGS3(DWORD idx, void *st) { const DWORD r = o_XIGSn[3](idx, st); PadState(r, idx, st); return r; }
static void PadState(DWORD r, DWORD idx, void *st)
{
    if (r == 0 && st && idx == 0)
    {
        const SHORT *th = (const SHORT *)((const BYTE *)st + 4 + 2 + 2 + 4);   // XINPUT_STATE: packet, buttons, triggers, LX LY RX RY
        const SHORT *ls = th - 2;                                           // the left stick (moving the player)
        g_anyInput.fetch_or(1);
        static StickTrack xi; xi.Add(th[0] / 32767.0, th[1] / 32767.0, ls[0] / 32767.0, ls[1] / 32767.0);
    }
}
// t9: a DualSense (or DualSense Edge, DualShock 4) read directly, for games that read it as itself and not through XInput
// (a native DualSense; also the DS5Dongle, which shows up as a DualSense). Windows hands every program that opens the
// controller its own copy of each input report, so this takes nothing from the game; read only -- nothing is sent to it.
// A thread of its own waits on the reports; it lets go of the controller while the ease (and the probe) are off.
typedef BOOLEAN (WINAPI *PFN_HidGuid)(GUID *);
typedef void (WINAPI *PFN_HidGuidV)(GUID *);
struct HidAttr { ULONG Size; USHORT VendorID, ProductID, VersionNumber; };
typedef BOOLEAN (WINAPI *PFN_HidAttr)(HANDLE, HidAttr *);
typedef HDEVINFO (WINAPI *PFN_SdGCD)(const GUID *, PCSTR, HWND, DWORD);
typedef BOOL (WINAPI *PFN_SdEDI)(HDEVINFO, PSP_DEVINFO_DATA, const GUID *, DWORD, PSP_DEVICE_INTERFACE_DATA);
typedef BOOL (WINAPI *PFN_SdGDID)(HDEVINFO, PSP_DEVICE_INTERFACE_DATA, PSP_DEVICE_INTERFACE_DETAIL_DATA_A, DWORD, PDWORD, PSP_DEVINFO_DATA);
typedef BOOL (WINAPI *PFN_SdDDIL)(HDEVINFO);
static std::atomic<int> g_dsKind{0};                             // 0 none, then 1 DualSense, 2 DualSense Edge, 3 DualShock 4 (+10 Bluetooth)
static HANDLE OpenSony(int *kind, bool *bt)
{
    static HMODULE hid = LoadLibraryA("hid.dll"), sa = LoadLibraryA("setupapi.dll");
    if (!hid || !sa) return INVALID_HANDLE_VALUE;
    static PFN_HidGuidV hg = (PFN_HidGuidV)GetProcAddress(hid, "HidD_GetHidGuid");
    static PFN_HidAttr ha = (PFN_HidAttr)GetProcAddress(hid, "HidD_GetAttributes");
    static PFN_SdGCD gcd = (PFN_SdGCD)GetProcAddress(sa, "SetupDiGetClassDevsA");
    static PFN_SdEDI edi = (PFN_SdEDI)GetProcAddress(sa, "SetupDiEnumDeviceInterfaces");
    static PFN_SdGDID gdid = (PFN_SdGDID)GetProcAddress(sa, "SetupDiGetDeviceInterfaceDetailA");
    static PFN_SdDDIL ddil = (PFN_SdDDIL)GetProcAddress(sa, "SetupDiDestroyDeviceInfoList");
    if (!hg || !ha || !gcd || !edi || !gdid || !ddil) return INVALID_HANDLE_VALUE;
    GUID g; hg(&g);
    HDEVINFO di = gcd(&g, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (di == INVALID_HANDLE_VALUE) return INVALID_HANDLE_VALUE;
    HANDLE found = INVALID_HANDLE_VALUE;
    SP_DEVICE_INTERFACE_DATA ifd; ifd.cbSize = sizeof(ifd);
    for (DWORD i = 0; found == INVALID_HANDLE_VALUE && edi(di, nullptr, &g, i, &ifd); i++)
    {
        alignas(8) char buf[1024];
        PSP_DEVICE_INTERFACE_DETAIL_DATA_A d = (PSP_DEVICE_INTERFACE_DETAIL_DATA_A)buf;
        d->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A);
        if (!gdid(di, &ifd, d, sizeof(buf), nullptr, nullptr)) continue;
        char low[1024]; size_t n = 0;
        for (; d->DevicePath[n] && n < sizeof(low) - 1; n++) low[n] = (char)tolower((unsigned char)d->DevicePath[n]);
        low[n] = 0;
        if (!strstr(low, "054c")) continue;                      // Sony only: nothing else is opened
        HANDLE h = CreateFileA(d->DevicePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        HidAttr a = {}; a.Size = sizeof(a);
        int k = 0;
        if (ha(h, &a) && a.VendorID == 0x054C)
            k = a.ProductID == 0x0CE6 ? 1 : a.ProductID == 0x0DF2 ? 2 : (a.ProductID == 0x05C4 || a.ProductID == 0x09CC) ? 3 : 0;
        if (!k) { CloseHandle(h); continue; }
        *kind = k; *bt = strstr(low, "{00001124") != nullptr || strstr(low, "_vid&0002") != nullptr;
        found = h;
    }
    ddil(di);
    return found;
}
static DWORD WINAPI DsThread(void *)
{
    static StickTrack ds;
    int lastLogged = -1;
    for (;;)
    {
        if (!g_want.load()) { Sleep(500); continue; }
        int kind = 0; bool bt = false;
        HANDLE h = OpenSony(&kind, &bt);
        if (h == INVALID_HANDLE_VALUE)
        {
            if (lastLogged != 0) { lastLogged = 0; LOGI("BFI Presenter: controller input (test): no DualSense or DualShock 4 found to read directly (looked again every 3 s)"); }
            Sleep(3000); continue;
        }
        static const char *names[4] = { "", "DualSense", "DualSense Edge", "DualShock 4" };
        const int code = kind + (bt ? 10 : 0);
        if (lastLogged != code) { lastLogged = code; LOGI("BFI Presenter: controller input (test): %s over %s found, read directly (read only)", names[kind], bt ? "Bluetooth" : "USB"); }
        g_dsKind.store(code);
        unsigned char r[600]; long reads = 0;
        for (;;)
        {
            if (!g_want.load()) break;
            DWORD got = 0;
            if (!ReadFile(h, r, sizeof(r), &got, nullptr)) break;   // unplugged or turned off: looked for again
            int o = -1;                                          // where the left stick's x is
            if (r[0] == 0x01 && got >= 5) o = 1;                 // USB (both), Bluetooth before the game asks for full reports
            else if (r[0] == 0x31 && got >= 6 && kind != 3) o = 2;   // DualSense over Bluetooth
            else if (r[0] == 0x11 && got >= 7 && kind == 3) o = 3;   // DualShock 4 over Bluetooth
            if (o < 0) continue;
            const double lx = (r[o] - 128) / 127.5, ly = (r[o + 1] - 128) / 127.5, rx = (r[o + 2] - 128) / 127.5, ry = (r[o + 3] - 128) / 127.5;
            ds.Add(rx, ry, lx, ly);
            if (++reads == 50) g_anyInput.fetch_or(4);           // a steady stream of reports, not one stray
        }
        CloseHandle(h);
        g_dsKind.store(0);
        Sleep(1000);
    }
    return 0;
}
// t8: every XInput DLL the game has loaded, also one loaded later (The Witcher 3: its controller wasn't read)
static void HookPads()
{
    static bool done[4] = {};
    static const char *dlls[4] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll", "xinputuap.dll" };
    static void *hooks[4] = { (void *)&hk_XIGS, (void *)&hk_XIGS1, (void *)&hk_XIGS2, (void *)&hk_XIGS3 };
    for (int i = 0; i < 4; i++)
    {
        if (done[i]) continue;
        HMODULE m = GetModuleHandleA(dlls[i]);
        if (!m) continue;
        done[i] = true;
        void *p = (void *)GetProcAddress(m, "XInputGetState");
        char why[96] = "not exported";
        void *orig = p ? InlineHook64(p, hooks[i], why, sizeof(why)) : nullptr;
        if (orig) { if (i == 0) o_XIGS = (PFN_XIGS)orig; else o_XIGSn[i] = (PFN_XIGS)orig; }
        LOGI("BFI Presenter: controller input (test): %s XInputGetState %s%s%s", dlls[i], orig ? "hooked" : "not hooked", orig ? "" : " -- ", orig ? "" : why);
    }
}
static void Install()
{
    if (g_tried) return;
    if (!g_want.load()) return;               // checked again until one of them is on
    g_tried = true;
    char list[300] = "";
    auto hook = [&](HMODULE m, const char *fn, void *h, void **o) {
        void *p = m ? (void *)GetProcAddress(m, fn) : nullptr;
        char why[96] = "not found";
        void *orig = p ? InlineHook64(p, h, why, sizeof(why)) : nullptr;
        if (orig) *o = orig;
        char one[140]; snprintf(one, sizeof(one), "%s%s %s%s%s", list[0] ? "; " : "", fn, orig ? "hooked" : "not hooked", orig ? "" : " -- ", orig ? "" : why);
        strncat(list, one, sizeof(list) - strlen(list) - 1);
    };
    HMODULE u = GetModuleHandleA("user32.dll");
    hook(u, "GetRawInputData", (void *)&hk_GRID, (void **)&o_GRID);
    hook(u, "GetRawInputBuffer", (void *)&hk_GRIB, (void **)&o_GRIB);
    HookPads();                                                  // XInput: each DLL, now and when loaded later (Tick)
    CloseHandle(CreateThread(nullptr, 0, &DsThread, nullptr, 0, nullptr));   // t9: a DualSense read directly
    LOGI("BFI Presenter: frame warp, ease off on letting go: %s", list);
}
// FrameWarpInputEase: 1 while a stick is held or the mouse moves (and for 20 ms after), then falling off with the time
// constant given -- the game's camera slows on its own after that, and moving a filled flash at the old speed overshoots
static std::atomic<long> g_easeN{0}, g_easeLess{0}, g_easeNone{0}, g_easeUnknown{0}; static std::atomic<double> g_easeSum{0.0};
// 1.0.80 t22: only the moment of letting go. It used to stay at nothing for as long as the sticks rested (up to 3 s): with
// the picture still moving (a camera that follows, the character walking on, a cutscene) every flash in between repeated the
// frame, and the movement came back in one jump (Hellraiser: a quarter of the flashes while playing). Now it falls for 2.5
// times `ms` (150 ms by default) -- by then the game's own frames show the camera slowing -- and comes back over as long again.
static double EaseCurve(double idle, double t)
{
    if (idle <= 0.0) return 1.0;
    const double hold = 2.5 * t;
    if (idle <= hold) return exp(-idle / t);
    const double low = exp(-2.5);
    return std::min(1.0, low + (1.0 - low) * (idle - hold) / hold);
}
// ... and it never comes back faster than from nothing to full in 100 ms
static double EaseRise(double f, double last, double dt) { return dt >= 0.0 && dt < 0.25 ? std::min(f, last + dt / 0.1) : f; }
static float EaseFactor(float ms)
{
    static double lastT = -1.0, lastF = 1.0;
    auto Out = [&](double f, double t) { f = EaseRise(f, lastF, t - lastT); lastT = t; lastF = f; return f; };
    g_easeN.fetch_add(1);
    if (!g_anyInput.load()) { g_easeNone.fetch_add(1); return 1.0f; }   // no input read yet: nothing known
    const double now = Now();
    // t7: the stick flicked the other way: no move past the frame for 100 ms (the old direction would overshoot hardest)
    if (now - g_reverseT.load() < 0.1) { g_easeLess.fetch_add(1); Out(0.0, now); return 0.0f; }
    const double idle = now - g_activeT.load() - 0.020;
    // t8: no stick held or mouse moved for 3 s: the input used isn't one this reads (The Witcher 3: the mouse touched once,
    // its controller not read, every flash eased to nothing) -- left alone
    if (idle > 3.0) { g_easeUnknown.fetch_add(1); g_easeSum.store(g_easeSum.load() + 1.0); return 1.0f; }
    const float f = (float)Out(EaseCurve(idle, ms / 1000.0), now);
    if (f < 0.99f) g_easeLess.fetch_add(1);
    g_easeSum.store(g_easeSum.load() + f);
    return f;
}
// every 10 s while it is on (and only when it was asked for this window): how many moved flashes it eased off
static void EaseLog()
{
    static double lastT = 0.0; static int logs = 0;
    const double t = Now();
    if (lastT == 0.0) { lastT = t; return; }
    if (t - lastT < 10.0) return;
    lastT = t;
    const long n = g_easeN.exchange(0), less = g_easeLess.exchange(0), none = g_easeNone.exchange(0);
    const double sum = g_easeSum.exchange(0.0);
    if (n == 0 || logs >= 90) return;
    logs++;
    LOGI("BFI Presenter: frame warp, ease off on letting go (test): last 10 s: %ld moved flashes, %ld of them eased off (average move %.0f%% of the "
         "usual)%s, %ld left alone (no input seen for 3 s); stick flicked the other way %ld times, pulled back (reads) %ld; input: controller %s%s, mouse %s", n, less,
         n ? 100.0 * (sum + none) / n : 100.0, none ? ", no input read yet for some" : "", g_easeUnknown.exchange(0), g_reverses.exchange(0), g_pullBacks.exchange(0),
         (g_anyInput.load() & 5) ? "read" : "not read",
         (g_anyInput.load() & 4) ? ((g_anyInput.load() & 1) ? " (XInput and directly)" : " (directly)") : "", (g_anyInput.load() & 2) ? "moved" : "not moved");
}
static void Retry() { if (g_tried) { static double lastT = 0.0; const double t = Now(); if (t - lastT > 2.0) { lastT = t; HookPads(); } } }
}   // namespace cin
#endif

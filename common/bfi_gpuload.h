// BFI Presenter -- how busy the GPU is, shared by the DX add-on and the Vulkan layer (1.0.57).
//
// Windows' own GPU counters (pdh.dll, "GPU Engine(*)\Utilization Percentage": what Task Manager shows), read on a helper
// thread about once a second, never on the presenter's: one read of all the engine counters can take a few ms.
// Each instance is one engine of one GPU used by one process ("pid_1234_luid_0x..._0x..._phys_0_eng_0_engtype_3D"); an
// engine's load is the sum over the processes using it, the GPU's load the busiest of its graphics and compute engines
// (copy, video and security engines left out). Only the GPU the game renders on counts (its LUID; any GPU until it is
// known). The game's own share is the same sum over its process alone.
// pdh.dll is loaded on the first read; if it or the counter isn't there (some systems turn performance counters off),
// the load stays unknown (-1) and the overlay doesn't mention it.
#pragma once
#ifdef _WIN32
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <map>
#include <mutex>
#include <string>
#include <vector>

class GpuLoad
{
public:
    // Called once the GPU the game renders on is known.
    void SetRenderGpu(LUID luid)
    {
        std::lock_guard<std::mutex> l(m_);
        luid_ = luid; haveLuid_ = true;
    }
    // Helper thread, as often as it likes: reads about once a second. log(level 0 info / 1 warning, text).
    template <class LogFn> void Tick(LogFn log)
    {
        const DWORD now = GetTickCount();
        if (state_ == 2 || (lastTick_ && now - lastTick_ < 950)) return;
        lastTick_ = now;
        ReadClock(log);
        if (state_ == 0)
        {
            state_ = Open() ? 1 : 2;
            if (state_ == 2) log(0, "GPU load not available (Windows' GPU performance counters can't be read)");
            return;   // a rate counter needs two reads
        }
        if (collect_(q_) != ERROR_SUCCESS) { if (++fails_ > 30) { state_ = 2; log(0, "GPU load: Windows' GPU counters stopped answering"); } return; }
        DWORD size = 0, count = 0;
        if (getArray_(c_, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, nullptr) != (PDH_STATUS)PDH_MORE_DATA || !size) return;
        buf_.resize(size + 64);
        PDH_FMT_COUNTERVALUE_ITEM_W *items = (PDH_FMT_COUNTERVALUE_ITEM_W *)buf_.data();
        if (getArray_(c_, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, items) != ERROR_SUCCESS) return;
        LUID want = {}; bool haveLuid;
        { std::lock_guard<std::mutex> l(m_); want = luid_; haveLuid = haveLuid_; }
        wchar_t luidTag[48] = L"";
        if (haveLuid) swprintf(luidTag, 48, L"luid_0x%08X_0x%08X", (unsigned)want.HighPart, (unsigned)want.LowPart);
        const DWORD pid = GetCurrentProcessId();
        std::map<std::wstring, double> all, own;   // engine -> load
        for (DWORD i = 0; i < count; i++)
        {
            const wchar_t *n = items[i].szName;
            if (!n || items[i].FmtValue.CStatus != ERROR_SUCCESS) continue;
            const wchar_t *et = wcsstr(n, L"engtype_");
            if (!et) continue;
            et += 8;
            if (wcsncmp(et, L"3D", 2) && wcsncmp(et, L"Compute", 7) && wcsncmp(et, L"Graphics", 8)) continue;
            if (haveLuid && !wcsstr(n, luidTag)) continue;
            const wchar_t *lu = wcsstr(n, L"luid_");
            if (!lu) continue;
            const std::wstring eng(lu);                     // luid_..._phys_0_eng_0_engtype_3D
            const double v = items[i].FmtValue.doubleValue;
            all[eng] += v;
            if (wcsncmp(n, L"pid_", 4) == 0 && (DWORD)wcstoul(n + 4, nullptr, 10) == pid) own[eng] += v;
        }
        double tot = 0.0, game = 0.0;
        for (auto &e : all) tot = e.second > tot ? e.second : tot;
        for (auto &e : own) game = e.second > game ? e.second : game;
        total_.store(tot > 100.0 ? 100.0 : tot);
        game_.store(game > 100.0 ? 100.0 : game);
        fails_ = 0;
        if (!logged_) { logged_ = true; char b[96]; snprintf(b, sizeof(b), "GPU load read from Windows' counters (%.0f %% now)", tot); log(0, b); }
    }
    // Percent, or -1 when unknown.
    double Total() const { return total_.load(); }
    double Game()  const { return game_.load(); }
    // 1.0.79 t34: how fast the GPU runs against the fastest seen while busy in the last minutes (NVIDIA, through nvml.dll of the driver), 1 when unknown.
    // Under a frame rate cap the GPU lowers its clock until it is busy nearly all the time: "99 %" at 2/3 of the clock is no full GPU. Clocks lowered
    // by the power limit or the temperature aren't room: 1 then. A fifth is left out (work that waits on memory doesn't speed up with the clock).
    double Clock() const { return clock_.load(); }
    int Mhz() const { return mhz_.load(); }
    int MaxMhz() const { return maxMhz_.load(); }

private:
    template <class LogFn> void ReadClock(LogFn log)
    {
        typedef int (*PFN_V)(); typedef int (*PFN_Count)(unsigned *); typedef int (*PFN_Handle)(unsigned, void **);
        if (nv_ == 0)
        {
            nv_ = 2;
            HMODULE m = LoadLibraryA("nvml.dll");
            if (!m) return;
            PFN_V init = (PFN_V)(void *)GetProcAddress(m, "nvmlInit_v2");
            PFN_Count cnt = (PFN_Count)(void *)GetProcAddress(m, "nvmlDeviceGetCount_v2");
            PFN_Handle hnd = (PFN_Handle)(void *)GetProcAddress(m, "nvmlDeviceGetHandleByIndex_v2");
            nvClock_ = (PFN_Clock)(void *)GetProcAddress(m, "nvmlDeviceGetClockInfo");
            nvWhy_ = (PFN_Why)(void *)GetProcAddress(m, "nvmlDeviceGetCurrentClocksThrottleReasons");
            unsigned c = 0;
            if (!init || !cnt || !hnd || !nvClock_ || !nvWhy_ || init() != 0 || cnt(&c) != 0 || c != 1 || hnd(0, &nvDev_) != 0 || !nvDev_) return;
            nv_ = 1;
            log(0, "GPU clock read from the driver (nvml.dll)");
        }
        if (nv_ != 1) return;
        unsigned mhz = 0; unsigned long long why = 0;
        if (nvClock_(nvDev_, 0, &mhz) != 0 || mhz == 0 || nvWhy_(nvDev_, &why) != 0) { clock_.store(1.0); mhz_.store(0); return; }
        const bool limited = (why & 0xECull) != 0;           // power cap, slowdown, thermal, power brake
        if (total_.load() >= 60.0 && (double)mhz > max_) max_ = mhz;
        else max_ *= 0.9998;                                 // forgotten slowly (about 11 % in 10 minutes)
        const double r = max_ > 0.0 ? (double)mhz / max_ : 1.0;
        clock_.store(limited || r > 0.97 || r <= 0.0 ? 1.0 : 1.0 - 0.8 * (1.0 - r));
        mhz_.store((int)mhz); maxMhz_.store((int)(max_ + 0.5));
    }
    typedef int (*PFN_Clock)(void *, int, unsigned *);
    typedef int (*PFN_Why)(void *, unsigned long long *);
    PFN_Clock nvClock_ = nullptr; PFN_Why nvWhy_ = nullptr;
    void *nvDev_ = nullptr;
    int nv_ = 0;                    // 0 not tried, 1 reading, 2 not available
    double max_ = 0.0;
    std::atomic<double> clock_{1.0};
    std::atomic<int> mhz_{0}, maxMhz_{0};
    typedef PDH_STATUS (WINAPI *PFN_Open)(LPCWSTR, DWORD_PTR, PDH_HQUERY *);
    typedef PDH_STATUS (WINAPI *PFN_Add)(PDH_HQUERY, LPCWSTR, DWORD_PTR, PDH_HCOUNTER *);
    typedef PDH_STATUS (WINAPI *PFN_Collect)(PDH_HQUERY);
    typedef PDH_STATUS (WINAPI *PFN_Array)(PDH_HCOUNTER, DWORD, LPDWORD, LPDWORD, PPDH_FMT_COUNTERVALUE_ITEM_W);
    bool Open()
    {
        HMODULE h = LoadLibraryA("pdh.dll");
        if (!h) return false;
        PFN_Open open = (PFN_Open)(void *)GetProcAddress(h, "PdhOpenQueryW");
        PFN_Add add = (PFN_Add)(void *)GetProcAddress(h, "PdhAddEnglishCounterW");
        collect_ = (PFN_Collect)(void *)GetProcAddress(h, "PdhCollectQueryData");
        getArray_ = (PFN_Array)(void *)GetProcAddress(h, "PdhGetFormattedCounterArrayW");
        if (!open || !add || !collect_ || !getArray_) return false;
        if (open(nullptr, 0, &q_) != ERROR_SUCCESS) return false;
        if (add(q_, L"\\GPU Engine(*)\\Utilization Percentage", 0, &c_) != ERROR_SUCCESS) return false;
        return collect_(q_) == ERROR_SUCCESS;
    }
    std::mutex m_;
    LUID luid_ = {};
    bool haveLuid_ = false;
    int state_ = 0;                 // 0 not opened, 1 reading, 2 not available
    int fails_ = 0;
    bool logged_ = false;
    DWORD lastTick_ = 0;
    PDH_HQUERY q_ = nullptr;
    PDH_HCOUNTER c_ = nullptr;
    PFN_Collect collect_ = nullptr;
    PFN_Array getArray_ = nullptr;
    std::vector<unsigned char> buf_;
    std::atomic<double> total_{-1.0}, game_{-1.0};
};
#endif

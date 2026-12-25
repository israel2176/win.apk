// vsync_clock.cpp -- see vsync_clock.h.
#include "vsync_clock.h"

#include <windows.h>
#include <dwmapi.h>

#include <atomic>
#include <mutex>

namespace winapk::host {

namespace {

std::atomic<HWND> g_window{nullptr};
std::atomic<bool> g_measure{true};

int64_t to_ns(uint64_t ticks) {
    static const uint64_t freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<uint64_t>(f.QuadPart);
    }();
    return static_cast<int64_t>(ticks / freq * 1'000'000'000ULL + ticks % freq * 1'000'000'000ULL / freq);
}

VsyncClock measure(HWND hwnd) {
    MONITORINFOEXW monitor{};
    monitor.cbSize = sizeof monitor;
    DEVMODEW mode{};
    mode.dmSize = sizeof mode;
    int hz = 0;
    if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor) &&
        EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode)) {
        hz = static_cast<int>(mode.dmDisplayFrequency);
    }
    using Timing = HRESULT(WINAPI*)(HWND, DWM_TIMING_INFO*);
    static const HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    static const auto timing =
        dwm ? reinterpret_cast<Timing>(reinterpret_cast<void*>(GetProcAddress(dwm, "DwmGetCompositionTimingInfo")))
            : nullptr;
    DWM_TIMING_INFO info{};
    info.cbSize = sizeof info;
    if (!timing || FAILED(timing(nullptr, &info))) return VsyncClock::of(hz, 0, 0);
    return VsyncClock::of(hz, to_ns(info.qpcRefreshPeriod), to_ns(info.qpcVBlank));
}

}  // namespace

VsyncClock vsync_clock() {
    static std::mutex lock;
    static VsyncClock clock;
    static int64_t measured_ns = 0;
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    const int64_t now = to_ns(static_cast<uint64_t>(c.QuadPart));
    std::lock_guard<std::mutex> hold(lock);
    if (!g_measure.exchange(false) && now - measured_ns < 500'000'000) return clock;
    measured_ns = now;
    const HWND hwnd = g_window.load();
    clock = hwnd ? measure(hwnd) : VsyncClock{};
    return clock;
}

void vsync_clock_window(void* hwnd) {
    if (g_window.exchange(static_cast<HWND>(hwnd)) != hwnd) g_measure = true;
}

}  // namespace winapk::host

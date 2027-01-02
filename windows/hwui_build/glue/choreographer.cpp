// choreographer.cpp -- the AChoreographer and ADisplay HWUI's render thread asks for.
//
// On Android the render thread's AChoreographer gets the display's vsync from SurfaceFlinger over a
// descriptor its Looper watches. Here one vsync thread ticks on the host's vsync clock (the monitor's), and
// only while a callback is posted: it signals the choreographer's emulated descriptor, and the
// render thread's Looper then calls AChoreographer_handlePendingEvents, which runs the callbacks
// posted before the tick with its time (systemTime's clock, as the render thread's own).
#include <android/choreographer.h>
#include <apex/display.h>
#include <private/android/choreographer.h>
#include <utils/Timers.h>
#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <vector>

#include "../../host/vsync_clock.h"  // the clock's arithmetic alone: the host's clock comes through g_host_vsync
#include "fd_emul.h"

namespace winapk::hwui {

// The host's (hwui_host_api.h, WinApkHwuiHost::vsync), once it is attached.
std::atomic<void (*)(int64_t*, int64_t*)> g_host_vsync{nullptr};

}  // namespace winapk::hwui

namespace {

using winapk::host::VsyncClock;

// The display's vsync: 60 Hz before the host is attached.
VsyncClock vsync() {
    VsyncClock v;
    if (auto host = winapk::hwui::g_host_vsync.load()) host(&v.period_ns, &v.phase_ns);
    return v;
}

// A refresh rate callback and the period it heard last: it hears a period once, when it registers and then
// when the rate is another, as AOSP's Choreographer keeps firstCallbackFired per callback. One period told for
// them all let a callback registered after a change of rate stand for the others, which then never heard it,
// and a tick taken before it tell it the rate it had just heard again.
struct RateCallback {
    AChoreographer_refreshRateCallback callback;
    void* data;
    VsyncClock told;
};

}  // namespace

struct AChoreographerFrameCallbackData {
    int64_t frameTimeNanos;
    int64_t deadlineNanos;
    AVsyncId vsyncId;
};

struct AChoreographer {
    int fd = -1;
    std::mutex lock;
    std::condition_variable wake;
    std::vector<std::pair<AChoreographer_vsyncCallback, void*>> pending;
    std::vector<RateCallback> rate;
    int64_t tick_ns = 0;  // the newest tick handlePendingEvents has not run yet
    int64_t period_ns = 0;  // that tick's
    AVsyncId vsync_id = 0;
    std::thread clock;
};

namespace {

// Blocks the vsync thread for ns on its waitable timer, as the host paces an app's swaps (host/gl/guest_gl.cpp,
// wait_ns).
void wait_ns(HANDLE timer, int64_t ns) {
    if (ns <= 0) return;
    if (!timer) {
        Sleep(static_cast<DWORD>(ns / 1000000));
        return;
    }
    LARGE_INTEGER due;
    due.QuadPart = -(ns / 100 > 0 ? ns / 100 : 1);  // relative, in 100 ns
    SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
    WaitForSingleObject(timer, INFINITE);
}

// Waits for the next tick of the period on systemTime's clock, then signals the descriptor, while
// callbacks are waiting. The wait is for the time that remains, on a high-resolution waitable timer
// (Windows 10 1803 and later; a plain one, at the scheduler's granularity, before): Sleep counts whole
// milliseconds on the system's timer resolution, 15.6 ms unless some process has raised it, which nothing
// here does, so a tick came up to a frame late.
void vsync_loop(AChoreographer* c) {
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    int64_t ticked = 0;
    for (;;) {
        {
            std::unique_lock<std::mutex> hold(c->lock);
            c->wake.wait(hold, [c] { return !c->pending.empty(); });
        }
        const VsyncClock v = vsync();
        const int64_t now = systemTime(SYSTEM_TIME_MONOTONIC);
        // The rule Java's Choreographer ticks by (vsync_clock.h): the two are one display's.
        const int64_t next = v.after(ticked, now);
        ticked = next;
        wait_ns(timer, next - now);
        {
            std::lock_guard<std::mutex> hold(c->lock);
            c->tick_ns = next;
            c->period_ns = v.period_ns;
            c->vsync_id++;
        }
        winapk::hwui::emulated_signal(c->fd);
    }
}

}  // namespace

extern "C" {

AChoreographer* AChoreographer_create() {
    auto* c = new AChoreographer();
    c->fd = winapk::hwui::emulated_eventfd();
    c->clock = std::thread(vsync_loop, c);
    c->clock.detach();
    return c;
}

int AChoreographer_getFd(const AChoreographer* c) { return c->fd; }

void AChoreographer_handlePendingEvents(AChoreographer* c, void*) {
    if (!winapk::hwui::emulated_drain(c->fd)) return;
    std::vector<std::pair<AChoreographer_vsyncCallback, void*>> run;
    AChoreographerFrameCallbackData data{};
    std::vector<std::pair<AChoreographer_refreshRateCallback, void*>> rate;
    int64_t period = 0;
    {
        std::lock_guard<std::mutex> hold(c->lock);
        run.swap(c->pending);
        data.frameTimeNanos = c->tick_ns;
        data.deadlineNanos = c->tick_ns + c->period_ns;
        data.vsyncId = c->vsync_id;
        // Another rate (the window on another monitor), not the same one measured again.
        period = c->period_ns;
        const VsyncClock now_rate{period, 0};
        for (RateCallback& r : c->rate) {
            if (now_rate.same_rate(r.told)) continue;
            r.told = now_rate;
            rate.emplace_back(r.callback, r.data);
        }
    }
    for (auto& [cb, d] : rate) cb(period, d);
    for (auto& [cb, d] : run) cb(&data, d);
}

void AChoreographer_postVsyncCallback(AChoreographer* c, AChoreographer_vsyncCallback callback, void* data) {
    {
        std::lock_guard<std::mutex> hold(c->lock);
        c->pending.emplace_back(callback, data);
    }
    c->wake.notify_one();
}

void AChoreographer_registerRefreshRateCallback(AChoreographer* c, AChoreographer_refreshRateCallback cb,
                                                void* data) {
    const VsyncClock v = vsync();
    const int64_t period = v.period_ns;
    {
        std::lock_guard<std::mutex> hold(c->lock);
        c->rate.push_back(RateCallback{cb, data, v});
    }
    cb(period, data);
}

int64_t AChoreographerFrameCallbackData_getFrameTimeNanos(const AChoreographerFrameCallbackData* d) {
    return d->frameTimeNanos;
}
size_t AChoreographerFrameCallbackData_getPreferredFrameTimelineIndex(const AChoreographerFrameCallbackData*) {
    return 0;
}
AVsyncId AChoreographerFrameCallbackData_getFrameTimelineVsyncId(const AChoreographerFrameCallbackData* d, size_t) {
    return d->vsyncId;
}
int64_t AChoreographerFrameCallbackData_getFrameTimelineDeadlineNanos(const AChoreographerFrameCallbackData* d,
                                                                      size_t) {
    return d->deadlineNanos;
}

}  // extern "C"

namespace android {

int64_t AChoreographer_getFrameInterval(const AChoreographer*) { return vsync().period_ns; }

// One internal display, sRGB 8888: what DeviceInfo takes as the wide-gamut format too (no
// wide-colour surfaces are made).
struct ADisplay {};

int ADisplay_acquirePhysicalDisplays(ADisplay*** out) {
    static ADisplay display;
    static ADisplay* list[1] = {&display};
    ADisplay** copy = static_cast<ADisplay**>(std::malloc(sizeof(ADisplay*)));
    copy[0] = list[0];
    *out = copy;
    return 1;
}
void ADisplay_release(ADisplay** displays) { std::free(displays); }
ADisplayType ADisplay_getDisplayType(ADisplay*) { return DISPLAY_TYPE_INTERNAL; }
void ADisplay_getPreferredWideColorFormat(ADisplay*, ADataSpace* dataspace, AHardwareBuffer_Format* format) {
    *dataspace = ADATASPACE_SRGB;
    *format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
}

}  // namespace android

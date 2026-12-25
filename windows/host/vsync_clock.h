// vsync_clock.h -- the display's vsync: the one clock every frame of the app runs on, Java's
// Choreographer, HWUI's render thread, the NDK's AChoreographer and an app's eglSwapBuffers.
//
// On Android SurfaceFlinger models the panel's vsync (its period and phase) and hands that to every
// choreographer, and Display reports the panel's rate. Here the panel is the monitor the app's
// window is on: the period is its refresh rate, the phase Windows' compositor's last vblank
// (DwmGetCompositionTimingInfo). Without a window (headless), 60 Hz on the clock's own multiples.
//
// Times are QueryPerformanceCounter's in ns: System.nanoTime, the shim's CLOCK_MONOTONIC and
// std::chrono::steady_clock. The arithmetic makes no Windows call: test/vsync_clock_test.cpp.
#pragma once

#include <cstdint>

namespace winapk::host {

struct VsyncClock {
    int64_t period_ns = 1'000'000'000LL / 60;
    int64_t phase_ns = 0;  // some vsync's time

    int hz() const { return static_cast<int>((1'000'000'000LL + period_ns / 2) / period_ns); }

    // The newest vsync at `now` or before.
    int64_t last(int64_t now) const {
        int64_t into = (now - phase_ns) % period_ns;
        if (into < 0) into += period_ns;
        return now - into;
    }
    // The vsync to tick at after the one at `ticked` (0: none yet): the newest one, at once, when it was
    // not ticked, else the next. The phase is measured again and again and moves a little; the same
    // vsync a few us later is not a new one.
    int64_t after(int64_t ticked, int64_t now) const {
        int64_t t = last(now);
        while (t < ticked + period_ns / 2) t += period_ns;
        return t;
    }
    // Another rate, not the same one measured again.
    bool same_rate(const VsyncClock& o) const {
        const int64_t d = period_ns - o.period_ns;
        return (d < 0 ? -d : d) <= o.period_ns / 50;
    }

    // Of a monitor whose mode says `hz` (a whole number: 59 for 59.94; 0 or 1 for the hardware's default) and of the
    // compositor's timing (0 for none), which is another monitor's when its rate is another.
    static VsyncClock of(int hz, int64_t compositor_period_ns, int64_t vblank_ns) {
        VsyncClock c;
        if (hz >= 20 && hz <= 1000) c.period_ns = 1'000'000'000LL / hz;
        const VsyncClock compositor{compositor_period_ns, vblank_ns};
        return compositor_period_ns > 0 && vblank_ns > 0 && compositor.same_rate(c) ? compositor : c;
    }
};

// The app's display's now (measured again twice a second). Any thread.
VsyncClock vsync_clock();
// The app's window (an HWND), whose monitor it is; null for none.
void vsync_clock_window(void* hwnd);

}  // namespace winapk::host

// vsync_clock_test.cpp -- winapk-vsync-clock-test: the display's vsync grid (host/vsync_clock.h) and
// which clock a monitor and Windows' compositor give. No window and no Windows call.
//
//   winapk-vsync-clock-test

#include <cstdint>
#include <cstdio>

#include "vsync_clock.h"

namespace {

int g_failures = 0;

void check(const char* what, bool ok) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_failures;
}

}  // namespace

int main() {
    using winapk::host::VsyncClock;
    constexpr int64_t kMs = 1'000'000, kSecond = 1'000 * kMs;
    std::printf("the grid\n");
    {
        const VsyncClock c{10 * kMs, 3 * kMs};
        check("the newest vsync", c.last(27 * kMs) == 23 * kMs);
        check("  at a vsync, that one", c.last(23 * kMs) == 23 * kMs);
        check("  before the phase's", c.last(1 * kMs) == -7 * kMs);
        check("a frame asked for while idle comes at once", c.after(0, 27 * kMs) == 23 * kMs);
        check("the next after the one ticked", c.after(23 * kMs, 27 * kMs) == 33 * kMs);
        check("  and once it has come", c.after(23 * kMs, 34 * kMs) == 33 * kMs);
        check("late by several: the newest, no catching up", c.after(23 * kMs, 58 * kMs) == 53 * kMs);
        const VsyncClock moved{10 * kMs, 3 * kMs + 200'000};
        check("the phase measured 0.2 ms later: not the same vsync twice", moved.after(23 * kMs, 24 * kMs) == 33 * kMs + 200'000);
        const VsyncClock back{10 * kMs, 3 * kMs - 200'000};
        check("  nor 0.2 ms earlier", back.after(23 * kMs, 24 * kMs) == 33 * kMs - 200'000);
    }
    std::printf("which clock\n");
    {
        const int64_t vblank = 5 * kSecond + 7;
        const VsyncClock c = VsyncClock::of(144, 6'944'000, vblank);
        check("the compositor's period and vblank at the monitor's rate", c.period_ns == 6'944'000 && c.phase_ns == vblank);
        check("  144 Hz", c.hz() == 144);
        check("59 in the mode is the compositor's 59.94", VsyncClock::of(59, 16'683'333, vblank).period_ns == 16'683'333);
        check("  60 Hz to an app", VsyncClock::of(59, 16'683'333, vblank).hz() == 60);
        const VsyncClock other = VsyncClock::of(144, 16'666'667, vblank);
        check("another monitor's timing is not taken", other.period_ns == kSecond / 144 && other.phase_ns == 0);
        check("no compositor timing", VsyncClock::of(120, 0, 0).period_ns == kSecond / 120);
        check("a mode that says the default: 60", VsyncClock::of(1, 0, 0).hz() == 60 && VsyncClock::of(0, 0, 0).hz() == 60);
        check("the rate measured again is the same rate", VsyncClock{16'683'333, 0}.same_rate(VsyncClock{16'666'667, 0}));
        check("  60 and 75 are not", !VsyncClock{16'666'667, 0}.same_rate(VsyncClock{13'333'333, 0}));
    }
    std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "OK", g_failures);
    return g_failures ? 1 : 0;
}

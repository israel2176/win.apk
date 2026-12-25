// timers.cpp -- the timers that send a signal or call a function when they
// expire: alarm, setitimer and the POSIX ones (timer_create).
//
// On Linux the kernel keeps them. Here one thread of the process does
// (timer_main, started with the first timer armed): it sleeps until the
// nearest expiry and sends the signal (signal.cpp's signal_send_process, or
// signal_send for SIGEV_THREAD_ID). A SIGEV_THREAD timer has a guest thread of
// its own, as Bionic gives it one (libc/bionic/posix_timers.cpp), which waits
// for each expiry and calls the function.
//
// As on Linux, one signal of a timer is outstanding at a time: an expiry while
// the last one's signal is not delivered yet is counted (si_overrun,
// timer_getoverrun), not sent. A timer on a CPU-time clock (ITIMER_VIRTUAL,
// ITIMER_PROF, CLOCK_PROCESS_CPUTIME_ID, CLOCK_THREAD_CPUTIME_ID) is looked at
// when the clock could have got there at the earliest, no more than 100 times
// a second.

#include "bionic_internal.h"

#include <algorithm>
#include <atomic>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include <windows.h>

namespace winapk::bionic {

namespace {

constexpr int kSigAlrm = 14, kSigVtalrm = 26, kSigProf = 27;
constexpr int kSigevSignal = 0, kSigevNone = 1, kSigevThread = 2, kSigevThreadId = 4;
constexpr int kSiTimer = -2;
constexpr int kClockRealtime = 0, kClockMonotonic = 1, kClockProcessCpu = 2, kClockThreadCpu = 3, kClockBoottime = 7,
              kClockRealtimeAlarm = 8, kClockBoottimeAlarm = 9;
constexpr int kClockProcessUser = -1;  // ITIMER_VIRTUAL's: the process's user time
constexpr int64_t kSecond = 1000000000;
constexpr int64_t kCpuLook = 10000000;       // how often a CPU-time clock is looked at, at most
constexpr int64_t kWallLook = 10 * kSecond;  // and the wall clock, which the user may set

struct GuestItimerspec {
    int64_t interval_sec, interval_nsec, value_sec, value_nsec;
};
struct GuestItimerval {
    int64_t interval_sec, interval_usec, value_sec, value_usec;
};
struct GuestSigevent {
    uint64_t value;
    int32_t signo;
    int32_t notify;
    union {
        int32_t tid;
        struct {
            void(WINAPK_GUEST_ABI* function)(uint64_t);
            const void* attributes;
        } thread;
    };
    uint8_t rest[32];
};
static_assert(sizeof(GuestSigevent) == 64 && offsetof(GuestSigevent, thread) == 16, "Linux LP64 struct sigevent");

struct Timer {
    int id = 0;  // 0: an interval timer
    int clock = kClockMonotonic;
    bool wall = false;  // made on CLOCK_REALTIME, which `clock` is while it runs to an absolute time
    int notify = kSigevSignal;
    int signo = kSigAlrm;
    uint64_t value = 0;
    uint32_t tid = 0;         // who armed or created it; SIGEV_THREAD_ID's thread
    HANDLE thread = nullptr;  // the thread whose CPU time CLOCK_THREAD_CPUTIME_ID counts
    int64_t next = 0;         // on `clock`, ns; 0 disarmed
    int64_t interval = 0;     // ns; 0 one-shot
    bool outstanding = false;  // its signal is sent and not delivered yet
    int64_t missed = 0;        // expiries since it was sent
    int overrun = 0;           // timer_getoverrun: `missed` as the last delivery found it
    // SIGEV_THREAD
    void(WINAPK_GUEST_ABI* function)(uint64_t) = nullptr;
    HANDLE expired = nullptr;  // a semaphore, one count per call to make
    std::atomic<bool> deleted{false};
    ~Timer() {
        if (thread) CloseHandle(thread);
        if (expired) CloseHandle(expired);
    }
};

std::mutex g_lock;
int g_last_id = 0;
HANDLE g_changed = nullptr;  // a timer was armed: the timer thread sleeps anew
// Never freed: a thread may use them during exit.
std::unordered_map<Timer*, std::shared_ptr<Timer>>& timers() {
    static auto* m = new std::unordered_map<Timer*, std::shared_ptr<Timer>>();
    return *m;
}
Timer* interval_timers() {  // by ITIMER_REAL, ITIMER_VIRTUAL, ITIMER_PROF
    static Timer* t = [] {
        auto* v = new Timer[3];
        v[1].clock = kClockProcessUser;
        v[1].signo = kSigVtalrm;
        v[2].clock = kClockProcessCpu;
        v[2].signo = kSigProf;
        return v;
    }();
    return t;
}

int64_t ns(const FILETIME& t) { return ((static_cast<int64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime) * 100; }
bool cpu_clock(const Timer& t) {
    return t.clock == kClockProcessUser || t.clock == kClockProcessCpu || t.clock == kClockThreadCpu;
}
int64_t now_of(const Timer& t) {
    if (!cpu_clock(t)) return clock_now_ns(t.clock);
    FILETIME created, exited, kernel{}, user{};
    if (t.clock == kClockThreadCpu) {
        GetThreadTimes(t.thread, &created, &exited, &kernel, &user);
    } else {
        GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    }
    return ns(user) + (t.clock == kClockProcessUser ? 0 : ns(kernel));
}

// What an expiry has to do once g_lock is let go: sending a signal may take a while.
struct Due {
    int signo;
    uint32_t tid;
    bool to_thread;
    SignalInfo info;
};

// Takes the expiries of `t` up to now. Returns how long until the next look at it, ns; < 0 never.
int64_t expire(Timer& t, std::vector<Due>* due) {
    if (!t.next) return -1;
    static const int64_t processors = [] {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        return static_cast<int64_t>(si.dwNumberOfProcessors);
    }();
    const int64_t now = now_of(t);
    if (now >= t.next) {
        const int64_t count = 1 + (t.interval ? (now - t.next) / t.interval : 0);
        t.next = t.interval ? t.next + count * t.interval : 0;
        if (t.notify == kSigevThread) {
            // Bionic's thread is woken by a signal too, so expiries it has not taken are one call.
            ReleaseSemaphore(t.expired, 1, nullptr);
            t.overrun = static_cast<int>(std::min<int64_t>(count - 1, INT_MAX));
        } else if (t.notify != kSigevNone) {
            if (t.outstanding) {
                t.missed += count;
            } else {
                t.missed = count - 1;
                t.outstanding = t.id != 0;
                const SignalInfo info{t.id ? kSiTimer : kSiKernel, t.id, t.value};
                due->push_back({t.signo, t.tid, t.notify == kSigevThreadId, info});
            }
        }
        if (!t.next) return -1;
    }
    const int64_t left = t.next - now;
    if (left <= 0) return 0;
    if (t.clock == kClockThreadCpu) return std::max(left, kCpuLook);
    if (cpu_clock(t)) return std::max(left / processors, kCpuLook);
    if (t.clock == kClockRealtime) return std::min(left, kWallLook);
    return left;
}

DWORD WINAPI timer_main(void*) {
    HANDLE sleep = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!sleep) sleep = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);  // before Windows 10 1803
    for (;;) {
        int64_t wait = -1;
        std::vector<Due> due;
        {
            std::lock_guard<std::mutex> hold(g_lock);
            const auto look = [&](Timer& t) {
                const int64_t w = expire(t, &due);
                if (w >= 0 && (wait < 0 || w < wait)) wait = w;
            };
            for (int i = 0; i < 3; ++i) look(interval_timers()[i]);
            for (auto& [_, t] : timers()) look(*t);
        }
        for (const Due& d : due) {
            if (d.to_thread) signal_send(d.tid, d.signo, &d.info);
            else signal_send_process(d.signo, &d.info, d.tid);
        }
        if (!due.empty()) continue;  // sending took time
        if (wait < 0) {
            WaitForSingleObject(g_changed, INFINITE);
            continue;
        }
        LARGE_INTEGER t;
        t.QuadPart = -std::max<int64_t>(wait / 100, 1);
        SetWaitableTimer(sleep, &t, 0, nullptr, nullptr, FALSE);
        const HANDLE handles[2] = {g_changed, sleep};
        WaitForMultipleObjects(2, handles, FALSE, INFINITE);
    }
}

// Has the timer thread look at the timers again. With g_lock held.
void changed() {
    if (g_changed) {
        SetEvent(g_changed);
        return;
    }
    g_changed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE h = CreateThread(nullptr, 256 * 1024, timer_main, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    if (h) CloseHandle(h);
}

// Sets `t` to expire at `value` (0: never), a time on its clock when `absolute`. With g_lock held.
void arm(Timer& t, bool absolute, int64_t value, int64_t interval) {
    t.next = !value ? 0 : absolute ? value : now_of(t) + value;
    t.interval = value ? interval : 0;
    t.outstanding = false;
    t.missed = 0;
    t.overrun = 0;
    if (value) changed();
}
// Until the next expiry: 0 disarmed, else at least 1.
int64_t left(const Timer& t) { return t.next ? std::max<int64_t>(t.next - now_of(t), 1) : 0; }

// ---- alarm, setitimer --------------------------------------------------------------------
WINAPK_GUEST_ABI unsigned g_alarm(unsigned seconds) {
    std::lock_guard<std::mutex> hold(g_lock);
    Timer& t = interval_timers()[0];
    const int64_t before = left(t);
    t.tid = GetCurrentThreadId();
    arm(t, false, seconds * kSecond, 0);
    // The kernel's rounding: to the nearest second, and never 0 for an alarm that was set.
    return static_cast<unsigned>(before && before < kSecond ? 1 : (before + kSecond / 2) / kSecond);
}
void get_interval(const Timer& t, GuestItimerval* out) {
    const int64_t value = left(t);
    *out = {t.interval / kSecond, t.interval % kSecond / 1000, value / kSecond,
            value % kSecond ? std::max<int64_t>(value % kSecond / 1000, 1) : 0};
}
WINAPK_GUEST_ABI int g_setitimer(int which, const GuestItimerval* v, GuestItimerval* old) {
    const auto bad = [](int64_t sec, int64_t usec) { return sec < 0 || usec < 0 || usec >= 1000000; };
    if (which < 0 || which > 2 || (v && (bad(v->interval_sec, v->interval_usec) || bad(v->value_sec, v->value_usec)))) {
        return *guest_errno() = kEINVAL, -1;
    }
    GuestItimerval before;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        Timer& t = interval_timers()[which];
        get_interval(t, &before);
        t.tid = GetCurrentThreadId();
        // No new value disarms it, as in the kernel.
        arm(t, false, v ? v->value_sec * kSecond + v->value_usec * 1000 : 0,
            v ? v->interval_sec * kSecond + v->interval_usec * 1000 : 0);
    }
    if (old) *old = before;
    return 0;
}
WINAPK_GUEST_ABI int g_getitimer(int which, GuestItimerval* out) {
    if (which < 0 || which > 2) return *guest_errno() = kEINVAL, -1;
    std::lock_guard<std::mutex> hold(g_lock);
    get_interval(interval_timers()[which], out);
    return 0;
}

// ---- POSIX timers ------------------------------------------------------------------------
// With g_lock held. A timer_t is the Timer's address, as Bionic's is its own record's.
std::shared_ptr<Timer> find(Timer* id) {
    const auto it = timers().find(id);
    return it == timers().end() ? nullptr : it->second;
}

// A SIGEV_THREAD timer's thread: a call per expiry, until the timer is deleted.
WINAPK_GUEST_ABI void* callback_main(void* arg) {
    auto* owner = static_cast<std::shared_ptr<Timer>*>(arg);
    const std::shared_ptr<Timer> t = *owner;
    delete owner;
    const HANDLE waits[2] = {t->expired, signal_wait_event()};
    while (!t->deleted.load()) {
        if (WaitForMultipleObjects(waits[1] ? 2 : 1, waits, FALSE, INFINITE) != WAIT_OBJECT_0) {
            signal_take_posted();
        } else if (!t->deleted.load()) {
            t->function(t->value);
        }
    }
    return nullptr;
}

WINAPK_GUEST_ABI int g_timer_create(int clock, const GuestSigevent* event, Timer** out) {
    auto t = std::make_shared<Timer>();
    switch (clock) {
        case kClockRealtime: case kClockMonotonic: case kClockProcessCpu: case kClockThreadCpu: case kClockBoottime:
            break;
        // The alarm clocks would wake a sleeping device, which takes CAP_WAKE_ALARM.
        case kClockRealtimeAlarm: case kClockBoottimeAlarm: return *guest_errno() = kEPERM, -1;
        default: return *guest_errno() = kEINVAL, -1;
    }
    t->clock = clock;
    t->wall = clock == kClockRealtime;
    t->tid = GetCurrentThreadId();
    if (clock == kClockThreadCpu) t->thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, t->tid);
    if (event) {
        t->notify = event->notify;
        t->signo = event->signo;
        t->value = event->value;
        if (t->notify == kSigevThreadId) t->tid = static_cast<uint32_t>(event->tid);
        if (t->notify == kSigevThread) t->function = event->thread.function;
    }
    const bool signals = t->notify == kSigevSignal || t->notify == kSigevThreadId;
    if ((!signals && t->notify != kSigevNone && t->notify != kSigevThread) ||
        (signals && (t->signo < 1 || t->signo > 64)) || (t->notify == kSigevThread && !t->function) ||
        (t->notify == kSigevThreadId && signal_send(t->tid, 0) != 0)) {
        return *guest_errno() = kEINVAL, -1;
    }
    {
        std::lock_guard<std::mutex> hold(g_lock);
        t->id = ++g_last_id;
        if (!event) t->value = static_cast<uint64_t>(t->id);  // what the kernel gives a timer made with none
        timers()[t.get()] = t;
    }
    if (t->notify == kSigevThread) {
        t->expired = CreateSemaphoreW(nullptr, 0, 1, nullptr);
        char name[16];
        std::snprintf(name, sizeof(name), "POSIX timer %d", t->id % 1000);
        auto* owner = new std::shared_ptr<Timer>(t);
        uint32_t tid = 0;
        if (const int err = start_guest_thread(callback_main, owner, event->thread.attributes, name, &tid)) {
            delete owner;
            std::lock_guard<std::mutex> hold(g_lock);
            timers().erase(t.get());
            return *guest_errno() = err, -1;
        }
    }
    *out = t.get();
    return 0;
}
WINAPK_GUEST_ABI int g_timer_settime(Timer* id, int flags, const GuestItimerspec* v, GuestItimerspec* old) {
    const auto bad = [](int64_t sec, int64_t nsec) { return sec < 0 || nsec < 0 || nsec >= kSecond; };
    if (!v || bad(v->value_sec, v->value_nsec) || bad(v->interval_sec, v->interval_nsec)) {
        return *guest_errno() = kEINVAL, -1;
    }
    GuestItimerspec before;
    {
        std::lock_guard<std::mutex> hold(g_lock);
        const std::shared_ptr<Timer> t = find(id);
        if (!t) return *guest_errno() = kEINVAL, -1;
        const int64_t value = left(*t);
        before = {t->interval / kSecond, t->interval % kSecond, value / kSecond, value % kSecond};
        // TIMER_ABSTIME. A relative time is not moved when the user sets the wall clock.
        const bool absolute = flags & 1;
        if (t->clock == kClockRealtime || t->clock == kClockMonotonic) {
            t->clock = absolute && t->wall ? kClockRealtime : kClockMonotonic;
        }
        arm(*t, absolute, v->value_sec * kSecond + v->value_nsec, v->interval_sec * kSecond + v->interval_nsec);
    }
    if (old) *old = before;
    return 0;
}
WINAPK_GUEST_ABI int g_timer_gettime(Timer* id, GuestItimerspec* out) {
    std::lock_guard<std::mutex> hold(g_lock);
    const std::shared_ptr<Timer> t = find(id);
    if (!t) return *guest_errno() = kEINVAL, -1;
    const int64_t value = left(*t);
    *out = {t->interval / kSecond, t->interval % kSecond, value / kSecond, value % kSecond};
    return 0;
}
WINAPK_GUEST_ABI int g_timer_delete(Timer* id) {
    std::lock_guard<std::mutex> hold(g_lock);
    const std::shared_ptr<Timer> t = find(id);
    if (!t) return *guest_errno() = kEINVAL, -1;
    timers().erase(id);
    t->deleted = true;
    if (t->expired) ReleaseSemaphore(t->expired, 1, nullptr);
    return 0;
}
WINAPK_GUEST_ABI int g_timer_getoverrun(Timer* id) {
    std::lock_guard<std::mutex> hold(g_lock);
    const std::shared_ptr<Timer> t = find(id);
    if (!t) return *guest_errno() = kEINVAL, -1;
    return t->overrun;
}

const ShimSymbol kSymbols[] = {
    WINAPK_SHIM("alarm", g_alarm),
    WINAPK_SHIM("setitimer", g_setitimer),
    WINAPK_SHIM("getitimer", g_getitimer),
    WINAPK_SHIM("timer_create", g_timer_create),
    WINAPK_SHIM("timer_settime", g_timer_settime),
    WINAPK_SHIM("timer_gettime", g_timer_gettime),
    WINAPK_SHIM("timer_delete", g_timer_delete),
    WINAPK_SHIM("timer_getoverrun", g_timer_getoverrun),
};

}  // namespace

ShimTable timer_symbols() { return WINAPK_SHIM_TABLE(kSymbols); }

int timer_signal_taken(int timer) {
    std::lock_guard<std::mutex> hold(g_lock);
    for (auto& [_, t] : timers()) {
        if (t->id != timer) continue;
        t->overrun = static_cast<int>(std::min<int64_t>(t->missed, INT_MAX));
        t->outstanding = false;
        t->missed = 0;
        return t->overrun;
    }
    return 0;  // deleted since
}

}  // namespace winapk::bionic

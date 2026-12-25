// misc.cpp -- time, memory mapping, system properties, the environment,
// process identity, limits, randomness and libm, for guest code.
//
// System properties and the environment are the guest's own stores, not the
// host's: the Java framework pushes its properties (SystemProperties.
// macapkPushToNative -> NativeCocoa.setSystemProperty) and Os.setenv lands in
// the same environment native code reads, so Java and native code agree, as
// upstream's shim arranges on the Mac.

#include "bionic_internal.h"

#include "winapk/arm64_guest.h"
#include "winapk/linker.h"
#include "winapk/mini_bionic.h"
#include "winapk/x86_syscall.h"

#include <regex>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <climits>
#include <complex>
#include <condition_variable>
#include <limits>
#include <cmath>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <io.h>
#include <windows.h>
#include <bcrypt.h>
#include <xmmintrin.h>
#include <getopt.h>

// BSD's optreset, which <getopt.h> declares only under _BSD_SOURCE.
extern "C" int __mingw_optreset;

namespace winapk::bionic {

namespace {

// ---- time ---------------------------------------------------------------------------
struct GuestTimespec {
    int64_t tv_sec;
    int64_t tv_nsec;
};
struct GuestTimeval {
    int64_t tv_sec;
    int64_t tv_usec;
};

int64_t realtime_ns() {
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    const int64_t t = (static_cast<int64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    return (t - 116444736000000000LL) * 100;
}
int64_t monotonic_ns() {
    static const int64_t freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<int64_t>(c.QuadPart / freq * 1000000000LL + (c.QuadPart % freq) * 1000000000LL / freq);
}
int64_t thread_cpu_ns(HANDLE thread, bool process) {
    FILETIME created, exited, kernel, user;
    const BOOL ok = process ? GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)
                            : GetThreadTimes(thread, &created, &exited, &kernel, &user);
    if (!ok) return 0;
    auto v = [](const FILETIME& f) { return (static_cast<int64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    return (v(kernel) + v(user)) * 100;
}

// Linux clock ids: REALTIME 0, MONOTONIC 1, PROCESS_CPUTIME 2, THREAD_CPUTIME 3,
// MONOTONIC_RAW 4, REALTIME_COARSE 5, MONOTONIC_COARSE 6, BOOTTIME 7.
// A process's CPU-time clock, as clock_getcpuclockid names it: the pid, negated, above three bits
// that say which time (2, all of it) and whether a thread's (bit 2, clear).
constexpr int kCpuClockSched = 2;
int cpu_clock_of(int pid) { return static_cast<int>(~static_cast<unsigned>(pid) << 3) | kCpuClockSched; }
// The CPU time process `pid` has used, -1 when there is no such process.
int64_t process_cpu_ns(int pid) {
    if (pid == 0 || static_cast<DWORD>(pid) == GetCurrentProcessId()) return thread_cpu_ns(nullptr, true);
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!process) return -1;
    FILETIME created, exited, kernel, user;
    const BOOL ok = GetProcessTimes(process, &created, &exited, &kernel, &user);
    CloseHandle(process);
    if (!ok) return -1;
    auto v = [](const FILETIME& f) { return (static_cast<int64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    return (v(kernel) + v(user)) * 100;
}
// A thread's of this process (pthread_getcpuclockid): its id, with the thread bit set.
int64_t cpu_ns_of_thread(int tid) {
    const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(tid));
    if (!thread) return -1;
    const int64_t ns = GetProcessIdOfThread(thread) == GetCurrentProcessId() ? thread_cpu_ns(thread, false) : -1;
    CloseHandle(thread);
    return ns;
}
// False for a clock id Linux has none of.
bool clock_ns(int clock, int64_t* ns) {
    switch (clock) {
        case 0: case 5: *ns = realtime_ns(); return true;
        case 1: case 4: case 6: case 7: *ns = monotonic_ns(); return true;
        case 2: *ns = thread_cpu_ns(nullptr, true); return true;
        case 3: *ns = thread_cpu_ns(GetCurrentThread(), false); return true;
    }
    if (clock < 0 && (clock & 7) == kCpuClockSched) return (*ns = process_cpu_ns(~(clock >> 3))) >= 0;
    if (clock < 0 && (clock & 7) == (kCpuClockSched | 4)) return (*ns = cpu_ns_of_thread(~(clock >> 3))) >= 0;
    return false;
}

// Linux clock ids: REALTIME 0, MONOTONIC 1, PROCESS_CPUTIME 2, THREAD_CPUTIME 3,
// MONOTONIC_RAW 4, REALTIME_COARSE 5, MONOTONIC_COARSE 6, BOOTTIME 7.
WINAPK_GUEST_ABI int g_clock_gettime(int clock, GuestTimespec* ts) {
    int64_t ns;
    if (!clock_ns(clock, &ns)) return *guest_errno() = kEINVAL, -1;
    ts->tv_sec = ns / 1000000000LL;
    ts->tv_nsec = ns % 1000000000LL;
    return 0;
}
// C11's timespec_get: TIME_UTC (1) is the only base, and the answer.
WINAPK_GUEST_ABI int g_timespec_get(GuestTimespec* ts, int base) {
    return (base == 1 && g_clock_gettime(0, ts) == 0) ? base : 0;
}
// A nanosecond, as a kernel with high-resolution timers answers for every clock it has.
WINAPK_GUEST_ABI int g_clock_getres(int clock, GuestTimespec* ts) {
    int64_t ns;
    if (!clock_ns(clock, &ns)) return *guest_errno() = kEINVAL, -1;
    if (ts) {
        ts->tv_sec = 0;
        ts->tv_nsec = 1;
    }
    return 0;
}
// Returns the error, as Bionic's: ESRCH when the process's clock does not answer.
WINAPK_GUEST_ABI int g_clock_getcpuclockid(int pid, int* clock) {
    if (process_cpu_ns(pid) < 0) return kESRCH;
    *clock = cpu_clock_of(pid);
    return 0;
}
// Setting a clock is root's; a clock there is none of is EINVAL first.
WINAPK_GUEST_ABI int g_clock_settime(int clock, const GuestTimespec*) {
    int64_t ns;
    return *guest_errno() = clock_ns(clock, &ns) ? kEPERM : kEINVAL, -1;
}
WINAPK_GUEST_ABI int g_gettimeofday(GuestTimeval* tv, void*) {
    const int64_t ns = realtime_ns();
    if (tv) {
        tv->tv_sec = ns / 1000000000LL;
        tv->tv_usec = (ns % 1000000000LL) / 1000;
    }
    return 0;
}
// A loop that watches the clock is in guest code for a sliver of its time, where a signal could stop
// it: it takes what was posted to it here.
WINAPK_GUEST_ABI int g_clock_gettime_call(int clock, GuestTimespec* ts) {
    signal_take_posted();
    return g_clock_gettime(clock, ts);
}
WINAPK_GUEST_ABI int g_gettimeofday_call(GuestTimeval* tv, void* tz) {
    signal_take_posted();
    return g_gettimeofday(tv, tz);
}
WINAPK_GUEST_ABI int64_t g_time(int64_t* t) {
    const int64_t s = realtime_ns() / 1000000000LL;
    if (t) *t = s;
    return s;
}
// difftime returns a double (xmm0): the missing-function stub's 0 in rax would
// leave the caller reading whatever xmm0 held.
WINAPK_GUEST_ABI double g_difftime(int64_t end, int64_t start) {
    return static_cast<double>(end) - static_cast<double>(start);
}
WINAPK_GUEST_ABI glong g_clock() { return thread_cpu_ns(nullptr, true) / 1000; }  // CLOCKS_PER_SEC 1000000

// Sleeps `ns`. A signal sent to the thread meanwhile runs its handler and ends the sleep early,
// as Linux's sleeps end with EINTR whatever SA_RESTART says: the time not slept is returned,
// 0 when the whole sleep was slept.
int64_t sleep_ns(int64_t ns) {
    if (ns <= 0) return 0;
    // A high-resolution waitable timer where Windows has one; Sleep otherwise.
    static const bool high_res = [] {
        HANDLE t = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
        if (t) CloseHandle(t);
        return t != nullptr;
    }();
    const int64_t start = monotonic_ns();
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, high_res ? 0x00000002 : 0, TIMER_ALL_ACCESS);
    if (!timer) {
        Sleep(static_cast<DWORD>((ns + 999999) / 1000000));
        return 0;
    }
    LARGE_INTEGER due;
    due.QuadPart = -(ns / 100 > 0 ? ns / 100 : 1);
    SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
    const HANDLE waits[2] = {timer, signal_wait_event()};
    int64_t left = 0;
    // The event may be left set by a signal the thread took elsewhere: then it sleeps on.
    while (WaitForMultipleObjects(waits[1] ? 2 : 1, waits, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) {
        if (signal_take_posted() != WaitEnd::kNone) {
            left = std::max<int64_t>(ns - (monotonic_ns() - start), 1);
            break;
        }
    }
    CloseHandle(timer);
    return left;
}
WINAPK_GUEST_ABI int g_nanosleep(const GuestTimespec* req, GuestTimespec* rem) {
    if (!req || req->tv_sec < 0 || req->tv_nsec < 0 || req->tv_nsec >= 1000000000LL) {
        *guest_errno() = kEINVAL;
        return -1;
    }
    const int64_t left = sleep_ns(req->tv_sec * 1000000000LL + req->tv_nsec);
    if (rem) {
        rem->tv_sec = left / 1000000000LL;
        rem->tv_nsec = left % 1000000000LL;
    }
    if (left) {
        *guest_errno() = kEINTR;
        return -1;
    }
    return 0;
}
// C11's thrd_sleep, as Bionic's: 0, -1 when a signal interrupted it, -2 for any other failure.
WINAPK_GUEST_ABI int g_thrd_sleep(const GuestTimespec* duration, GuestTimespec* remaining) {
    if (g_nanosleep(duration, remaining) == 0) return 0;
    return *guest_errno() == kEINTR ? -1 : -2;
}
WINAPK_GUEST_ABI int g_clock_nanosleep(int clock, int flags, const GuestTimespec* req, GuestTimespec* rem) {
    if (clock == 3) return kEINVAL;  // CLOCK_THREAD_CPUTIME_ID: it stands still in a sleep
    if (flags & 1) {  // TIMER_ABSTIME
        GuestTimespec now;
        g_clock_gettime(clock, &now);
        return sleep_ns((req->tv_sec - now.tv_sec) * 1000000000LL + (req->tv_nsec - now.tv_nsec)) ? kEINTR : 0;
    }
    return g_nanosleep(req, rem) == 0 ? 0 : *guest_errno();
}
WINAPK_GUEST_ABI int g_usleep(uint32_t us) {
    if (sleep_ns(static_cast<int64_t>(us) * 1000)) {
        *guest_errno() = kEINTR;
        return -1;
    }
    return 0;
}
WINAPK_GUEST_ABI unsigned g_sleep(unsigned s) {
    const int64_t left = sleep_ns(static_cast<int64_t>(s) * 1000000000LL);
    return static_cast<unsigned>((left + 999999999) / 1000000000LL);  // the seconds not slept
}

// struct tm is the same 9 ints on both sides, then Bionic adds tm_gmtoff (long)
// and tm_zone (const char*).
struct GuestTm {
    int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
    int64_t tm_gmtoff;
    const char* tm_zone;
};
void to_guest_tm(const std::tm& t, GuestTm* g, int64_t gmtoff, const char* zone) {
    g->tm_sec = t.tm_sec;
    g->tm_min = t.tm_min;
    g->tm_hour = t.tm_hour;
    g->tm_mday = t.tm_mday;
    g->tm_mon = t.tm_mon;
    g->tm_year = t.tm_year;
    g->tm_wday = t.tm_wday;
    g->tm_yday = t.tm_yday;
    g->tm_isdst = t.tm_isdst;
    g->tm_gmtoff = gmtoff;
    g->tm_zone = zone;
}
std::tm from_guest_tm(const GuestTm* g) {
    std::tm t{};
    t.tm_sec = g->tm_sec;
    t.tm_min = g->tm_min;
    t.tm_hour = g->tm_hour;
    t.tm_mday = g->tm_mday;
    t.tm_mon = g->tm_mon;
    t.tm_year = g->tm_year;
    t.tm_wday = g->tm_wday;
    t.tm_yday = g->tm_yday;
    t.tm_isdst = g->tm_isdst;
    return t;
}
WINAPK_GUEST_ABI GuestTm* g_gmtime_r(const int64_t* t, GuestTm* out) {
    std::tm tm;
    const __time64_t v = *t;
    if (_gmtime64_s(&tm, &v)) return nullptr;
    to_guest_tm(tm, out, 0, "UTC");
    return out;
}
WINAPK_GUEST_ABI GuestTm* g_localtime_r(const int64_t* t, GuestTm* out) {
    std::tm tm;
    const __time64_t v = *t;
    if (_localtime64_s(&tm, &v)) return nullptr;
    // The UTC offset in effect: the local broken-down time read back as UTC.
    std::tm copy = tm;
    const int64_t gmtoff = _mkgmtime64(&copy) - v;
    to_guest_tm(tm, out, gmtoff, tm.tm_isdst > 0 ? "DST" : "STD");
    return out;
}
WINAPK_GUEST_ABI GuestTm* g_gmtime(const int64_t* t) {
    static thread_local GuestTm tm;
    return g_gmtime_r(t, &tm);
}
WINAPK_GUEST_ABI GuestTm* g_localtime(const int64_t* t) {
    static thread_local GuestTm tm;
    return g_localtime_r(t, &tm);
}
WINAPK_GUEST_ABI int64_t g_mktime(GuestTm* g) {
    std::tm t = from_guest_tm(g);
    const int64_t r = _mktime64(&t);
    if (r != -1) to_guest_tm(t, g, g->tm_gmtoff, g->tm_zone);
    return r;
}
WINAPK_GUEST_ABI int64_t g_timegm(GuestTm* g) {
    std::tm t = from_guest_tm(g);
    return _mkgmtime64(&t);
}
WINAPK_GUEST_ABI size_t g_strftime(char* s, size_t n, const char* fmt, const GuestTm* g) {
    const std::tm t = from_guest_tm(g);
    return std::strftime(s, n, fmt, &t);
}
// wcsftime: strftime with the format and the result carried through UTF-8 (a wchar_t is 32 bits).
// 0 when the result with its terminator does not fit in `n` wide characters, as strftime's.
WINAPK_GUEST_ABI size_t g_wcsftime(char32_t* out, size_t n, const char32_t* fmt, const GuestTm* g) {
    std::string narrow_fmt;
    for (; *fmt; ++fmt) {
        const char32_t c = *fmt;
        if (c < 0x80) {
            narrow_fmt += static_cast<char>(c);
        } else if (c < 0x800) {
            narrow_fmt += {static_cast<char>(0xc0 | (c >> 6)), static_cast<char>(0x80 | (c & 0x3f))};
        } else if (c < 0x10000) {
            narrow_fmt += {static_cast<char>(0xe0 | (c >> 12)), static_cast<char>(0x80 | ((c >> 6) & 0x3f)),
                           static_cast<char>(0x80 | (c & 0x3f))};
        } else {
            narrow_fmt += {static_cast<char>(0xf0 | (c >> 18)), static_cast<char>(0x80 | ((c >> 12) & 0x3f)),
                           static_cast<char>(0x80 | ((c >> 6) & 0x3f)), static_cast<char>(0x80 | (c & 0x3f))};
        }
    }
    std::vector<char> narrow(n * 4 + 1);
    const size_t bytes = g_strftime(narrow.data(), narrow.size(), narrow_fmt.c_str(), g);
    if (bytes == 0) return 0;
    size_t count = 0;
    for (size_t i = 0; i < bytes; ++count) {
        const unsigned char lead = static_cast<unsigned char>(narrow[i]);
        const size_t length = lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
        char32_t c = length == 1 ? lead : lead & (0xff >> (length + 1));
        for (size_t k = 1; k < length && i + k < bytes; ++k) c = (c << 6) | (narrow[i + k] & 0x3f);
        if (count + 1 >= n) return 0;
        out[count] = c;
        i += length;
    }
    out[count] = 0;
    return count;
}
// tzset fills Bionic's timezone (seconds west of UTC, a 64-bit long), daylight
// and tzname from the host's zone. Guest code may read them without calling
// tzset, so they are filled once at startup too.
glong g_timezone = 0;
int g_daylight = 0;
char g_tzname_std[64] = "GMT", g_tzname_dst[64] = "GMT";
char* g_tzname[2] = {g_tzname_std, g_tzname_dst};
WINAPK_GUEST_ABI void g_tzset() {
    _tzset();
    // From Win32 rather than the CRT's _get_timezone family, which not every
    // CRT this builds against exports. Bias is in minutes, UTC = local + Bias.
    TIME_ZONE_INFORMATION tzi;
    if (GetTimeZoneInformation(&tzi) == TIME_ZONE_ID_INVALID) return;
    g_timezone = static_cast<glong>(tzi.Bias) * 60;
    g_daylight = tzi.DaylightDate.wMonth != 0;
    WideCharToMultiByte(CP_UTF8, 0, tzi.StandardName, -1, g_tzname_std, sizeof(g_tzname_std), nullptr, nullptr);
    WideCharToMultiByte(CP_UTF8, 0, tzi.DaylightName, -1, g_tzname_dst, sizeof(g_tzname_dst), nullptr, nullptr);
}
const bool g_tz_ready = [] {
    g_tzset();
    return true;
}();
// strptime: Bionic's (libc/tzcode/strptime.c, OpenBSD's with Android's %v
// and %P), in the C locale, which is the only one Bionic's strptime knows.
// After parsing it fills tm_yday, tm_wday, tm_mon and tm_mday from what was
// given, as Bionic does.
struct StrptimeState {
    int century = 1900;  // TM_YEAR_BASE: no %C seen
    int relyear = -1;
    int fields = 0;
};
constexpr int kFieldMon = 1, kFieldMday = 2, kFieldWday = 4, kFieldYday = 8, kFieldYear = 16;
const char* const kDayNames[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
const char* const kDayAbbr[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
const char* const kMonNames[12] = {"January", "February", "March",     "April",   "May",      "June",
                                   "July",    "August",   "September", "October", "November", "December"};
const char* const kMonAbbr[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
const char* const kNaStd[4] = {"EST", "CST", "MST", "PST"};
const char* const kNaDst[4] = {"EDT", "CDT", "MDT", "PDT"};

bool sp_isspace(unsigned char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
bool sp_isdigit(unsigned char c) { return c >= '0' && c <= '9'; }

bool conv_num(const unsigned char** buf, int* dest, int llim, int ulim) {
    if (!sp_isdigit(**buf)) return false;
    int result = 0, rulim = ulim;
    do {
        result = result * 10 + (*(*buf)++ - '0');
        rulim /= 10;
    } while (result * 10 <= ulim && rulim && sp_isdigit(**buf));
    if (result < llim || result > ulim) return false;
    *dest = result;
    return true;
}
const unsigned char* find_string(const unsigned char* bp, int* tgt, const char* const* names, int n) {
    for (int i = 0; i < n; ++i) {
        const size_t len = std::strlen(names[i]);
        if (_strnicmp(names[i], reinterpret_cast<const char*>(bp), len) == 0) {
            *tgt = i;
            return bp + len;
        }
    }
    return nullptr;
}
int leaps_thru_end_of(int y) { return y >= 0 ? y / 4 - y / 100 + y / 400 : -(leaps_thru_end_of(-(y + 1)) + 1); }

const unsigned char* strptime_in(const unsigned char* bp, const char* fmt, GuestTm* tm, StrptimeState& st) {
    static const char kGmt[] = "GMT", kUtc[] = "UTC";
    while (unsigned char c = static_cast<unsigned char>(*fmt)) {
        int alt = 0;  // 1: %E, 2: %O
        if (sp_isspace(c)) {
            while (sp_isspace(*bp)) ++bp;
            ++fmt;
            continue;
        }
        if ((c = static_cast<unsigned char>(*fmt++)) != '%') {
            if (c != *bp++) return nullptr;
            continue;
        }
        auto legal = [&](int allowed) { return (alt & ~allowed) == 0; };
        auto sub = [&](const char* f) { return (bp = strptime_in(bp, f, tm, st)) != nullptr; };
        int i;
    again:
        switch (c = static_cast<unsigned char>(*fmt++)) {
            case '%':
                if (c != *bp++) return nullptr;
                break;
            case 'E':
                if (!legal(0)) return nullptr;
                alt |= 1;
                goto again;
            case 'O':
                if (!legal(0)) return nullptr;
                alt |= 2;
                goto again;
            case 'c':
                if (!legal(1) || !sub("%a %b %e %H:%M:%S %Y")) return nullptr;
                break;
            case 'D':
                if (!legal(0) || !sub("%m/%d/%y")) return nullptr;
                break;
            case 'F':
                if (!legal(0) || !sub("%Y-%m-%d")) return nullptr;
                break;
            case 'R':
                if (!legal(0) || !sub("%H:%M")) return nullptr;
                break;
            case 'r':
                if (!legal(0) || !sub("%I:%M:%S %p")) return nullptr;
                break;
            case 'T':
                if (!legal(0) || !sub("%H:%M:%S")) return nullptr;
                break;
            case 'v':
                if (!legal(0) || !sub("%e-%b-%Y")) return nullptr;
                break;
            case 'X':
                if (!legal(1) || !sub("%H:%M:%S")) return nullptr;
                break;
            case 'x':
                if (!legal(1) || !sub("%m/%d/%y")) return nullptr;
                break;
            case 'A': case 'a': {
                if (!legal(0)) return nullptr;
                size_t len = 0;
                for (i = 0; i < 7; ++i) {
                    len = std::strlen(kDayNames[i]);
                    if (_strnicmp(kDayNames[i], reinterpret_cast<const char*>(bp), len) == 0) break;
                    len = std::strlen(kDayAbbr[i]);
                    if (_strnicmp(kDayAbbr[i], reinterpret_cast<const char*>(bp), len) == 0) break;
                }
                if (i == 7) return nullptr;
                tm->tm_wday = i;
                bp += len;
                st.fields |= kFieldWday;
                break;
            }
            case 'B': case 'b': case 'h': {
                if (!legal(0)) return nullptr;
                size_t len = 0;
                for (i = 0; i < 12; ++i) {
                    len = std::strlen(kMonNames[i]);
                    if (_strnicmp(kMonNames[i], reinterpret_cast<const char*>(bp), len) == 0) break;
                    len = std::strlen(kMonAbbr[i]);
                    if (_strnicmp(kMonAbbr[i], reinterpret_cast<const char*>(bp), len) == 0) break;
                }
                if (i == 12) return nullptr;
                tm->tm_mon = i;
                bp += len;
                st.fields |= kFieldMon;
                break;
            }
            case 'C':
                if (!legal(1) || !conv_num(&bp, &i, 0, 99)) return nullptr;
                st.century = i * 100;
                break;
            case 'e':
                if (sp_isspace(*bp)) ++bp;
                [[fallthrough]];
            case 'd':
                if (!legal(2) || !conv_num(&bp, &tm->tm_mday, 1, 31)) return nullptr;
                st.fields |= kFieldMday;
                break;
            case 'k':
                if (!legal(0)) return nullptr;
                [[fallthrough]];
            case 'H':
                if (!legal(2) || !conv_num(&bp, &tm->tm_hour, 0, 23)) return nullptr;
                break;
            case 'l':
                if (!legal(0)) return nullptr;
                [[fallthrough]];
            case 'I':
                if (!legal(2) || !conv_num(&bp, &tm->tm_hour, 1, 12)) return nullptr;
                break;
            case 'j':
                if (!legal(0) || !conv_num(&bp, &tm->tm_yday, 1, 366)) return nullptr;
                tm->tm_yday--;
                st.fields |= kFieldYday;
                break;
            case 'M':
                if (!legal(2) || !conv_num(&bp, &tm->tm_min, 0, 59)) return nullptr;
                break;
            case 'm':
                if (!legal(2) || !conv_num(&bp, &tm->tm_mon, 1, 12)) return nullptr;
                tm->tm_mon--;
                st.fields |= kFieldMon;
                break;
            case 'P': case 'p':
                if (!legal(0)) return nullptr;
                if (_strnicmp("AM", reinterpret_cast<const char*>(bp), 2) == 0) {
                    if (tm->tm_hour > 12) return nullptr;
                    if (tm->tm_hour == 12) tm->tm_hour = 0;
                } else if (_strnicmp("PM", reinterpret_cast<const char*>(bp), 2) == 0) {
                    if (tm->tm_hour > 12) return nullptr;
                    if (tm->tm_hour < 12) tm->tm_hour += 12;
                } else {
                    return nullptr;
                }
                bp += 2;
                break;
            case 'S':
                if (!legal(2) || !conv_num(&bp, &tm->tm_sec, 0, 60)) return nullptr;
                break;
            case 's': {  // seconds since the epoch, as local time
                char* end = nullptr;
                errno = 0;
                const long long secs = std::strtoll(reinterpret_cast<const char*>(bp), &end, 10);
                const bool ok = end != reinterpret_cast<const char*>(bp) && secs >= 0 &&
                                !(secs == LLONG_MAX && errno == ERANGE);
                bp = reinterpret_cast<const unsigned char*>(end);
                const int64_t t = secs;
                if (!ok || !g_localtime_r(&t, tm)) return nullptr;
                st.fields = 0xffff;
                break;
            }
            case 'U': case 'W':
                if (!legal(2) || !conv_num(&bp, &i, 0, 53)) return nullptr;
                break;
            case 'w':
                if (!legal(2) || !conv_num(&bp, &tm->tm_wday, 0, 6)) return nullptr;
                st.fields |= kFieldWday;
                break;
            case 'u':
                if (!legal(2) || !conv_num(&bp, &i, 1, 7)) return nullptr;
                tm->tm_wday = i % 7;
                st.fields |= kFieldWday;
                break;
            case 'g':
                if (!conv_num(&bp, &i, 0, 99)) return nullptr;
                break;
            case 'G':
                do ++bp;
                while (sp_isdigit(*bp));
                break;
            case 'V':
                if (!conv_num(&bp, &i, 0, 53)) return nullptr;
                break;
            case 'Y':
                if (!legal(1) || !conv_num(&bp, &i, 0, 9999)) return nullptr;
                st.relyear = -1;
                tm->tm_year = i - 1900;
                st.fields |= kFieldYear;
                break;
            case 'y':
                if (!legal(3) || !conv_num(&bp, &st.relyear, 0, 99)) return nullptr;
                break;
            case 'Z':
                g_tzset();
                if (std::strncmp(reinterpret_cast<const char*>(bp), kGmt, 3) == 0 ||
                    std::strncmp(reinterpret_cast<const char*>(bp), kUtc, 3) == 0) {
                    tm->tm_isdst = 0;
                    tm->tm_gmtoff = 0;
                    tm->tm_zone = bp[0] == 'G' ? kGmt : kUtc;
                    bp += 3;
                } else {
                    const unsigned char* ep = find_string(bp, &i, g_tzname, 2);
                    if (!ep) return nullptr;
                    tm->tm_isdst = i;
                    tm->tm_gmtoff = -g_timezone;
                    tm->tm_zone = g_tzname[i];
                    bp = ep;
                }
                break;
            case 'z': {
                bool neg = false;
                while (sp_isspace(*bp)) ++bp;
                switch (*bp++) {
                    case 'G':
                        if (*bp++ != 'M') return nullptr;
                        [[fallthrough]];
                    case 'U':
                        if (*bp++ != 'T') return nullptr;
                        [[fallthrough]];
                    case 'Z':
                        tm->tm_isdst = 0;
                        tm->tm_gmtoff = 0;
                        tm->tm_zone = kUtc;
                        continue;
                    case '+': break;
                    case '-': neg = true; break;
                    default: {
                        --bp;
                        if (const unsigned char* ep = find_string(bp, &i, kNaStd, 4)) {
                            tm->tm_gmtoff = (-5 - i) * 3600;
                            tm->tm_zone = kNaStd[i];
                            bp = ep;
                            continue;
                        }
                        if (const unsigned char* ep = find_string(bp, &i, kNaDst, 4)) {
                            tm->tm_isdst = 1;
                            tm->tm_gmtoff = (-4 - i) * 3600;
                            tm->tm_zone = kNaDst[i];
                            bp = ep;
                            continue;
                        }
                        return nullptr;
                    }
                }
                if (!sp_isdigit(bp[0]) || !sp_isdigit(bp[1])) return nullptr;
                int offs = ((bp[0] - '0') * 10 + (bp[1] - '0')) * 3600;
                bp += 2;
                if (*bp == ':') ++bp;
                if (sp_isdigit(*bp)) {
                    offs += (*bp++ - '0') * 600;
                    if (!sp_isdigit(*bp)) return nullptr;
                    offs += (*bp++ - '0') * 60;
                }
                tm->tm_isdst = 0;
                tm->tm_gmtoff = neg ? -offs : offs;
                tm->tm_zone = nullptr;
                break;
            }
            case 'n': case 't':
                if (!legal(0)) return nullptr;
                while (sp_isspace(*bp)) ++bp;
                break;
            default:
                return nullptr;
        }
    }
    return bp;
}

WINAPK_GUEST_ABI char* g_strptime(const char* buf, const char* fmt, GuestTm* tm) {
    StrptimeState st;
    const unsigned char* bp = strptime_in(reinterpret_cast<const unsigned char*>(buf), fmt, tm, st);
    if (!bp) return nullptr;
    // %y last, as a %C may come after it.
    if (st.relyear != -1) {
        if (st.century == 1900) tm->tm_year = st.relyear <= 68 ? st.relyear + 100 : st.relyear;
        else tm->tm_year = st.relyear + st.century - 1900;
        st.fields |= kFieldYear;
    }
    if (st.fields & kFieldYear) {
        static const int kMonLengths[2][12] = {{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31},
                                               {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}};
        const int year = tm->tm_year + 1900;
        const int* lens = kMonLengths[(year % 4 == 0 && year % 100 != 0) || year % 400 == 0];
        if (!(st.fields & kFieldYday) && (st.fields & kFieldMon) && (st.fields & kFieldMday)) {
            tm->tm_yday = tm->tm_mday - 1;
            for (int i = 0; i < tm->tm_mon; ++i) tm->tm_yday += lens[i];
            st.fields |= kFieldYday;
        }
        if (st.fields & kFieldYday) {
            int days = tm->tm_yday;
            if (!(st.fields & kFieldWday)) {
                // EPOCH_WDAY 4 (Thursday), EPOCH_YEAR 1970, 365 % 7 == 1.
                tm->tm_wday = (4 + ((year - 1970) % 7) * 1 + leaps_thru_end_of(year - 1) - leaps_thru_end_of(1969) +
                               tm->tm_yday) % 7;
                if (tm->tm_wday < 0) tm->tm_wday += 7;
            }
            if (!(st.fields & kFieldMon)) {
                tm->tm_mon = 0;
                while (tm->tm_mon < 12 && days >= lens[tm->tm_mon]) days -= lens[tm->tm_mon++];
            }
            if (!(st.fields & kFieldMday)) tm->tm_mday = days + 1;
        }
    }
    return const_cast<char*>(reinterpret_cast<const char*>(bp));
}

// <netinet/in.h>'s constants: :: and ::1.
unsigned char g_in6addr_any[16] = {};
unsigned char g_in6addr_loopback[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};

// ---- memory mapping -----------------------------------------------------------------
// Linux values: PROT_READ 1, WRITE 2, EXEC 4; MAP_SHARED 1, PRIVATE 2, FIXED
// 0x10, ANONYMOUS 0x20.
DWORD win_protect(int prot) {
    const bool r = prot & 1, w = prot & 2, x = prot & 4;
    if (x) return w ? PAGE_EXECUTE_READWRITE : r ? PAGE_EXECUTE_READ : PAGE_EXECUTE;
    if (w) return PAGE_READWRITE;
    if (r) return PAGE_READONLY;
    return PAGE_NOACCESS;
}

std::mutex g_maps_lock;
std::map<uintptr_t, size_t> g_maps;  // reservations made here, by base

// MAP_FIXED over address space the process already holds: a guest reserves a
// range with PROT_NONE and maps pieces of it in place. The Dart VM does this
// for every page of its compressed-pointer heap (a 4 GB-aligned reservation;
// Flutter apps: City Car, LocalSend). VirtualAlloc cannot reserve what is
// reserved, so the pages are committed, or for PROT_NONE decommitted, where
// they are; Linux hands out fresh zero pages there, so committed ones are
// decommitted first. Region by region, as a range may span allocations. False
// when any of the range is free or not private memory: the caller maps it
// anew.
bool map_in_place(void* addr, size_t len, bool commit) {
    uint8_t* const lo = static_cast<uint8_t*>(addr);
    uint8_t* const hi = lo + len;
    for (uint8_t* p = lo; p < hi;) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(p, &mbi, sizeof mbi) || mbi.State == MEM_FREE || mbi.Type != MEM_PRIVATE) return false;
        p = static_cast<uint8_t*>(mbi.BaseAddress) + mbi.RegionSize;
    }
    // Region by region: VirtualFree and VirtualAlloc work within one allocation.
    for (uint8_t* p = lo; p < hi;) {
        MEMORY_BASIC_INFORMATION mbi;
        VirtualQuery(p, &mbi, sizeof mbi);
        uint8_t* const end = std::min(hi, static_cast<uint8_t*>(mbi.BaseAddress) + mbi.RegionSize);
        const size_t n = static_cast<size_t>(end - p);
        if (mbi.State == MEM_COMMIT) VirtualFree(p, n, MEM_DECOMMIT);
        if (commit && !VirtualAlloc(p, n, MEM_COMMIT, PAGE_READWRITE)) return false;
        p = end;
    }
    return true;
}

// MAP_SHARED mappings of a file (and read-only private ones): views of the
// file itself, by the address the guest got. A private copy (the fallback below) never reaches the file, and
// two mappings of one file never see each other's writes: Realm (Bit) writes
// its lock file's header through one mapping and reads `init_complete` back
// through another, and spun on 0 for ever; MMKV and SQLite's shared memory
// keep their data in such mappings too.
struct SharedView {
    void* view;  // what MapViewOfFile returned: the offset rounded down to the allocation granularity
    size_t len;  // what the guest asked for, from the address it got
};
std::map<uintptr_t, SharedView> g_views;  // under g_maps_lock

// A view of `len` bytes of the file `fd` has open, from `off`, or null to fall
// back to a private copy: a private exec or a MAP_FIXED mapping, a descriptor without
// a file, a range past the file's last page (Linux maps it and faults on
// access; a section cannot be larger than the file without growing it), an
// empty file (no section), or a read-only file asked for writing.
//
// An executable MAP_SHARED view is made too when the file allows it (memfd_create's do): a JIT that maps
// one anonymous file twice, writable and executable, writes code through the one and runs it through the
// other, which a private copy would never show it. A private executable mapping stays a copy.
void* map_shared_view(size_t len, int prot, int fd, int64_t off, bool shared) {
    if (((prot & 4) && !shared) || off < 0 || fd_object(fd)) return nullptr;
    const intptr_t h = _get_osfhandle(fd);
    if (h == -1) return nullptr;
    const HANDLE file = reinterpret_cast<HANDLE>(h);
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart == 0) return nullptr;
    const uint64_t last_page = (static_cast<uint64_t>(size.QuadPart) + 4095) & ~uint64_t{4095};
    if (static_cast<uint64_t>(off) + len > last_page) return nullptr;
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uint64_t base = static_cast<uint64_t>(off) & ~(static_cast<uint64_t>(si.dwAllocationGranularity) - 1);
    const size_t delta = static_cast<size_t>(static_cast<uint64_t>(off) - base);
    const bool write = prot & 2, exec = prot & 4;
    // Size 0: the section is the file as it is now, so the file does not grow. An executable section
    // needs a file opened for execution; one that is not gets no view (and a copy instead).
    const DWORD page = exec ? (write ? PAGE_EXECUTE_READWRITE : PAGE_EXECUTE_READ) : (write ? PAGE_READWRITE : PAGE_READONLY);
    const HANDLE section = CreateFileMappingW(file, nullptr, page, 0, 0, nullptr);
    if (!section) return nullptr;
    // To the section's end when the range reaches into the last page: a view
    // covers whole pages, so its tail past the file reads as zeros, as on Linux.
    const bool to_end = static_cast<uint64_t>(off) + len > static_cast<uint64_t>(size.QuadPart);
    const DWORD access = (write ? FILE_MAP_WRITE : FILE_MAP_READ) | (exec ? FILE_MAP_EXECUTE : 0);
    void* view = MapViewOfFile(section, access, static_cast<DWORD>(base >> 32),
                               static_cast<DWORD>(base), to_end ? 0 : delta + len);
    CloseHandle(section);  // the view keeps the section alive
    if (!view) return nullptr;
    if (prot == 0) {
        DWORD old;
        VirtualProtect(view, delta + len, PAGE_NOACCESS, &old);
    }
    void* p = static_cast<char*>(view) + delta;
    std::lock_guard<std::mutex> hold(g_maps_lock);
    g_views[reinterpret_cast<uintptr_t>(p)] = SharedView{view, len};
    return p;
}

// A writable MAP_SHARED mapping that could not be a view (above: a file still empty, or a range past its
// end, both of which Linux maps) is a private copy, and what the guest writes there has to reach the file
// some other way: a library that creates a file, maps its header and only then grows it wrote the header
// into the copy, and the file kept none of it. Play services' search index (Icing) is laid out so: its
// files came back with a zero checksum and an empty trie header, which it takes for corruption it cannot
// repair, and the process aborted at every start. The copy is written back, page by page where it
// changed, when the guest syncs or unmaps it, up to the file's size at that moment, as the kernel drops
// what lies past the end. Pages the guest did not touch are left to whatever else wrote the file (pwrite
// into a mapped range). Until then another reader of the file does not see the writes; a view does.
struct SharedCopy {
    HANDLE file;        // our own handle: the guest may close its descriptor right after mmap
    int64_t off;
    size_t len;
    char* shadow;       // the bytes as last read from or written to the file
};
std::map<uintptr_t, SharedCopy> g_copies;  // under g_maps_lock
constexpr size_t kSharedCopyMax = size_t{64} << 20;  // the shadow doubles the memory: small mappings only

void remember_shared_copy(void* p, size_t len, int fd, int64_t off) {
    if (len == 0 || len > kSharedCopyMax || off < 0 || fd_object(fd)) return;
    const intptr_t h = _get_osfhandle(fd);
    if (h == -1) return;
    HANDLE file = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), reinterpret_cast<HANDLE>(h), GetCurrentProcess(), &file, 0, FALSE,
                         DUPLICATE_SAME_ACCESS)) {
        return;
    }
    char* shadow = static_cast<char*>(std::malloc(len));
    if (!shadow) {
        CloseHandle(file);
        return;
    }
    std::memcpy(shadow, p, len);
    std::lock_guard<std::mutex> hold(g_maps_lock);
    g_copies[reinterpret_cast<uintptr_t>(p)] = SharedCopy{file, off, len, shadow};
}

// Writes the changed pages of `c` within [from, from + n) of the copy to the file. Under g_maps_lock.
void flush_shared_copy(uintptr_t base, SharedCopy& c, size_t from, size_t n) {
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(c.file, &size)) return;
    const int64_t in_file = size.QuadPart - c.off;  // how much of the mapping the file holds now
    if (in_file <= 0) return;
    const size_t end = std::min({c.len, from + n, static_cast<size_t>(in_file)});
    const char* mem = reinterpret_cast<const char*>(base);
    for (size_t at = from & ~size_t{4095}; at < end; at += 4096) {
        const size_t count = std::min<size_t>(4096, end - at);
        if (std::memcmp(mem + at, c.shadow + at, count) == 0) continue;
        OVERLAPPED where{};
        const uint64_t pos = static_cast<uint64_t>(c.off) + at;
        where.Offset = static_cast<DWORD>(pos);
        where.OffsetHigh = static_cast<DWORD>(pos >> 32);
        DWORD wrote = 0;
        if (WriteFile(c.file, mem + at, static_cast<DWORD>(count), &wrote, &where) && wrote == count) {
            std::memcpy(c.shadow + at, mem + at, count);
        }
    }
}

// MAP_FIXED of a file into a reservation this file made (PROT_NONE anonymous):
// Realm reserves a 64 MB section and maps its database at the start of it,
// then grows the mapping in place. A view can only go where nothing is
// allocated, so a reservation nothing in which is committed yet is released
// and made again around the view: before it, and after it from the next
// allocation-granularity boundary. Null (the private copy) for anything else:
// an address or offset off the allocation granularity (Realm then makes a new
// mapping instead of growing this one), memory in use, or a file range a
// view cannot cover (see map_shared_view).
void* map_fixed_view(void* addr, size_t len, int prot, int fd, int64_t off) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity;
    const auto a = reinterpret_cast<uintptr_t>(addr);
    if ((prot & 4) || off < 0 || (a % gran) || (static_cast<uint64_t>(off) % gran) || fd_object(fd)) return nullptr;
    const intptr_t h = _get_osfhandle(fd);
    if (h == -1) return nullptr;
    const HANDLE file = reinterpret_cast<HANDLE>(h);
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart == 0) return nullptr;
    const uint64_t last_page = (static_cast<uint64_t>(size.QuadPart) + 4095) & ~uint64_t{4095};
    if (static_cast<uint64_t>(off) + len > last_page) return nullptr;
    std::lock_guard<std::mutex> hold(g_maps_lock);
    auto it = g_maps.upper_bound(a);
    if (it == g_maps.begin()) return nullptr;
    --it;
    const uintptr_t base = it->first, end = it->first + it->second;
    if (a + len > end) return nullptr;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(reinterpret_cast<void*>(base), &mbi, sizeof mbi) || mbi.State != MEM_RESERVE ||
        reinterpret_cast<uintptr_t>(mbi.AllocationBase) != base ||
        reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize < end) {
        return nullptr;  // something in it is committed (or it is not one allocation)
    }
    const bool write = prot & 2;
    const HANDLE section = CreateFileMappingW(file, nullptr, write ? PAGE_READWRITE : PAGE_READONLY, 0, 0, nullptr);
    if (!section) return nullptr;
    const bool to_end = static_cast<uint64_t>(off) + len > static_cast<uint64_t>(size.QuadPart);
    VirtualFree(reinterpret_cast<void*>(base), 0, MEM_RELEASE);
    g_maps.erase(it);
    if (a > base && VirtualAlloc(reinterpret_cast<void*>(base), a - base, MEM_RESERVE, PAGE_NOACCESS)) {
        g_maps[base] = a - base;
    }
    void* view = MapViewOfFileEx(section, write ? FILE_MAP_WRITE : FILE_MAP_READ,
                                 static_cast<DWORD>(static_cast<uint64_t>(off) >> 32), static_cast<DWORD>(off),
                                 to_end ? 0 : len, addr);
    CloseHandle(section);
    uintptr_t tail = a;
    if (view) {
        MEMORY_BASIC_INFORMATION v{};
        VirtualQuery(view, &v, sizeof v);
        tail = (a + v.RegionSize + gran - 1) / gran * gran;
        if (prot == 0) {
            DWORD old;
            VirtualProtect(view, len, PAGE_NOACCESS, &old);
        }
        g_views[a] = SharedView{view, len};
    }
    if (tail < end && VirtualAlloc(reinterpret_cast<void*>(tail), end - tail, MEM_RESERVE, PAGE_NOACCESS)) {
        g_maps[tail] = end - tail;
    }
    return view;
}

// True when [addr, addr + len) touches a shared file view.
bool in_shared_view(const void* addr, size_t len) {
    const auto a = reinterpret_cast<uintptr_t>(addr);
    std::lock_guard<std::mutex> hold(g_maps_lock);
    // Views do not overlap: only the last one starting before the range's end can reach into it.
    auto it = g_views.lower_bound(a + len);
    if (it == g_views.begin()) return false;
    --it;
    return it->first + it->second.len > a;
}

// Linux's mprotect over Windows' regions. A Linux mapping is one range of
// pages whatever happened to them; on Windows a range is a run of regions
// (VirtualQuery's), each in one allocation, reserved or committed, and
// VirtualProtect and VirtualAlloc fail for the whole call when the range
// reaches past one allocation, and VirtualProtect when any page is only
// reserved. Allocators reserve with PROT_NONE and then open and close pieces
// with mprotect, across what were separate mappings too: V8's guard pages
// beside a code chunk are PROT_NONE over pages it never opened (J2V8 aborted
// in "page_allocator_->SetPermissions"). So region by region: a reserved page
// is committed (fresh zeros, as an anonymous page is on first touch) when it
// is opened, and left as it is for PROT_NONE, which it already faults as;
// committed pages only change their protection and keep their contents, as
// Linux's do. ENOMEM when any page is not mapped, as Linux, before anything
// changes.
int protect_range(void* addr, size_t len, int prot) {
    const auto lo = reinterpret_cast<uintptr_t>(addr);
    const uintptr_t hi = (lo + len + 4095) & ~uintptr_t{4095};
    for (uintptr_t p = lo; p < hi;) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(reinterpret_cast<void*>(p), &mbi, sizeof mbi) || mbi.State == MEM_FREE) {
            *guest_errno() = kENOMEM;
            return -1;
        }
        p = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    // x86_64 guest code asked to be executable runs only once its SYSCALL instructions are found
    // (x86_syscall.h): until its first run it gets everything else it asked for.
    prot = winapk::x86::exec_protection(addr, len, prot);
    const DWORD want = win_protect(prot);
    for (uintptr_t p = lo; p < hi;) {
        MEMORY_BASIC_INFORMATION mbi;
        VirtualQuery(reinterpret_cast<void*>(p), &mbi, sizeof mbi);
        const uintptr_t end = std::min(hi, reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize);
        void* const at = reinterpret_cast<void*>(p);
        const size_t n = end - p;
        DWORD old;
        const bool ok = mbi.State == MEM_RESERVE ? prot == 0 || VirtualAlloc(at, n, MEM_COMMIT, want)
                                                 : VirtualProtect(at, n, want, &old) != 0;
        if (!ok) {
            set_errno_from_win32(GetLastError());
            return -1;
        }
        p = end;
    }
    return 0;
}

// Whether [p, p + n) lies in a mapping g_mmap made (g_maps). Under g_maps_lock.
bool in_own_mapping(uintptr_t p, size_t n) {
    auto it = g_maps.upper_bound(p);
    if (it == g_maps.begin()) return false;
    --it;
    return p + n <= it->first + ((it->second + 4095) & ~size_t{4095});
}

WINAPK_GUEST_ABI void* g_mmap(void* addr, size_t len, int prot, int flags, int fd, int64_t off) {
    void* const kFailed = reinterpret_cast<void*>(-1);
    if (len == 0) {
        *guest_errno() = kEINVAL;
        return kFailed;
    }
    // MAP_FIXED maps at addr or fails; a mapping somewhere else would leave
    // the guest writing to the address it asked for.
    const bool fixed = flags & 0x10;
    void* want = fixed ? addr : nullptr;
    const bool anonymous = (flags & 0x20) || fd < 0 || fd_is_zero_device(fd);
    // MAP_SHARED, and MAP_PRIVATE read-only: on Linux a private page reads the
    // file's current bytes until the process writes it, so a read-only private
    // mapping sees later writes to the file too. Realm reads each commit
    // through a MAP_SHARED | MAP_FIXED mapping of its database in a section it
    // reserved; a copy taken at mmap kept the new, empty file ("Invalid top
    // array size (ref: 128, array size: 0)").
    if (((flags & 3) == 1 || ((flags & 3) == 2 && !(prot & 2))) && !anonymous) {
        if (void* v = fixed ? map_fixed_view(addr, len, prot, fd, off) : map_shared_view(len, prot, fd, off, (flags & 3) == 1)) return v;
    }
    void* p = nullptr;
    if (fixed && map_in_place(addr, len, prot != 0 || !anonymous)) {
        if (prot == 0 && anonymous) return addr;
        p = addr;
    } else if (prot == 0 && anonymous) {
        // An address-space reservation (allocators reserve gigabytes this way
        // and commit pieces with mprotect or MAP_FIXED). Only reserving keeps
        // it off the commit charge, as Linux's overcommit does.
        void* r = VirtualAlloc(want, len, MEM_RESERVE, PAGE_NOACCESS);
        if (!r) {
            *guest_errno() = kENOMEM;
            return kFailed;
        }
        std::lock_guard<std::mutex> hold(g_maps_lock);
        g_maps[reinterpret_cast<uintptr_t>(r)] = len;
        return r;
    } else {
        // The pages are committed read-write first so a file's contents can
        // be copied in; the requested protection follows.
        p = VirtualAlloc(want, len, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!p) {
            *guest_errno() = kENOMEM;
            return kFailed;
        }
        std::lock_guard<std::mutex> hold(g_maps_lock);
        g_maps[reinterpret_cast<uintptr_t>(p)] = len;
    }
    if (!(flags & 0x20) && fd >= 0) {
        // A file mapping: a private copy of the file's bytes (MAP_PRIVATE, or a
        // MAP_SHARED one map_shared_view could not make a view of): writes are
        // not carried back to the file.
        const int64_t at = _lseeki64(fd, 0, SEEK_CUR);
        if (_lseeki64(fd, off, SEEK_SET) >= 0) {
            size_t done = 0;
            while (done < len) {
                const int r = _read(fd, static_cast<char*>(p) + done,
                                    static_cast<unsigned>((len - done) > 0x40000000 ? 0x40000000 : len - done));
                if (r <= 0) break;
                done += static_cast<size_t>(r);
            }
        }
        if (at >= 0) _lseeki64(fd, at, SEEK_SET);
        if ((flags & 3) == 1 && (prot & 2)) remember_shared_copy(p, len, fd, off);
    }
    protect_range(p, len, prot);  // a MAP_FIXED range may span allocations
    return p;
}
WINAPK_GUEST_ABI int g_munmap(void* addr, size_t len) {
    winapk::x86::forget(addr, len);
    std::lock_guard<std::mutex> hold(g_maps_lock);
    const auto a = reinterpret_cast<uintptr_t>(addr);
    if (auto v = g_views.find(a); v != g_views.end()) {
        // A view goes as a whole; unmapping only its head leaves it all mapped
        // (a view cannot be cut), which only keeps memory the guest gave up.
        if (len >= v->second.len) {
            UnmapViewOfFile(v->second.view);
            g_views.erase(v);
            // The rest of a reservation the view was mapped into (map_fixed_view) goes with it.
            for (auto r = g_maps.lower_bound(a); r != g_maps.end() && r->first < a + len;) {
                VirtualFree(reinterpret_cast<void*>(r->first), 0, MEM_RELEASE);
                r = g_maps.erase(r);
            }
        }
        return 0;
    }
    if (auto c = g_copies.find(a); c != g_copies.end()) {
        flush_shared_copy(a, c->second, 0, c->second.len);
        if (len >= c->second.len) {
            CloseHandle(c->second.file);
            std::free(c->second.shadow);
            g_copies.erase(c);
        }
    }
    // Region by region, as the range may cover several mappings (VirtualFree
    // works within one allocation): a mapping made here and covered whole is
    // released; of anything else the pages are decommitted and the
    // reservation kept (a later MAP_FIXED may map there again).
    const uintptr_t end = (a + len + 4095) & ~uintptr_t{4095};
    for (uintptr_t p = a; p < end;) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(reinterpret_cast<void*>(p), &mbi, sizeof mbi)) break;
        const auto base = reinterpret_cast<uintptr_t>(mbi.AllocationBase);
        uintptr_t next = std::min(end, reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize);
        if (mbi.State != MEM_FREE && mbi.Type == MEM_PRIVATE) {
            auto it = g_maps.find(base);
            if (it != g_maps.end() && base >= a && base + it->second <= end) {
                next = std::max(next, (base + it->second + 4095) & ~uintptr_t{4095});
                VirtualFree(mbi.AllocationBase, 0, MEM_RELEASE);
                g_maps.erase(it);
            } else if (mbi.State == MEM_COMMIT) {
                VirtualFree(reinterpret_cast<void*>(p), next - p, MEM_DECOMMIT);
            }
        }
        p = next;
    }
    return 0;
}
WINAPK_GUEST_ABI int g_mprotect(void* addr, size_t len, int prot) {
    if (reinterpret_cast<uintptr_t>(addr) & 4095) {
        *guest_errno() = kEINVAL;
        return -1;
    }
    if (len == 0) return 0;
    return protect_range(addr, len, prot);
}
WINAPK_GUEST_ABI int g_madvise(void* addr, size_t len, int advice) {
    // MADV_DONTNEED: private pages read back as zeros; a shared file view
    // reads the file again, which it always does. Region by region, as the
    // range may hold reserved pages (which are zeros already) and committed
    // ones of any protection: in a mapping made here they are decommitted and
    // committed again, which frees the memory and keeps the protection, as
    // Linux drops the pages; elsewhere (a thread's stack, the heap) writable
    // pages are cleared where they are.
    const auto lo = reinterpret_cast<uintptr_t>(addr);
    if (lo & 4095) {
        *guest_errno() = kEINVAL;
        return -1;
    }
    if (advice != 4 || len == 0 || in_shared_view(addr, len)) return 0;
    const uintptr_t hi = (lo + len + 4095) & ~uintptr_t{4095};
    std::lock_guard<std::mutex> hold(g_maps_lock);
    for (uintptr_t p = lo; p < hi;) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(reinterpret_cast<void*>(p), &mbi, sizeof mbi)) break;
        const uintptr_t end = std::min(hi, reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize);
        void* const at = reinterpret_cast<void*>(p);
        const size_t n = end - p;
        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE && !(mbi.Protect & PAGE_GUARD) &&
            in_own_mapping(p, n)) {
            if (VirtualFree(at, n, MEM_DECOMMIT)) VirtualAlloc(at, n, MEM_COMMIT, mbi.Protect);
        } else if (mbi.State == MEM_COMMIT && (mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE))) {
            std::memset(at, 0, std::min(n, lo + len - p));
        }
        p = end;
    }
    return 0;
}
// A shared view's changes are the file's already (the system cache); msync
// starts writing them out. Private copies have nothing to write.
WINAPK_GUEST_ABI int g_msync(void* addr, size_t len, int) {
    if (in_shared_view(addr, len)) {
        FlushViewOfFile(addr, len);
        return 0;
    }
    // A copy that stands in for a shared mapping (remember_shared_copy): this is when it reaches the file.
    std::lock_guard<std::mutex> hold(g_maps_lock);
    const auto a = reinterpret_cast<uintptr_t>(addr);
    auto c = g_copies.upper_bound(a);
    if (c != g_copies.begin()) {
        --c;
        if (a < c->first + c->second.len) flush_shared_copy(c->first, c->second, a - c->first, len);
    }
    return 0;
}
// mlock(2) family on VirtualLock. Linux pins the pages of the range in memory
// (ENOMEM when part of it is not mapped, or when it would pass what the
// process may lock); Windows pins pages in the working set, as many as the
// process's minimum working set allows, so a lock that does not fit raises
// that minimum by the range and tries again before it answers ENOMEM, as the
// kernel answers over RLIMIT_MEMLOCK. Pages only reserved (a PROT_NONE
// mapping) or with no access have nothing to pin and are skipped: Linux
// marks them locked without faulting them in. munlock of pages that were
// never locked succeeds, as on Linux.
std::mutex g_lock_lock;
std::map<uintptr_t, size_t> g_locked;  // ranges mlock pinned, by start (for munlockall)

// Page-aligned [lo, hi) of a range, or false (EINVAL) when it wraps.
bool lock_range(const void* addr, size_t len, uintptr_t* lo, uintptr_t* hi) {
    const auto a = reinterpret_cast<uintptr_t>(addr);
    if (len > UINTPTR_MAX - a - 4095) return false;
    *lo = a & ~uintptr_t{4095};
    *hi = (a + len + 4095) & ~uintptr_t{4095};
    return true;
}

// Whether every page of [lo, hi) is mapped (reserved or committed).
bool all_mapped(uintptr_t lo, uintptr_t hi) {
    for (uintptr_t p = lo; p < hi;) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(reinterpret_cast<void*>(p), &mbi, sizeof mbi) || mbi.State == MEM_FREE) return false;
        p = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    return true;
}

// Runs `fn(at, n)` over the committed, accessible regions of [lo, hi).
template <typename Fn> bool each_lockable(uintptr_t lo, uintptr_t hi, Fn fn) {
    for (uintptr_t p = lo; p < hi;) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(reinterpret_cast<void*>(p), &mbi, sizeof mbi)) return false;
        const uintptr_t end = std::min(hi, reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize);
        if (mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
            !fn(reinterpret_cast<void*>(p), end - p)) {
            return false;
        }
        p = end;
    }
    return true;
}

bool pin(void* at, size_t n) {
    if (VirtualLock(at, n)) return true;
    if (GetLastError() != ERROR_WORKING_SET_QUOTA) return false;
    SIZE_T min_ws = 0, max_ws = 0;
    if (!GetProcessWorkingSetSize(GetCurrentProcess(), &min_ws, &max_ws)) return false;
    // The maximum is a soft limit unless the process asked for a hard one; it has to stay above the minimum.
    if (!SetProcessWorkingSetSize(GetCurrentProcess(), min_ws + n, std::max<SIZE_T>(max_ws, min_ws + n + (1u << 20)))) {
        return false;
    }
    return VirtualLock(at, n) != 0;
}

WINAPK_GUEST_ABI int g_mlock(const void* addr, size_t len) {
    uintptr_t lo, hi;
    if (!lock_range(addr, len, &lo, &hi)) return *guest_errno() = kEINVAL, -1;
    if (lo == hi) return 0;
    if (!all_mapped(lo, hi)) return *guest_errno() = kENOMEM, -1;
    if (!each_lockable(lo, hi, pin)) return *guest_errno() = kENOMEM, -1;
    std::lock_guard<std::mutex> hold(g_lock_lock);
    size_t& n = g_locked[lo];
    n = std::max(n, static_cast<size_t>(hi - lo));
    return 0;
}
// mlock2(addr, len, flags): MLOCK_ONFAULT (1) locks pages as they are touched; pinning them now is the
// same for what the caller sees.
WINAPK_GUEST_ABI int g_mlock2(const void* addr, size_t len, unsigned flags) {
    if (flags & ~1u) return *guest_errno() = kEINVAL, -1;
    return g_mlock(addr, len);
}
WINAPK_GUEST_ABI int g_munlock(const void* addr, size_t len) {
    uintptr_t lo, hi;
    if (!lock_range(addr, len, &lo, &hi)) return *guest_errno() = kEINVAL, -1;
    if (lo == hi) return 0;
    if (!all_mapped(lo, hi)) return *guest_errno() = kENOMEM, -1;
    each_lockable(lo, hi, [](void* at, size_t n) {
        VirtualUnlock(at, n);  // ERROR_NOT_LOCKED for pages that were not: Linux does not mind
        return true;
    });
    std::lock_guard<std::mutex> hold(g_lock_lock);
    // Ranges inside [lo, hi) are forgotten; one that only overlaps it stays listed (munlockall's
    // VirtualUnlock of pages no longer locked is harmless).
    for (auto it = g_locked.lower_bound(lo); it != g_locked.end() && it->first + it->second <= hi;) {
        it = g_locked.erase(it);
    }
    return 0;
}
// mlockall: MCL_CURRENT 1, MCL_FUTURE 2, MCL_ONFAULT 4 (only with one of the others). Every page the
// process has, or with MCL_FUTURE every page it maps later, is more than Windows lets a process pin, so
// the call fails as Linux's does when the locked memory would pass the process's limit: ENOMEM, with
// nothing locked.
WINAPK_GUEST_ABI int g_mlockall(int flags) {
    if (flags == 0 || (flags & ~7) || flags == 4) return *guest_errno() = kEINVAL, -1;
    static std::atomic<bool> said{false};
    say_once(said, "mlockall()", "Windows cannot pin all of a process's memory; the call fails with ENOMEM");
    return *guest_errno() = kENOMEM, -1;
}
WINAPK_GUEST_ABI int g_munlockall() {
    std::lock_guard<std::mutex> hold(g_lock_lock);
    for (const auto& [lo, n] : g_locked) {
        each_lockable(lo, lo + n, [](void* at, size_t m) {
            VirtualUnlock(at, m);
            return true;
        });
    }
    g_locked.clear();
    return 0;
}

// ---- system properties ---------------------------------------------------------------
std::mutex g_props_lock;
std::map<std::string, std::string>& props() {
    // What a device has before the framework pushes its own values.
    static std::map<std::string, std::string> m{
        {"ro.build.version.sdk", "29"},
        {"ro.build.version.release", "10"},
        {"ro.product.cpu.abi", "x86_64"},
        {"ro.product.cpu.abilist", "x86_64"},
        {"ro.product.cpu.abilist64", "x86_64"},
        {"ro.product.cpu.abilist32", ""},
        {"ro.kernel.qemu", "0"},
        {"ro.debuggable", "0"},
        {"ro.secure", "1"},
    };
    // An app shown an arm64 device (arm64_device) is shown one with a radio, as phones are: Virbox
    // Protector stops an app whose baseband is empty, which only an emulator's is. "unknown" is what
    // Build.RADIO says, and is enough.
    static const bool radio = [] {
        if (arm64_device()) m.emplace("gsm.version.baseband", "unknown");
        return true;
    }();
    (void)radio;
    return m;
}

constexpr size_t kPropValueMax = 92;  // PROP_VALUE_MAX

// A property's serial, as Bionic lays it out: the value's length in the top byte, and a number that
// changes with every new value. The area's counts every change of any.
uint32_t g_props_serial = 0;  // these under g_props_lock
std::map<std::string, uint32_t>& prop_changes() {
    static std::map<std::string, uint32_t> m;
    return m;
}
std::condition_variable g_props_changed;
uint32_t prop_serial(const std::pair<const std::string, std::string>& e) {
    const auto changes = prop_changes().find(e.first);
    return static_cast<uint32_t>(std::min(e.second.size(), kPropValueMax - 1)) << 24 |
           ((changes == prop_changes().end() ? 0 : changes->second) << 1 & 0xffffff);
}

// __system_property_get: the value's length, 0 (and "") when unset.
WINAPK_GUEST_ABI int g_property_get(const char* name, char* value) {
    std::lock_guard<std::mutex> hold(g_props_lock);
    auto it = props().find(name ? name : "");
    if (it == props().end()) {
        value[0] = '\0';
        return 0;
    }
    const size_t n = it->second.size() < kPropValueMax - 1 ? it->second.size() : kPropValueMax - 1;
    std::memcpy(value, it->second.data(), n);
    value[n] = '\0';
    return static_cast<int>(n);
}
// __system_property_find hands out an opaque prop_info: here the map entry.
WINAPK_GUEST_ABI const void* g_property_find(const char* name) {
    std::lock_guard<std::mutex> hold(g_props_lock);
    auto it = props().find(name ? name : "");
    return it == props().end() ? nullptr : &*it;
}
WINAPK_GUEST_ABI int g_property_read(const void* pi, char* name, char* value) {
    const auto* e = static_cast<const std::pair<const std::string, std::string>*>(pi);
    if (name) {
        std::strncpy(name, e->first.c_str(), 31);
        name[31] = '\0';
    }
    std::strncpy(value, e->second.c_str(), kPropValueMax - 1);
    value[kPropValueMax - 1] = '\0';
    return static_cast<int>(std::strlen(value));
}
using PropCallback = void(WINAPK_GUEST_ABI*)(void*, const char*, const char*, uint32_t);
WINAPK_GUEST_ABI void g_property_read_callback(const void* pi, PropCallback cb, void* cookie) {
    const auto* e = static_cast<const std::pair<const std::string, std::string>*>(pi);
    std::string value;
    uint32_t serial;
    {
        std::lock_guard<std::mutex> hold(g_props_lock);
        value = e->second;
        serial = prop_serial(*e);
    }
    cb(cookie, e->first.c_str(), value.c_str(), serial);
}
WINAPK_GUEST_ABI uint32_t g_property_area_serial() {
    std::lock_guard<std::mutex> hold(g_props_lock);
    return g_props_serial;
}
WINAPK_GUEST_ABI uint32_t g_property_serial(const void* pi) {
    std::lock_guard<std::mutex> hold(g_props_lock);
    return prop_serial(*static_cast<const std::pair<const std::string, std::string>*>(pi));
}
// Until the property (any, for a null one) is no longer at `old`, at most `timeout`; false when that ran out.
WINAPK_GUEST_ABI bool g_property_wait(const void* pi, uint32_t old, uint32_t* now, const GuestTimespec* timeout) {
    const auto* e = static_cast<const std::pair<const std::string, std::string>*>(pi);
    std::unique_lock<std::mutex> hold(g_props_lock);
    uint32_t serial = old;
    const auto changed = [&] { return (serial = e ? prop_serial(*e) : g_props_serial) != old; };
    if (!timeout) {
        g_props_changed.wait(hold, changed);
    } else if (!g_props_changed.wait_for(hold, std::chrono::seconds(timeout->tv_sec) +
                                                   std::chrono::nanoseconds(timeout->tv_nsec), changed)) {
        return false;
    }
    *now = serial;
    return true;
}
WINAPK_GUEST_ABI uint32_t g_property_wait_any(uint32_t old) {
    uint32_t now = old;
    g_property_wait(nullptr, old, &now, nullptr);
    return now;
}
WINAPK_GUEST_ABI int g_property_set(const char* name, const char* value) {
    property_set(name, value);
    return 0;
}
WINAPK_GUEST_ABI int g_get_device_api_level() {
    char v[kPropValueMax];
    return g_property_get("ro.build.version.sdk", v) ? std::atoi(v) : -1;
}

// The app's targetSdkVersion: Bionic's own default, the API level it is of, until the app is bound (NativeLinker).
std::atomic<int> g_target_sdk{34};
WINAPK_GUEST_ABI int g_get_application_target_sdk_version() { return g_target_sdk; }

// ---- environment -------------------------------------------------------------------------
std::mutex g_env_lock;
std::map<std::string, std::string>& env() {
    // A zygote-forked app's environment (upstream's bionic_shim.cpp seeds the
    // full device list; these are the variables native code reads).
    static std::map<std::string, std::string> m{
        {"PATH", "/product/bin:/apex/com.android.runtime/bin:/apex/com.android.art/bin:/system_ext/bin:"
                 "/system/bin:/system/xbin:/odm/bin:/vendor/bin:/vendor/xbin"},
        {"ANDROID_ROOT", "/system"},
        {"ANDROID_DATA", "/data"},
        {"ANDROID_STORAGE", "/storage"},
        {"EXTERNAL_STORAGE", "/sdcard"},
        {"ANDROID_ART_ROOT", "/apex/com.android.art"},
        {"ANDROID_I18N_ROOT", "/apex/com.android.i18n"},
        {"ANDROID_TZDATA_ROOT", "/apex/com.android.tzdata"},
    };
    return m;
}
// getenv's results must stay valid; values are interned and never freed.
const char* intern(const std::string& s) {
    static std::mutex lock;
    static std::map<std::string, const char*> pool;
    std::lock_guard<std::mutex> hold(lock);
    auto it = pool.find(s);
    if (it != pool.end()) return it->second;
    char* p = static_cast<char*>(std::malloc(s.size() + 1));
    std::memcpy(p, s.c_str(), s.size() + 1);
    pool.emplace(s, p);
    return p;
}
// The guest's `environ`: a data symbol, so guest code reads the array behind
// it directly (SDL walks it). Rebuilt on every change, under g_env_lock; an
// old array is leaked, since another thread may still be walking it.
char** g_environ = nullptr;
void rebuild_environ() {
    auto& e = env();
    char** a = static_cast<char**>(std::calloc(e.size() + 1, sizeof(char*)));
    size_t i = 0;
    for (const auto& [k, v] : e) a[i++] = const_cast<char*>(intern(k + "=" + v));
    g_environ = a;
}
const bool g_environ_ready = [] {
    std::lock_guard<std::mutex> hold(g_env_lock);
    rebuild_environ();
    return true;
}();

WINAPK_GUEST_ABI char* g_getenv(const char* name) {
    const char* v = winapk::bionic_getenv(name);
    return const_cast<char*>(v);
}
WINAPK_GUEST_ABI int g_setenv(const char* name, const char* value, int overwrite) {
    const int r = winapk::bionic_setenv(name, value, overwrite);
    if (r < 0) {
        *guest_errno() = -r;
        return -1;
    }
    return 0;
}
WINAPK_GUEST_ABI int g_unsetenv(const char* name) {
    const int r = winapk::bionic_unsetenv(name);
    if (r < 0) {
        *guest_errno() = -r;
        return -1;
    }
    return 0;
}
// putenv("NAME=value"): Bionic's rejects a string with no name or no '='.
// The pair is copied into the store, as setenv's is; later writes through the
// caller's string do not reach it. Gecko's libmozglue wraps putenv, setenv,
// unsetenv and clearenv and looks each real one up with dlsym(RTLD_NEXT) on
// its first call: one that is missing is a deliberate crash there.
WINAPK_GUEST_ABI int g_putenv(char* str) {
    const char* eq = str ? std::strchr(str, '=') : nullptr;
    if (!eq || eq == str) {
        *guest_errno() = kEINVAL;
        return -1;
    }
    return g_setenv(std::string(str, static_cast<size_t>(eq - str)).c_str(), eq + 1, 1);
}
WINAPK_GUEST_ABI int g_clearenv() {
    std::lock_guard<std::mutex> hold(g_env_lock);
    env().clear();
    rebuild_environ();
    return 0;
}

// ---- process identity and limits ------------------------------------------------------------
WINAPK_GUEST_ABI int g_getpid() { return static_cast<int>(GetCurrentProcessId()); }
WINAPK_GUEST_ABI int g_getppid() { return 1; }
// An app's uid: android.os.Process.myUid(), which Boot gives the shim (set_app_uid); the same
// for every id here, and the owner of the app's files (stat).
WINAPK_GUEST_ABI uint32_t g_getuid() { return app_uid(); }
// kill(getpid()) and the process-group forms go to the process: the calling
// thread runs the handler unless it blocks the signal (signal_send_process).
// Other processes are not the app's to signal here.
WINAPK_GUEST_ABI int g_kill(int pid, int sig) {
    if (int r = 0; pid > 0 && child_kill(pid, sig, &r)) return r;
    if (pid != g_getpid() && pid != 0 && pid != -1) return *guest_errno() = kESRCH, -1;
    const int err = signal_send_process(sig, nullptr, GetCurrentThreadId());
    if (err) return *guest_errno() = err, -1;
    return 0;
}
WINAPK_GUEST_ABI int g_tgkill(int tgid, int tid, int sig) {
    if (tgid != g_getpid() && tgid != -1) return *guest_errno() = kESRCH, -1;
    const int err = signal_send(static_cast<uint32_t>(tid), sig);
    if (err) return *guest_errno() = err, -1;
    return 0;
}
WINAPK_GUEST_ABI int g_tkill(int tid, int sig) { return g_tgkill(-1, tid, sig); }

// fork, vfork and waitpid. Windows cannot copy a running process, and an app
// here has no other process it could have started, so a fork fails as a
// kernel without fork(2) fails it: -1 with ENOSYS. (The stub's 0 told the
// caller it was the child, which then ran its exec path and _exit'ed the
// app.) Nothing is ever a child of the app, so waitpid has nothing to wait
// for: ECHILD, as on Linux for a process with no children.
//
// An app that starts a program does so with posix_spawn or vfork and exec;
// those start it as a process of its own (process.cpp). A fork that would go on
// running the app's own code in a copy cannot be had; the failure is said once
// in the app's log, so a start that ends here does not look like a crash of ours.
WINAPK_GUEST_ABI int g_fork() {
    static std::atomic<bool> said{false};
    if (!said.exchange(true)) {
        std::fprintf(stderr, "[win.apk] fork(): the app tried to start a child process, which Win.apk does not "
                             "support yet; the call fails with ENOSYS\n");
        std::fflush(stderr);
    }
    return *guest_errno() = kENOSYS, -1;
}
// waitpid, wait4 and the rest of the family, posix_spawn and the exec family: the children an app
// starts, process.cpp. clone, like fork, would have told its caller it was the child.
void note_no_child(const char* call) {
    static std::atomic<bool> said{false};
    say_once(said, call, "the app tried to copy its process, which Windows cannot do; the call fails with ENOSYS "
                         "(posix_spawn and exec start a program)");
}
WINAPK_GUEST_ABI int g_clone() {
    note_no_child("clone()");
    return *guest_errno() = kENOSYS, -1;
}

// True when `pid` names this process to the scheduling calls: 0, its pid, or
// one of its threads (Linux's per-thread ids; here Windows thread ids).
bool is_own_task(int pid) {
    if (pid == 0 || pid == g_getpid()) return true;
    if (pid < 0) return false;
    const HANDLE t = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!t) return false;
    const bool own = GetProcessIdOfThread(t) == GetCurrentProcessId();
    CloseHandle(t);
    return own;
}

// sched_getaffinity(2) as the kernel answers it: the CPUs this process may
// run on (Windows' process affinity, which every thread starts with; numbered
// across processor groups), in a mask of nr_cpu_ids bits rounded up to whole
// longs. Returns the bytes written, or -1 with errno set: EINVAL for a buffer
// that is not a whole number of longs or too small for every CPU, ESRCH for a
// task that is not this process.
int64_t affinity_syscall(int pid, size_t size, void* set) {
    const DWORD cpus = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    const size_t mask_size = (cpus + 63) / 64 * 8;
    if (size * 8 < cpus || (size & 7)) return *guest_errno() = kEINVAL, -1;
    if (!is_own_task(pid)) return *guest_errno() = kESRCH, -1;
    auto* bytes = static_cast<uint8_t*>(set);
    std::memset(bytes, 0, mask_size);
    auto set_cpu = [&](DWORD cpu) {
        if (cpu < cpus) bytes[cpu / 8] |= static_cast<uint8_t>(1u << (cpu % 8));
    };
    // CPU numbers continue from group to group, as Linux numbers them.
    auto group_base = [](WORD group) {
        DWORD base = 0;
        for (WORD g = 0; g < group; ++g) base += GetActiveProcessorCount(g);
        return base;
    };
    USHORT groups[64];
    USHORT ngroups = 64;
    DWORD_PTR process_mask = 0, system_mask = 0;
    if (GetProcessGroupAffinity(GetCurrentProcess(), &ngroups, groups) && ngroups > 1) {
        // Spread over several groups: every processor of each.
        for (USHORT i = 0; i < ngroups; ++i) {
            const DWORD base = group_base(groups[i]);
            for (DWORD c = 0; c < GetActiveProcessorCount(groups[i]); ++c) set_cpu(base + c);
        }
    } else if (GetProcessAffinityMask(GetCurrentProcess(), &process_mask, &system_mask)) {
        const DWORD base = ngroups == 1 ? group_base(groups[0]) : 0;
        for (DWORD c = 0; c < 64; ++c) {
            if ((process_mask >> c) & 1) set_cpu(base + c);
        }
    } else {
        for (DWORD c = 0; c < cpus; ++c) set_cpu(c);
    }
    return static_cast<int64_t>(mask_size < size ? mask_size : size);
}
// Bionic's wrapper: the syscall, then the rest of the caller's set cleared.
WINAPK_GUEST_ABI int g_sched_getaffinity(int pid, size_t size, void* set) {
    const int64_t n = affinity_syscall(pid, size, set);
    if (n < 0) return -1;
    std::memset(static_cast<uint8_t*>(set) + n, 0, size - static_cast<size_t>(n));
    return 0;
}

// ATrace (libandroid's <android/trace.h>): systrace markers. Nothing records
// a trace here, which is a device with tracing off: isEnabled is false and
// the markers do nothing.
WINAPK_GUEST_ABI bool g_atrace_is_enabled() { return false; }
WINAPK_GUEST_ABI void g_atrace_begin_section(const char*) {}
WINAPK_GUEST_ABI void g_atrace_end_section() {}
WINAPK_GUEST_ABI void g_atrace_async_section(const char*, int32_t) {}
WINAPK_GUEST_ABI void g_atrace_set_counter(const char*, int64_t) {}

struct GuestRlimit {
    uint64_t cur, max;
};
// Whether the kernel could write [p, p + n) for a call: every page committed and writable. Linux
// answers EFAULT for memory the process cannot write, where a write from here would be an access
// violation in the host. Chrome relies on it: base::AssertMemoryIsReadOnly passes a page of its
// read-only protected_memory section to getrlimit and CHECKs that the call fails with EFAULT.
bool user_writable(const void* p, size_t n) {
    if (!p) return false;
    const auto lo = reinterpret_cast<uintptr_t>(p);
    const uintptr_t hi = lo + n;
    for (uintptr_t at = lo; at < hi;) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(reinterpret_cast<void*>(at), &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) return false;
        const DWORD w = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        if (!(mbi.Protect & w) || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
        at = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    return true;
}
// The process's limits: what it sets is what it reads back, by Linux's rules (the soft one no higher than
// the hard, the hard one never raised), and nothing here is held to them. At the start RLIMIT_STACK (3) is
// 8 MB, as a device's, RLIMIT_NOFILE (7) the C runtime's 8192, any other unlimited.
constexpr int kLimits = 16;
std::mutex g_limits_lock;
GuestRlimit* limits() {
    static GuestRlimit all[kLimits];
    static const bool ready = [] {
        for (GuestRlimit& r : all) r.cur = r.max = ~uint64_t{0};
        all[3].cur = 8 * 1024 * 1024;
        all[7].cur = all[7].max = 8192;
        return true;
    }();
    (void)ready;
    return all;
}
WINAPK_GUEST_ABI int g_getrlimit(int resource, GuestRlimit* r) {
    if (resource < 0 || resource >= kLimits) return *guest_errno() = kEINVAL, -1;
    if (!user_writable(r, sizeof *r)) return *guest_errno() = kEFAULT, -1;
    std::lock_guard<std::mutex> hold(g_limits_lock);
    *r = limits()[resource];
    return 0;
}
WINAPK_GUEST_ABI int g_setrlimit(int resource, const GuestRlimit* r) {
    if (resource < 0 || resource >= kLimits) return *guest_errno() = kEINVAL, -1;
    if (!r) return *guest_errno() = kEFAULT, -1;
    if (r->cur > r->max) return *guest_errno() = kEINVAL, -1;
    std::lock_guard<std::mutex> hold(g_limits_lock);
    GuestRlimit& now = limits()[resource];
    if (r->max > now.max) return *guest_errno() = kEPERM, -1;
    now = *r;
    return 0;
}
WINAPK_GUEST_ABI int g_prlimit(int, int resource, const GuestRlimit* next, GuestRlimit* old) {
    GuestRlimit before;
    if (g_getrlimit(resource, &before) != 0 || (next && g_setrlimit(resource, next) != 0)) return -1;
    if (old) *old = before;
    return 0;
}

// sysconf: Android 14's (bionic's sysconf.cpp; names in bits/sysconf.h). _SC_PAGESIZE and
// _SC_PAGE_SIZE are two names with one answer: KittyMemory rounds what it patches down to a page
// with the second, and with -1 for it asked mprotect for no page at all.
WINAPK_GUEST_ABI glong g_sysconf(int name) {
    constexpr glong kYes = 200809;    // _POSIX_VERSION, a feature bionic has
    constexpr glong kNo = -1;         // one it lacks, or no limit: errno unchanged
    auto limit = [](int resource) -> glong {
        GuestRlimit r;
        g_getrlimit(resource, &r);
        return static_cast<glong>(r.cur);  // RLIM_INFINITY is -1
    };
    switch (name) {
        case 0x00:                                             // _SC_ARG_MAX: a quarter of the stack
            return std::max<glong>((limit(3) < 0 ? 8 * 1024 * 1024 : limit(3)) / 4, 32 * 4096);
        case 0x05: return limit(6);                            // _SC_CHILD_MAX: RLIMIT_NPROC
        case 0x06: return 100;                                 // _SC_CLK_TCK
        case 0x0b: return limit(7);                            // _SC_OPEN_MAX: RLIMIT_NOFILE
        case 0x27: case 0x28: return 4096;                     // _SC_PAGESIZE, _SC_PAGE_SIZE
        case 0x60: case 0x61: {                                // _SC_NPROCESSORS_CONF/ONLN
            SYSTEM_INFO si;
            GetSystemInfo(&si);
            return si.dwNumberOfProcessors;
        }
        case 0x62: case 0x63: {                                // _SC_PHYS_PAGES, _SC_AVPHYS_PAGES
            MEMORYSTATUSEX ms{};
            ms.dwLength = sizeof(ms);
            GlobalMemoryStatusEx(&ms);
            return static_cast<glong>((name == 0x62 ? ms.ullTotalPhys : ms.ullAvailPhys) / 4096);
        }

        case 0x01: case 0x03: return 99;                       // _SC_BC_BASE_MAX, _SC_BC_SCALE_MAX
        case 0x02: case 0x09: return 2048;                     // _SC_BC_DIM_MAX, _SC_LINE_MAX
        case 0x04: return 1000;                                // _SC_BC_STRING_MAX
        case 0x07: return 2;                                   // _SC_COLL_WEIGHTS_MAX
        case 0x08: return 32;                                  // _SC_EXPR_NEST_MAX
        case 0x0a: return 65536;                               // _SC_NGROUPS_MAX
        case 0x0c: return 128;                                 // _SC_PASS_MAX
        case 0x18: return 1;                                   // _SC_SAVED_IDS
        case 0x1a: return 255;                                 // _SC_RE_DUP_MAX
        case 0x1b: return 20;                                  // _SC_STREAM_MAX: FOPEN_MAX
        case 0x1c: return 6;                                   // _SC_TZNAME_MAX
        case 0x1e: case 0x1f: return 1;                        // _SC_XOPEN_ENH_I18N, _SC_XOPEN_SHM
        case 0x20: return 700;                                 // _SC_XOPEN_VERSION
        case 0x22: case 0x23: case 0x29: return 1;             // _SC_XOPEN_REALTIME, _REALTIME_THREADS, _UNIX
        case 0x25: return INT64_MAX;                           // _SC_ATEXIT_MAX
        case 0x26: return 1024;                                // _SC_IOV_MAX
        case 0x2e: return 2;                                   // _SC_AIO_LISTIO_MAX
        case 0x2f: return 1;                                   // _SC_AIO_MAX
        case 0x30: return 0;                                   // _SC_AIO_PRIO_DELTA_MAX
        case 0x31: return INT32_MAX;                           // _SC_DELAYTIMER_MAX
        case 0x32: return 8;                                   // _SC_MQ_OPEN_MAX
        case 0x33: case 0x34: return 32;                       // _SC_MQ_PRIO_MAX, _SC_RTSIG_MAX
        case 0x35: return 256;                                 // _SC_SEM_NSEMS_MAX
        case 0x36: return 0x3fffffff;                          // _SC_SEM_VALUE_MAX
        case 0x37: case 0x38: return 32;                       // _SC_SIGQUEUE_MAX, _SC_TIMER_MAX
        case 0x47: case 0x48: return 1024;                     // _SC_GETGR_R_SIZE_MAX, _SC_GETPW_R_SIZE_MAX
        case 0x49: return 256;                                 // _SC_LOGIN_NAME_MAX
        case 0x4a: return 4;                                   // _SC_THREAD_DESTRUCTOR_ITERATIONS
        case 0x4b: return 128;                                 // _SC_THREAD_KEYS_MAX
        case 0x4c: return 4 * 4096;                            // _SC_THREAD_STACK_MIN
        case 0x4e: return 32;                                  // _SC_TTY_NAME_MAX
        case 0x6f: return 255;                                 // _SC_HOST_NAME_MAX
        case 0x73: case 0x74: return 1;                        // _SC_REGEXP, _SC_SHELL
        case 0x79: return 8;                                   // _SC_SYMLOOP_MAX
        case 0x8b: case 0x8c: return 1;                        // _SC_V7_LP64_OFF64, _SC_V7_LPBIG_OFFBIG

        case 0x0d: case 0x10: case 0x16: case 0x17:            // _SC_2_C_BIND, _CHAR_TERM, _VERSION, _SC_JOB_CONTROL
        case 0x19: case 0x3a: case 0x3b: case 0x3c:            // _SC_VERSION, _FSYNC, _MAPPED_FILES, _MEMLOCK
        case 0x3d: case 0x3e: case 0x41: case 0x42:            // _MEMLOCK_RANGE, _MEMORY_PROTECTION,
                                                               // _PRIORITY_SCHEDULING, _REALTIME_SIGNALS
        case 0x43: case 0x45: case 0x46: case 0x4f:            // _SEMAPHORES, _SYNCHRONIZED_IO, _TIMERS, _THREADS
        case 0x50: case 0x51: case 0x52: case 0x55:            // _THREAD_ATTR_STACKADDR, _ATTR_STACKSIZE,
                                                               // _PRIORITY_SCHEDULING, _SAFE_FUNCTIONS
        case 0x64: case 0x6b: case 0x6c: case 0x6d:            // _MONOTONIC_CLOCK, _ADVISORY_INFO, _BARRIERS,
                                                               // _CLOCK_SELECTION
        case 0x6e: case 0x70: case 0x71: case 0x72:            // _CPUTIME, _IPV6, _RAW_SOCKETS, _READER_WRITER_LOCKS
        case 0x75: case 0x76: case 0x7a: case 0x7b:            // _SPAWN, _SPIN_LOCKS, _THREAD_CPUTIME,
                                                               // _THREAD_PROCESS_SHARED
        case 0x7f: return kYes;                                // _TIMEOUTS

        case 0x0f: case 0x21: case 0x2a: case 0x2b: case 0x2c:  // no case of its own in bionic: _SC_2_C_VERSION,
        case 0x2d: break;                                      // _SC_XOPEN_XCU_VERSION, _SC_XBS5_*
        default:
            if (name >= 0x8f && name <= 0x9d) return 0;        // _SC_LEVEL1_ICACHE_SIZE...: unknown
            if ((name >= 0 && name <= 0x55) || (name >= 0x65 && name <= 0x8e)) return kNo;
            break;
    }
    *guest_errno() = kEINVAL;
    return -1;
}
WINAPK_GUEST_ABI int g_get_nprocs() { return static_cast<int>(g_sysconf(0x61)); }
WINAPK_GUEST_ABI glong g_get_phys_pages() { return g_sysconf(0x62); }
WINAPK_GUEST_ABI glong g_get_avphys_pages() { return g_sysconf(0x63); }
WINAPK_GUEST_ABI int g_getpagesize() { return 4096; }

// uname: what an x86_64 Android device reports (upstream reports the same
// release, so Java's os.version agrees).
struct GuestUtsname {
    char sysname[65], nodename[65], release[65], version[65], machine[65], domainname[65];
};
WINAPK_GUEST_ABI int g_uname(GuestUtsname* u) {
    std::memset(u, 0, sizeof(*u));
    std::strcpy(u->sysname, "Linux");
    std::strcpy(u->nodename, "localhost");
    std::strcpy(u->release, "5.10.0");
    std::strcpy(u->version, "#1 SMP PREEMPT");
    std::strcpy(u->machine, "x86_64");
    std::strcpy(u->domainname, "(none)");
    return 0;
}
// getauxval: the process's auxiliary vector as x86_64 code sees it (winapk::process_auxv, which
// /proc/self/auxv holds too; an arm64 library's import binds to arm64_abi.cpp's); 0 and ENOENT for a
// type it does not have, as bionic.
WINAPK_GUEST_ABI uint64_t g_getauxval(uint64_t type) {
    static const std::string auxv = winapk::process_auxv();
    uint64_t v = 0;
    if (winapk::auxv_value(auxv, type, &v)) return v;
    *guest_errno() = kENOENT;
    return 0;
}

// ---- __stack_chk_guard ---------------------------------------------------------------------
// Bionic's global stack protector guard, set at start from AT_RANDOM's first eight bytes
// (libc_init_common.cpp, __libc_init_globals). x86_64 and arm64 compilers read the guard from the
// thread's TLS slot instead; the global is for code built with -mstack-protector-guard=global and
// for code that reads it to check it is set, as packers do. It was bound to zeroed memory.
uint64_t g_stack_chk_guard = [] {
    uint64_t random = 0, guard = 0;
    if (winapk::auxv_value(winapk::process_auxv(), 25 /* AT_RANDOM */, &random) && random) {
        std::memcpy(&guard, reinterpret_cast<const void*>(random), sizeof guard);
    }
    return guard;
}();

// ---- <fenv.h> -------------------------------------------------------------------------------
// Bionic's x86_64 fenv (FreeBSD's amd64 one): the x87 unit and SSE's MXCSR both hold the flags,
// masks and rounding mode, and each call reads or sets both. The values are Linux's, which are
// the hardware's bits: FE_INVALID 0x01 ... FE_INEXACT 0x20, rounding 0x000/0x400/0x800/0xc00 in
// the x87 control word (MXCSR's the same, three bits higher).
struct GuestFenv {           // bionic's fenv_t on x86_64, 32 bytes
    struct {
        uint32_t control, status, tag;
        char other[16];
    } x87;
    uint32_t mxcsr;
};
static_assert(sizeof(GuestFenv) == 32);
constexpr uint32_t kFeAllExcept = 0x3f;
constexpr uint32_t kFeRoundMask = 0xc00;
constexpr int kMxcsrRoundShift = 3;   // MXCSR's RC is bits 13-14, the x87 control word's 10-11
constexpr int kMxcsrMaskShift = 7;    // MXCSR's exception masks are bits 7-12

// FE_DFL_ENV is &__fe_dfl_env: the state a thread starts with.
GuestFenv g_fe_dfl_env = {{0x037f, 0, 0xffff, {}}, 0x1f80};

uint32_t read_mxcsr() { return _mm_getcsr(); }
void write_mxcsr(uint32_t v) { _mm_setcsr(v); }
void x87_getenv(GuestFenv* e) { __asm__ volatile("fnstenv %0" : "=m"(e->x87)); }
void x87_setenv(const GuestFenv* e) { __asm__ volatile("fldenv %0" : : "m"(e->x87)); }
uint16_t x87_status() {
    uint16_t s;
    __asm__ volatile("fnstsw %0" : "=am"(s));
    return s;
}
uint16_t x87_control() {
    uint16_t c;
    __asm__ volatile("fnstcw %0" : "=m"(c));
    return c;
}
void x87_set_control(uint16_t c) { __asm__ volatile("fldcw %0" : : "m"(c)); }

WINAPK_GUEST_ABI int g_fetestexcept(int excepts) {
    return static_cast<int>((x87_status() | read_mxcsr()) & static_cast<uint32_t>(excepts) & kFeAllExcept);
}
WINAPK_GUEST_ABI int g_fegetexceptflag(uint32_t* flagp, int excepts) {
    *flagp = static_cast<uint32_t>(g_fetestexcept(excepts));
    return 0;
}
WINAPK_GUEST_ABI int g_fesetexceptflag(const uint32_t* flagp, int excepts) {
    const uint32_t e = static_cast<uint32_t>(excepts) & kFeAllExcept;
    GuestFenv env;
    x87_getenv(&env);
    env.x87.status = (env.x87.status & ~e) | (*flagp & e);
    x87_setenv(&env);
    write_mxcsr((read_mxcsr() & ~e) | (*flagp & e));
    return 0;
}
WINAPK_GUEST_ABI int g_feclearexcept(int excepts) {
    const uint32_t none = 0;
    return g_fesetexceptflag(&none, excepts);
}
WINAPK_GUEST_ABI int g_feraiseexcept(int excepts) {
    const uint32_t e = static_cast<uint32_t>(excepts) & kFeAllExcept;
    g_fesetexceptflag(&e, excepts);
    __asm__ volatile("fwait");
    return 0;
}
WINAPK_GUEST_ABI int g_fegetround() { return x87_control() & kFeRoundMask; }
WINAPK_GUEST_ABI int g_fesetround(int round) {
    if (static_cast<uint32_t>(round) & ~kFeRoundMask) return -1;
    x87_set_control(static_cast<uint16_t>((x87_control() & ~kFeRoundMask) | round));
    write_mxcsr((read_mxcsr() & ~(kFeRoundMask << kMxcsrRoundShift)) |
                (static_cast<uint32_t>(round) << kMxcsrRoundShift));
    return 0;
}
WINAPK_GUEST_ABI int g_fegetenv(GuestFenv* envp) {
    x87_getenv(envp);
    envp->mxcsr = read_mxcsr();
    x87_set_control(static_cast<uint16_t>(envp->x87.control));  // fnstenv masked every exception
    return 0;
}
WINAPK_GUEST_ABI int g_fesetenv(const GuestFenv* envp) {
    x87_setenv(envp);
    write_mxcsr(envp->mxcsr);
    return 0;
}
WINAPK_GUEST_ABI int g_feholdexcept(GuestFenv* envp) {
    g_fegetenv(envp);
    GuestFenv held = *envp;
    held.x87.status &= ~kFeAllExcept;
    held.x87.control |= kFeAllExcept;
    held.mxcsr = (held.mxcsr & ~kFeAllExcept) | (kFeAllExcept << kMxcsrMaskShift);
    g_fesetenv(&held);
    return 0;
}
WINAPK_GUEST_ABI int g_feupdateenv(const GuestFenv* envp) {
    const int raised = g_fetestexcept(kFeAllExcept);
    g_fesetenv(envp);
    return g_feraiseexcept(raised);
}
// The GNU extensions bionic has: which exceptions trap (unmasked), returning the old set.
WINAPK_GUEST_ABI int g_fegetexcept() { return ~x87_control() & kFeAllExcept; }
WINAPK_GUEST_ABI int g_feenableexcept(int excepts) {
    const uint32_t e = static_cast<uint32_t>(excepts) & kFeAllExcept;
    const int old = g_fegetexcept();
    x87_set_control(static_cast<uint16_t>(x87_control() & ~e));
    write_mxcsr(read_mxcsr() & ~(e << kMxcsrMaskShift));
    return old;
}
WINAPK_GUEST_ABI int g_fedisableexcept(int excepts) {
    const uint32_t e = static_cast<uint32_t>(excepts) & kFeAllExcept;
    const int old = g_fegetexcept();
    x87_set_control(static_cast<uint16_t>(x87_control() | e));
    write_mxcsr(read_mxcsr() | (e << kMxcsrMaskShift));
    return old;
}

// ---- randomness ---------------------------------------------------------------------------
WINAPK_GUEST_ABI void g_arc4random_buf(void* buf, size_t n) {
    BCryptGenRandom(nullptr, static_cast<PUCHAR>(buf), static_cast<ULONG>(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
}
WINAPK_GUEST_ABI uint32_t g_arc4random() {
    uint32_t v;
    g_arc4random_buf(&v, sizeof(v));
    return v;
}
WINAPK_GUEST_ABI uint32_t g_arc4random_uniform(uint32_t bound) {
    if (bound < 2) return 0;
    const uint32_t floor = (0u - bound) % bound;  // reject the biased low range
    for (;;) {
        const uint32_t v = g_arc4random();
        if (v >= floor) return v % bound;
    }
}
WINAPK_GUEST_ABI int64_t g_getrandom(void* buf, size_t n, unsigned) {
    g_arc4random_buf(buf, n);
    return static_cast<int64_t>(n);
}
// getentropy: at most 256 bytes (EIO above, as bionic), all or nothing. The
// missing-function stub's 0 would report success with the buffer untouched.
WINAPK_GUEST_ABI int g_getentropy(void* buf, size_t n) {
    if (n > 256) {
        *guest_errno() = kEIO;
        return -1;
    }
    g_arc4random_buf(buf, n);
    return 0;
}
// ---- syscall(2) ------------------------------------------------------------------------
// Code that bypasses libc (Chromium's and PartitionAlloc's locks, Rust and Go
// runtimes, abseil) calls syscall() with x86_64 Linux numbers. The common ones
// map onto the shim; the rest fail with ENOSYS, which callers expect from an
// older kernel.
// futex(2): FUTEX_WAIT and WAIT_BITSET sleep while *uaddr == val (WaitOnAddress
// wakes on any write to the address, the caller re-checks, as with a spurious
// futex wakeup); WAKE and WAKE_BITSET wake waiters.
int64_t guest_futex(uint32_t* uaddr, int op, uint32_t val, const GuestTimespec* ts) {
    const int cmd = op & 0x7f;  // drop FUTEX_PRIVATE_FLAG and FUTEX_CLOCK_REALTIME
    if (cmd == 0 || cmd == 9) {  // FUTEX_WAIT, FUTEX_WAIT_BITSET
        if (*reinterpret_cast<volatile uint32_t*>(uaddr) != val) {
            *guest_errno() = kEAGAIN;
            return -1;
        }
        DWORD ms = INFINITE;
        if (ts) {
            int64_t ns = ts->tv_sec * 1000000000LL + ts->tv_nsec;
            if (cmd == 9) {  // an absolute deadline on CLOCK_MONOTONIC (or REALTIME with the flag)
                GuestTimespec now;
                g_clock_gettime((op & 256) ? 0 : 1, &now);
                ns -= now.tv_sec * 1000000000LL + now.tv_nsec;
            }
            ms = ns <= 0 ? 0 : static_cast<DWORD>((ns + 999999) / 1000000);
        }
        // A signal sent meanwhile ends the wait and its handler runs here; then the wait goes on
        // (SA_RESTART) while the word is unchanged, or fails with EINTR.
        const ULONGLONG deadline = ms == INFINITE ? 0 : GetTickCount64() + ms;
        for (;;) {
            bool timed_out = false;
            {
                SignalWaitScope scope(uaddr);
                timed_out = !scope.posted() && !WaitOnAddress(uaddr, &val, sizeof(val), ms) &&
                            GetLastError() == ERROR_TIMEOUT;
            }
            const WaitEnd end = signal_take_posted();
            if (end == WaitEnd::kInterrupted) {
                *guest_errno() = kEINTR;
                return -1;
            }
            if (timed_out) {
                *guest_errno() = kETIMEDOUT;
                return -1;
            }
            if (end == WaitEnd::kNone || *reinterpret_cast<volatile uint32_t*>(uaddr) != val) return 0;
            if (ms != INFINITE) {
                const ULONGLONG now = GetTickCount64();
                if (now >= deadline) {
                    *guest_errno() = kETIMEDOUT;
                    return -1;
                }
                ms = static_cast<DWORD>(deadline - now);
            }
        }
    }
    if (cmd == 1 || cmd == 10) {  // FUTEX_WAKE, FUTEX_WAKE_BITSET
        if (val == 1) WakeByAddressSingle(uaddr);
        else WakeByAddressAll(uaddr);
        return 0;  // the number woken is unknown; callers treat it as a hint
    }
    *guest_errno() = kENOSYS;
    return -1;
}
// A sixth argument (mmap's offset) is the first one on the stack; a caller that
// passes fewer leaves its own frame there, which is only read for the calls that have six.
WINAPK_GUEST_ABI int64_t g_syscall(int64_t nr, int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f) {
    switch (nr) {
        // Memory by raw call: Gecko's allocator (mozjemalloc, in libmozglue.so) maps and unmaps
        // its chunks this way, so that nothing wrapping libc's mmap sees them; without these it
        // cannot make its first arena ("<jemalloc>: (malloc) Error initializing arena").
        case 9: return reinterpret_cast<int64_t>(g_mmap(reinterpret_cast<void*>(a), static_cast<size_t>(b),
                                                        static_cast<int>(c), static_cast<int>(d),
                                                        static_cast<int>(e), f));
        case 10: return g_mprotect(reinterpret_cast<void*>(a), static_cast<size_t>(b), static_cast<int>(c));
        case 11: return g_munmap(reinterpret_cast<void*>(a), static_cast<size_t>(b));
        case 202: return guest_futex(reinterpret_cast<uint32_t*>(a), static_cast<int>(b), static_cast<uint32_t>(c),
                                     reinterpret_cast<const GuestTimespec*>(d));
        case 186: return static_cast<int64_t>(GetCurrentThreadId());  // gettid
        case 218: return set_tid_address(reinterpret_cast<uint32_t*>(a));  // pthread.cpp
        case 13:
            return raw_rt_sigaction(static_cast<int>(a), reinterpret_cast<const void*>(b), reinterpret_cast<void*>(c),
                                    static_cast<size_t>(d));
        case 14:
            return raw_rt_sigprocmask(static_cast<int>(a), reinterpret_cast<const uint64_t*>(b),
                                      reinterpret_cast<uint64_t*>(c), static_cast<size_t>(d));
        case 39: return g_getpid();
        case 200: return g_tkill(static_cast<int>(a), static_cast<int>(b));
        case 234: return g_tgkill(static_cast<int>(a), static_cast<int>(b), static_cast<int>(c));
        case 24: SwitchToThread(); signal_take_posted(); return 0;  // sched_yield
        case 204: return affinity_syscall(static_cast<int>(a), static_cast<size_t>(b), reinterpret_cast<void*>(c));
        case 318: return g_getrandom(reinterpret_cast<void*>(a), static_cast<size_t>(b), 0);
        case 228: return g_clock_gettime(static_cast<int>(a), reinterpret_cast<GuestTimespec*>(b));
        case 28: return g_madvise(reinterpret_cast<void*>(a), static_cast<size_t>(b), static_cast<int>(c));
        case 324:  // membarrier: MEMBARRIER_CMD_QUERY answers "no commands", so callers use fences
            if (a == 0) return 0;
            *guest_errno() = kENOSYS;
            return -1;
        default: {
            // The rest by the shim's functions under x86_64's numbering (x86_syscall.cpp), which a raw
            // SYSCALL instruction in guest code reaches as well.
            const int64_t args[6] = {a, b, c, d, e, f};
            return winapk::x86::other_syscall(nr, args);
        }
    }
}

// random(3) and rand(3): Bionic's are NetBSD's additive feedback generator
// (upstream-netbsd/common/lib/libc/stdlib/random.c, USE_BETTER_RANDOM), and
// rand/srand are random/srandom, so a seeded sequence is the one an Android
// device gives. The state is the default 128-byte table or the caller's
// (initstate/setstate): word 0 records the type and the rear pointer, as there.
constexpr int kRandTypes = 5;
constexpr int kRandDegrees[kRandTypes] = {0, 7, 15, 31, 63};
constexpr int kRandSeps[kRandTypes] = {0, 3, 1, 3, 1};
std::mutex g_random_lock;
int32_t g_randtbl[32] = {
    3,
    static_cast<int32_t>(0x991539b1), 0x16a5bce3, 0x6774a4cd, 0x3e01511e, 0x4e508aaa, 0x61048c05,
    static_cast<int32_t>(0xf5500617), static_cast<int32_t>(0x846b7115), 0x6a19892c,
    static_cast<int32_t>(0x896a97af), static_cast<int32_t>(0xdb48f936), 0x14898454,
    0x37ffd106, static_cast<int32_t>(0xb58bff9c), 0x59e17104, static_cast<int32_t>(0xcf918a49), 0x09378c83,
    0x52c7a471, static_cast<int32_t>(0x8d293ea9), 0x1f4fc301, static_cast<int32_t>(0xc3db71be), 0x39b44e1c,
    static_cast<int32_t>(0xf8a44ef9), 0x4c8b80b1, 0x19edc328, static_cast<int32_t>(0x87bf4bdd),
    static_cast<int32_t>(0xc9b240e5), static_cast<int32_t>(0xe9ee4b1b), 0x4382aee7, 0x535b6b41,
    static_cast<int32_t>(0xf3bec5da),
};
int32_t* g_rstate = &g_randtbl[1];
int32_t* g_fptr = &g_randtbl[4];
int32_t* g_rptr = &g_randtbl[1];
int32_t* g_rend = &g_randtbl[32];
int g_rtype = 3, g_rdeg = 31, g_rsep = 3;

int32_t random_unlocked() {
    if (g_rtype == 0) {
        g_rstate[0] = static_cast<int32_t>((static_cast<uint32_t>(g_rstate[0]) * 1103515245u + 12345u) & 0x7fffffff);
        return g_rstate[0];
    }
    int32_t* f = g_fptr;
    int32_t* r = g_rptr;
    *f = static_cast<int32_t>(static_cast<uint32_t>(*f) + static_cast<uint32_t>(*r));
    const int32_t i = static_cast<int32_t>((static_cast<uint32_t>(*f) >> 1) & 0x7fffffff);
    if (++f >= g_rend) {
        f = g_rstate;
        ++r;
    } else if (++r >= g_rend) {
        r = g_rstate;
    }
    g_fptr = f;
    g_rptr = r;
    return i;
}
void srandom_unlocked(unsigned seed) {
    g_rstate[0] = static_cast<int32_t>(seed);
    if (g_rtype == 0) return;
    for (int i = 1; i < g_rdeg; ++i) {  // Park and Miller: x' = 16807 x mod (2^31 - 1)
        const int32_t x = g_rstate[i - 1], hi = x / 127773, lo = x % 127773;
        int32_t t = 16807 * lo - 2836 * hi;
        if (t <= 0) t += 0x7fffffff;
        g_rstate[i] = t;
    }
    g_fptr = &g_rstate[g_rsep];
    g_rptr = &g_rstate[0];
    for (int i = 0; i < 10 * g_rdeg; ++i) random_unlocked();
}
// Word -1 of the current state: the type, and where the rear pointer is.
void save_random_type() {
    g_rstate[-1] = g_rtype == 0 ? 0 : kRandTypes * static_cast<int32_t>(g_rptr - g_rstate) + g_rtype;
}
WINAPK_GUEST_ABI void g_srandom(unsigned seed) {
    std::lock_guard<std::mutex> hold(g_random_lock);
    srandom_unlocked(seed);
}
WINAPK_GUEST_ABI glong g_random() {
    std::lock_guard<std::mutex> hold(g_random_lock);
    return random_unlocked();
}
WINAPK_GUEST_ABI int g_rand() { return static_cast<int>(g_random()); }
WINAPK_GUEST_ABI void g_srand(unsigned seed) { g_srandom(seed); }
WINAPK_GUEST_ABI char* g_initstate(unsigned seed, char* arg_state, size_t n) {
    std::lock_guard<std::mutex> hold(g_random_lock);
    char* old = reinterpret_cast<char*>(&g_rstate[-1]);
    save_random_type();
    if (n < 8) return nullptr;
    const int type = n < 32 ? 0 : n < 64 ? 1 : n < 128 ? 2 : n < 256 ? 3 : 4;
    g_rtype = type;
    g_rdeg = kRandDegrees[type];
    g_rsep = kRandSeps[type];
    auto* words = reinterpret_cast<int32_t*>(arg_state);
    g_rstate = words + 1;
    g_rend = &g_rstate[g_rdeg];
    srandom_unlocked(seed);
    save_random_type();
    return old;
}
WINAPK_GUEST_ABI char* g_setstate(char* arg_state) {
    std::lock_guard<std::mutex> hold(g_random_lock);
    auto* words = reinterpret_cast<int32_t*>(arg_state);
    const int type = words[0] % kRandTypes, rear = words[0] / kRandTypes;
    char* old = reinterpret_cast<char*>(&g_rstate[-1]);
    save_random_type();
    if (type < 0) return nullptr;
    g_rtype = type;
    g_rdeg = kRandDegrees[type];
    g_rsep = kRandSeps[type];
    g_rstate = words + 1;
    if (type != 0) {
        g_rptr = &g_rstate[rear];
        g_fptr = &g_rstate[(rear + g_rsep) % g_rdeg];
    }
    g_rend = &g_rstate[g_rdeg];
    return old;
}

// The rand48 family: POSIX's 48-bit linear congruential generator,
// X' = (a * X + c) mod 2^48 with a = 0x5DEECE66D and c = 0xB unless lcong48
// changed them. X, a and c are kept as 16-bit words, low word first, the way
// Bionic's (NetBSD's) rand48 keeps them, and start from the same seed.
// The e/n/j forms step the caller's X with the shared a and c.
std::mutex g_rand48_lock;
uint16_t g_rand48_seed[3] = {0x330e, 0xabcd, 0x1234};
uint16_t g_rand48_mult[3] = {0xe66d, 0xdeec, 0x0005};
uint16_t g_rand48_add = 0x000b;

uint64_t rand48_value(const uint16_t x[3]) { return x[0] | uint64_t{x[1]} << 16 | uint64_t{x[2]} << 32; }

// One step of `x`, returning the new 48-bit X.
uint64_t rand48_step(uint16_t x[3]) {
    std::lock_guard<std::mutex> hold(g_rand48_lock);
    const uint64_t next = (rand48_value(g_rand48_mult) * rand48_value(x) + g_rand48_add) & ((uint64_t{1} << 48) - 1);
    x[0] = static_cast<uint16_t>(next);
    x[1] = static_cast<uint16_t>(next >> 16);
    x[2] = static_cast<uint16_t>(next >> 32);
    return next;
}

void rand48_reset_params() {
    g_rand48_mult[0] = 0xe66d;
    g_rand48_mult[1] = 0xdeec;
    g_rand48_mult[2] = 0x0005;
    g_rand48_add = 0x000b;
}

// [0, 1): X / 2^48.
double rand48_double(uint64_t x) { return std::ldexp(static_cast<double>(x), -48); }
// [0, 2^31): the top 31 bits.
glong rand48_nonnegative(uint64_t x) { return static_cast<glong>(x >> 17); }
// [-2^31, 2^31): the top 32 bits, signed.
glong rand48_signed(uint64_t x) { return static_cast<int32_t>(static_cast<uint32_t>(x >> 16)); }

WINAPK_GUEST_ABI double g_drand48() { return rand48_double(rand48_step(g_rand48_seed)); }
WINAPK_GUEST_ABI double g_erand48(uint16_t x[3]) { return rand48_double(rand48_step(x)); }
WINAPK_GUEST_ABI glong g_lrand48() { return rand48_nonnegative(rand48_step(g_rand48_seed)); }
WINAPK_GUEST_ABI glong g_nrand48(uint16_t x[3]) { return rand48_nonnegative(rand48_step(x)); }
WINAPK_GUEST_ABI glong g_mrand48() { return rand48_signed(rand48_step(g_rand48_seed)); }
WINAPK_GUEST_ABI glong g_jrand48(uint16_t x[3]) { return rand48_signed(rand48_step(x)); }

WINAPK_GUEST_ABI void g_srand48(glong seed) {
    std::lock_guard<std::mutex> hold(g_rand48_lock);
    g_rand48_seed[0] = 0x330e;
    g_rand48_seed[1] = static_cast<uint16_t>(seed);
    g_rand48_seed[2] = static_cast<uint16_t>(seed >> 16);
    rand48_reset_params();
}

WINAPK_GUEST_ABI uint16_t* g_seed48(const uint16_t x[3]) {
    static uint16_t previous[3];
    std::lock_guard<std::mutex> hold(g_rand48_lock);
    std::memcpy(previous, g_rand48_seed, sizeof(previous));
    std::memcpy(g_rand48_seed, x, sizeof(g_rand48_seed));
    rand48_reset_params();
    return previous;
}

WINAPK_GUEST_ABI void g_lcong48(const uint16_t p[7]) {
    std::lock_guard<std::mutex> hold(g_rand48_lock);
    std::memcpy(g_rand48_seed, p, sizeof(g_rand48_seed));
    std::memcpy(g_rand48_mult, p + 3, sizeof(g_rand48_mult));
    g_rand48_add = p[6];
}

// ---- getopt ------------------------------------------------------------------------------
// MinGW's getopt, getopt_long and getopt_long_only are OpenBSD's
// getopt_long.c, which is Bionic's too, and struct option has one layout on
// both sides (name 0, has_arg 8, flag 16, val 24). So the guest's getopt is
// the CRT's, and the guest's optarg, optind, opterr, optopt and optreset are
// the CRT's own variables: a guest that sets optind back to 1 restarts the
// parser it calls.
WINAPK_GUEST_ABI int g_getopt(int argc, char* const* argv, const char* opts) { return ::getopt(argc, argv, opts); }
WINAPK_GUEST_ABI int g_getopt_long(int argc, char* const* argv, const char* opts, const struct option* longopts,
                                   int* index) {
    return ::getopt_long(argc, argv, opts, longopts, index);
}
WINAPK_GUEST_ABI int g_getopt_long_only(int argc, char* const* argv, const char* opts,
                                        const struct option* longopts, int* index) {
    return ::getopt_long_only(argc, argv, opts, longopts, index);
}

// ---- process exit -------------------------------------------------------------------------
// --exec (mini_bionic_program_mode): the process is one Android program an app started, its
// stderr the app's pipe, which must get the program's own bytes and nothing of ours.
std::atomic<bool> g_program_mode{false};

[[noreturn]] WINAPK_GUEST_ABI void g_exit(int code) {
    if (!g_program_mode) {
        std::fprintf(stderr, "[win.apk] guest called exit(%d)\n", code);
    }
    std::fflush(stderr);
    mini_bionic_run_atexit();
    flush_streams_at_exit();
    std::fflush(nullptr);
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code));
    std::abort();
}
[[noreturn]] WINAPK_GUEST_ABI void g__exit(int code) {
    if (!g_program_mode) std::fprintf(stderr, "[win.apk] guest called _exit(%d)\n", code);
    std::fflush(nullptr);
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code));
    std::abort();
}

// A dynamic executable's start (crtbegin's _start calls it with the stack the kernel made: argc,
// argv, envp, auxv): the loader has run the program's constructors already, as bionic's linker
// does before jumping to the entry point, so what is left is main and exit with what it returns.
// The environment main gets is the shim's (the spawner's variables over Android's defaults), the
// same `environ` getenv reads.
using GuestMain = int(WINAPK_GUEST_ABI*)(int, char**, char**);
[[noreturn]] WINAPK_GUEST_ABI void g___libc_init(void* raw_args, void*, GuestMain slingshot, const void*) {
    auto* words = static_cast<uintptr_t*>(raw_args);
    const int argc = static_cast<int>(words[0]);
    char** argv = reinterpret_cast<char**>(words + 1);
    auto fn = reinterpret_cast<GuestMain>(arm64::host_callable(reinterpret_cast<void*>(slingshot)));
    char** envp;
    {
        std::lock_guard<std::mutex> hold(g_env_lock);
        envp = g_environ;
    }
    g_exit(fn(argc, argv, envp));
}
WINAPK_GUEST_ABI int g_atexit(void (*)()) { return 0; }  // never run: an app's process never exits normally

// ---- libm -----------------------------------------------------------------------------------
#define WINAPK_M1(name) WINAPK_GUEST_ABI double m_##name(double x) { return std::name(x); } \
                        WINAPK_GUEST_ABI float m_##name##f(float x) { return std::name(x); }
#define WINAPK_M2(name) WINAPK_GUEST_ABI double m_##name(double x, double y) { return std::name(x, y); } \
                        WINAPK_GUEST_ABI float m_##name##f(float x, float y) { return std::name(x, y); }
WINAPK_M1(sqrt) WINAPK_M1(cbrt) WINAPK_M1(sin) WINAPK_M1(cos) WINAPK_M1(tan) WINAPK_M1(asin) WINAPK_M1(acos)
WINAPK_M1(atan) WINAPK_M1(sinh) WINAPK_M1(cosh) WINAPK_M1(tanh) WINAPK_M1(asinh) WINAPK_M1(acosh) WINAPK_M1(atanh)
WINAPK_M1(exp) WINAPK_M1(exp2) WINAPK_M1(expm1) WINAPK_M1(log) WINAPK_M1(log2) WINAPK_M1(log10) WINAPK_M1(log1p)
WINAPK_M1(fabs) WINAPK_M1(floor) WINAPK_M1(ceil) WINAPK_M1(round) WINAPK_M1(trunc) WINAPK_M1(rint)
WINAPK_M1(nearbyint) WINAPK_M1(erf) WINAPK_M1(erfc) WINAPK_M1(tgamma) WINAPK_M1(logb)
WINAPK_M2(pow) WINAPK_M2(atan2) WINAPK_M2(fmod) WINAPK_M2(hypot) WINAPK_M2(fmin) WINAPK_M2(fmax) WINAPK_M2(copysign)
WINAPK_M2(remainder) WINAPK_M2(fdim) WINAPK_M2(nextafter)
#undef WINAPK_M1
#undef WINAPK_M2
WINAPK_GUEST_ABI double m_ldexp(double x, int e) { return std::ldexp(x, e); }
WINAPK_GUEST_ABI float m_ldexpf(float x, int e) { return std::ldexp(x, e); }
WINAPK_GUEST_ABI double m_scalbn(double x, int e) { return std::scalbn(x, e); }
WINAPK_GUEST_ABI float m_scalbnf(float x, int e) { return std::scalbn(x, e); }
WINAPK_GUEST_ABI double m_frexp(double x, int* e) { return std::frexp(x, e); }
WINAPK_GUEST_ABI float m_frexpf(float x, int* e) { return std::frexp(x, e); }
WINAPK_GUEST_ABI double m_modf(double x, double* i) { return std::modf(x, i); }
WINAPK_GUEST_ABI float m_modff(float x, float* i) { return std::modf(x, i); }
WINAPK_GUEST_ABI double m_fma(double x, double y, double z) { return std::fma(x, y, z); }
WINAPK_GUEST_ABI float m_fmaf(float x, float y, float z) { return std::fma(x, y, z); }
WINAPK_GUEST_ABI glong m_lround(double x) { return std::llround(x); }
WINAPK_GUEST_ABI glong m_lroundf(float x) { return std::llround(x); }
WINAPK_GUEST_ABI glong m_lrint(double x) { return std::llrint(x); }
WINAPK_GUEST_ABI glong m_lrintf(float x) { return std::llrint(x); }
WINAPK_GUEST_ABI long long m_llround(double x) { return std::llround(x); }
WINAPK_GUEST_ABI long long m_llrint(double x) { return std::llrint(x); }
WINAPK_GUEST_ABI long long m_llroundf(float x) { return std::llround(x); }
WINAPK_GUEST_ABI long long m_llrintf(float x) { return std::llrint(x); }

// lroundl, llroundl, lrintl, llrintl: Android's long double is binary128 (see
// strtold in string.cpp), which the host has no arithmetic for, so the value
// is rounded exactly in integers: sign, the 113-bit significand and the
// exponent. Out of range (and NaN) is FE_INVALID territory, where Bionic's
// (FreeBSD's) lround returns LONG_MAX and its lrint the conversion's
// "integer indefinite", LONG_MIN.
enum class QuadRound { kAway, kCurrent };
int64_t quad_to_int(GuestQuad q, QuadRound how) {
    const uint64_t lo = static_cast<uint64_t>(q[0]), hi = static_cast<uint64_t>(q[1]);
    const bool neg = hi >> 63;
    const int bexp = static_cast<int>((hi >> 48) & 0x7fff);
    const int64_t invalid = how == QuadRound::kAway ? INT64_MAX : INT64_MIN;
    if (bexp == 0x7fff) return invalid;
    const uint64_t top = (hi & 0xffffffffffffull) | (bexp ? 1ull << 48 : 0);  // the integer bit, if normal
    const unsigned __int128 sig = (static_cast<unsigned __int128>(top) << 64) | lo;
    if (sig == 0) return 0;
    const int e = (bexp ? bexp : 1) - 16383;  // value = sig * 2^(e - 112)
    if (e >= 64) return invalid;
    unsigned __int128 ip;
    int frac;  // the fraction against one half: -1 below, 0 equal, 1 above; -2 none
    if (e >= 112) {
        ip = sig << (e - 112);
        frac = -2;
    } else if (e < -1) {
        ip = 0;
        frac = -1;
    } else {
        const int shift = 112 - e;  // 1..113
        ip = shift >= 128 ? 0 : sig >> shift;
        const unsigned __int128 rem = sig & ((static_cast<unsigned __int128>(1) << shift) - 1);
        const unsigned __int128 half = static_cast<unsigned __int128>(1) << (shift - 1);
        frac = rem == 0 ? -2 : rem < half ? -1 : rem == half ? 0 : 1;
    }
    bool up = false;
    if (frac != -2) {
        if (how == QuadRound::kAway) {
            up = frac >= 0;
        } else {
            switch ((_mm_getcsr() >> 13) & 3) {  // MXCSR's rounding control, which rint follows
                case 0: up = frac > 0 || (frac == 0 && (ip & 1)); break;  // to nearest, ties to even
                case 1: up = neg; break;                                   // down
                case 2: up = !neg; break;                                  // up
                default: break;                                            // toward zero
            }
        }
    }
    if (up) ++ip;
    const unsigned __int128 limit = neg ? static_cast<unsigned __int128>(1) << 63 : INT64_MAX;
    if (ip > limit) return invalid;
    return neg ? static_cast<int64_t>(0 - static_cast<uint64_t>(ip)) : static_cast<int64_t>(ip);
}
// The rest of <math.h>'s long double functions: the binary128 argument is
// taken to the host's 80-bit long double (64-bit significand, the same
// exponent range), computed there and brought back. The last 49 bits of a
// binary128 significand are lost, which a device's soft-float would keep;
// a double's worth of precision is what these callers ask for in practice.
// Missing, powl answered 0 (the loader's "not implemented" fallback) and
// Google Maps' native map engine computed with it.
long double quad_to_ld(GuestQuad q) {
    const uint64_t lo = static_cast<uint64_t>(q[0]), hi = static_cast<uint64_t>(q[1]);
    const bool neg = hi >> 63;
    const int bexp = static_cast<int>((hi >> 48) & 0x7fff);
    const uint64_t frac_hi = hi & 0xffffffffffffull;  // the fraction's top 48 bits
    // The fraction's top 63 bits; the rest decides the rounding (to nearest, ties to even).
    uint64_t top63 = (frac_hi << 15) | (lo >> 49);
    const uint64_t rest = lo & ((1ull << 49) - 1), half = 1ull << 48;
    long double v;
    if (bexp == 0x7fff) {
        v = (frac_hi | lo) ? std::numeric_limits<long double>::quiet_NaN()
                           : std::numeric_limits<long double>::infinity();
    } else if (bexp == 0 && (frac_hi | lo) == 0) {
        v = 0.0L;
    } else {
        uint64_t sig = top63 | (bexp ? 1ull << 63 : 0);
        int e = (bexp ? bexp : 1) - 16383 - 63;
        if (rest > half || (rest == half && (sig & 1))) {
            if (++sig == 0) {  // carried out of 64 bits
                sig = 1ull << 63;
                ++e;
            }
        }
        if (!bexp) {  // subnormal binary128: far below any long double here but zero
            v = 0.0L;
        } else {
            v = std::ldexp(static_cast<long double>(sig), e);
        }
    }
    return neg ? -v : v;
}

GuestQuad ld_to_quad(long double v) {
    uint64_t mantissa;
    uint16_t sign_exp;
    std::memcpy(&mantissa, &v, 8);
    std::memcpy(&sign_exp, reinterpret_cast<const char*>(&v) + 8, 2);
    uint64_t fraction = mantissa & 0x7fffffffffffffffull;
    uint16_t se = sign_exp;
    if ((se & 0x7fff) == 0 && mantissa != 0) {  // an 80-bit subnormal: normalize into binary128's range
        const int sh = __builtin_clzll(mantissa);
        const uint64_t norm = mantissa << sh;
        fraction = norm & 0x7fffffffffffffffull;
        se = static_cast<uint16_t>((se & 0x8000) | ((1 - sh) & 0x7fff));
    }
    GuestQuad q = {static_cast<long long>(fraction << 49),
                   static_cast<long long>((static_cast<uint64_t>(se) << 48) | (fraction >> 15))};
    return q;
}

#define WINAPK_QUAD1(name, expr) \
    WINAPK_GUEST_ABI GuestQuad m_##name(GuestQuad qx) { const long double x = quad_to_ld(qx); return ld_to_quad(expr); }
#define WINAPK_QUAD2(name, expr)                                    \
    WINAPK_GUEST_ABI GuestQuad m_##name(GuestQuad qx, GuestQuad qy) { \
        const long double x = quad_to_ld(qx), y = quad_to_ld(qy);   \
        return ld_to_quad(expr);                                    \
    }
WINAPK_QUAD2(powl, std::pow(x, y))
WINAPK_QUAD2(fmodl, std::fmod(x, y))
WINAPK_QUAD2(atan2l, std::atan2(x, y))
WINAPK_QUAD1(sqrtl, std::sqrt(x))
WINAPK_QUAD1(expl, std::exp(x))
WINAPK_QUAD1(exp2l, std::exp2(x))
WINAPK_QUAD1(logl, std::log(x))
WINAPK_QUAD1(log2l, std::log2(x))
WINAPK_QUAD1(log10l, std::log10(x))
WINAPK_QUAD1(sinl, std::sin(x))
WINAPK_QUAD1(cosl, std::cos(x))
WINAPK_QUAD1(tanl, std::tan(x))
WINAPK_QUAD1(atanl, std::atan(x))
WINAPK_QUAD1(floorl, std::floor(x))
WINAPK_QUAD1(ceill, std::ceil(x))
WINAPK_QUAD1(truncl, std::trunc(x))
WINAPK_QUAD1(roundl, std::round(x))
WINAPK_QUAD1(fabsl, std::fabs(x))
WINAPK_GUEST_ABI GuestQuad m_ldexpl(GuestQuad qx, int e) { return ld_to_quad(std::ldexp(quad_to_ld(qx), e)); }
#undef WINAPK_QUAD1
#undef WINAPK_QUAD2
WINAPK_GUEST_ABI glong m_lroundl(GuestQuad x) { return quad_to_int(x, QuadRound::kAway); }
WINAPK_GUEST_ABI long long m_llroundl(GuestQuad x) { return quad_to_int(x, QuadRound::kAway); }
WINAPK_GUEST_ABI glong m_lrintl(GuestQuad x) { return quad_to_int(x, QuadRound::kCurrent); }
WINAPK_GUEST_ABI long long m_llrintl(GuestQuad x) { return quad_to_int(x, QuadRound::kCurrent); }
// ilogb's special values are Bionic's: FP_ILOGB0 is -INT_MAX; a NaN's and an infinity's INT_MAX.
template <typename T>
int ilogb_of(T x) {
    if (x == 0) return -INT_MAX;
    if (std::isnan(x) || std::isinf(x)) return INT_MAX;
    return std::ilogb(x);
}
WINAPK_GUEST_ABI int m_ilogb(double x) { return ilogb_of(x); }
WINAPK_GUEST_ABI void m_sincos(double x, double* s, double* c) {
    *s = std::sin(x);
    *c = std::cos(x);
}
WINAPK_GUEST_ABI void m_sincosf(float x, float* s, float* c) {
    *s = std::sin(x);
    *c = std::cos(x);
}
WINAPK_GUEST_ABI double m_nan(const char*) { return std::nan(""); }
WINAPK_GUEST_ABI float m_nanf(const char*) { return std::nanf(""); }
// Bionic's isinf/isnan/finite exist as functions, too.
WINAPK_GUEST_ABI int m_isinf(double x) { return std::isinf(x); }
WINAPK_GUEST_ABI int m_isnan(double x) { return std::isnan(x); }
WINAPK_GUEST_ABI int m_finite(double x) { return std::isfinite(x); }
WINAPK_GUEST_ABI int m_isinff(float x) { return std::isinf(x); }
WINAPK_GUEST_ABI int m_isnanf(float x) { return std::isnan(x); }

// ---- the rest of libm, which Bionic's own tests (windows/test/bionictests) found missing -------
// <math.h>'s classification macros as the functions Bionic also exports, with its FP_ values.
constexpr int kFpInfinite = 0x01, kFpNan = 0x02, kFpNormal = 0x04, kFpSubnormal = 0x08, kFpZero = 0x10;
template <typename T>
int fp_class(T x) {
    switch (std::fpclassify(x)) {
        case FP_INFINITE: return kFpInfinite;
        case FP_NAN: return kFpNan;
        case FP_SUBNORMAL: return kFpSubnormal;
        case FP_ZERO: return kFpZero;
        default: return kFpNormal;
    }
}
// A binary128's class from its bits: its subnormals are below what the host's long double holds.
int quad_class(GuestQuad q) {
    const uint64_t lo = static_cast<uint64_t>(q[0]), hi = static_cast<uint64_t>(q[1]);
    const int bexp = static_cast<int>((hi >> 48) & 0x7fff);
    const bool fraction = ((hi & 0xffffffffffffull) | lo) != 0;
    if (bexp == 0x7fff) return fraction ? kFpNan : kFpInfinite;
    if (bexp == 0) return fraction ? kFpSubnormal : kFpZero;
    return kFpNormal;
}
bool quad_negative(GuestQuad q) { return static_cast<uint64_t>(q[1]) >> 63; }
WINAPK_GUEST_ABI int m_fpclassify(double x) { return fp_class(x); }
WINAPK_GUEST_ABI int m_fpclassifyf(float x) { return fp_class(x); }
WINAPK_GUEST_ABI int m_fpclassifyl(GuestQuad x) { return quad_class(x); }
WINAPK_GUEST_ABI int m_isfinitef(float x) { return std::isfinite(x); }
WINAPK_GUEST_ABI int m_isfinitel(GuestQuad x) { return (quad_class(x) & (kFpNan | kFpInfinite)) == 0; }
WINAPK_GUEST_ABI int m_isinfl(GuestQuad x) { return quad_class(x) == kFpInfinite; }
WINAPK_GUEST_ABI int m_isnanl(GuestQuad x) { return quad_class(x) == kFpNan; }
WINAPK_GUEST_ABI int m_isnormal(double x) { return std::isnormal(x); }
WINAPK_GUEST_ABI int m_isnormalf(float x) { return std::isnormal(x); }
WINAPK_GUEST_ABI int m_isnormall(GuestQuad x) { return quad_class(x) == kFpNormal; }
WINAPK_GUEST_ABI int m_signbit(double x) { return std::signbit(x); }
WINAPK_GUEST_ABI int m_signbitf(float x) { return std::signbit(x); }
WINAPK_GUEST_ABI int m_signbitl(GuestQuad x) { return quad_negative(x); }

// BSD's and System V's older names, as Bionic keeps them.
WINAPK_GUEST_ABI double m_lgamma_r(double x, int* sign) {
    const double r = std::lgamma(x);
    // Γ is negative between a negative odd integer and the even one below it.
    *sign = (x < 0 && std::floor(x) != x && std::fmod(std::floor(x), 2.0) != 0) ? -1 : 1;
    if (x == 0 && std::signbit(x)) *sign = -1;
    return r;
}
WINAPK_GUEST_ABI float m_lgammaf_r(float x, int* sign) { return static_cast<float>(m_lgamma_r(x, sign)); }
// The forms without a sign of their own leave it in signgam, a variable of libm's.
int g_signgam = 0;
WINAPK_GUEST_ABI double m_lgamma(double x) { return m_lgamma_r(x, &g_signgam); }
WINAPK_GUEST_ABI float m_lgammaf(float x) { return m_lgammaf_r(x, &g_signgam); }
WINAPK_GUEST_ABI double m_gamma(double x) { return m_lgamma(x); }
WINAPK_GUEST_ABI float m_gammaf(float x) { return m_lgammaf(x); }
WINAPK_GUEST_ABI double m_j0(double x) { return _j0(x); }
WINAPK_GUEST_ABI double m_j1(double x) { return _j1(x); }
WINAPK_GUEST_ABI double m_jn(int n, double x) { return _jn(n, x); }
WINAPK_GUEST_ABI double m_y0(double x) { return _y0(x); }
WINAPK_GUEST_ABI double m_y1(double x) { return _y1(x); }
WINAPK_GUEST_ABI double m_yn(int n, double x) { return _yn(n, x); }
WINAPK_GUEST_ABI float m_j0f(float x) { return static_cast<float>(_j0(x)); }
WINAPK_GUEST_ABI float m_j1f(float x) { return static_cast<float>(_j1(x)); }
WINAPK_GUEST_ABI float m_jnf(int n, float x) { return static_cast<float>(_jn(n, x)); }
WINAPK_GUEST_ABI float m_y0f(float x) { return static_cast<float>(_y0(x)); }
WINAPK_GUEST_ABI float m_y1f(float x) { return static_cast<float>(_y1(x)); }
WINAPK_GUEST_ABI float m_ynf(int n, float x) { return static_cast<float>(_yn(n, x)); }
WINAPK_GUEST_ABI double m_remquo(double x, double y, int* q) { return std::remquo(x, y, q); }
WINAPK_GUEST_ABI float m_remquof(float x, float y, int* q) { return std::remquo(x, y, q); }
// A guest long is 64 bits; an exponent beyond an int's range already saturates.
int exponent_of(int64_t n) { return n > 100000 ? 100000 : n < -100000 ? -100000 : static_cast<int>(n); }
WINAPK_GUEST_ABI double m_scalbln(double x, int64_t n) { return std::scalbn(x, exponent_of(n)); }
WINAPK_GUEST_ABI float m_scalblnf(float x, int64_t n) { return std::scalbn(x, exponent_of(n)); }
// scalb as FreeBSD's e_scalb.c, which Bionic builds: the exponent is a floating-point number.
template <typename T>
T scalb_of(T x, T fn) {
    if (std::isnan(x) || std::isnan(fn)) return x * fn;
    if (!std::isfinite(fn)) return fn > 0 ? x * fn : x / (-fn);
    if (std::rint(fn) != fn) return (fn - fn) / (fn - fn);
    if (fn > 65000) return std::scalbn(x, 65000);
    if (-fn > 65000) return std::scalbn(x, -65000);
    return std::scalbn(x, static_cast<int>(fn));
}
WINAPK_GUEST_ABI double m_scalb(double x, double fn) { return scalb_of(x, fn); }
WINAPK_GUEST_ABI float m_scalbf(float x, float fn) { return scalb_of(x, fn); }
WINAPK_GUEST_ABI double m_significand(double x) { return scalb_of(x, static_cast<double>(-std::ilogb(x))); }
WINAPK_GUEST_ABI float m_significandf(float x) { return scalb_of(x, static_cast<float>(-std::ilogb(x))); }
WINAPK_GUEST_ABI double m_nexttoward(double x, GuestQuad y) { return std::nexttoward(x, quad_to_ld(y)); }
WINAPK_GUEST_ABI float m_nexttowardf(float x, GuestQuad y) { return std::nexttoward(x, quad_to_ld(y)); }

// More long double functions, through the host's long double like the ones above; the ones that
// only choose or step a value work on the binary128 itself and lose nothing.
#define WINAPK_QUAD1(name, expr) \
    WINAPK_GUEST_ABI GuestQuad m_##name(GuestQuad qx) { const long double x = quad_to_ld(qx); return ld_to_quad(expr); }
#define WINAPK_QUAD2(name, expr)                                    \
    WINAPK_GUEST_ABI GuestQuad m_##name(GuestQuad qx, GuestQuad qy) { \
        const long double x = quad_to_ld(qx), y = quad_to_ld(qy);   \
        return ld_to_quad(expr);                                    \
    }
WINAPK_QUAD1(acosl, std::acos(x))
WINAPK_QUAD1(asinl, std::asin(x))
WINAPK_QUAD1(acoshl, std::acosh(x))
WINAPK_QUAD1(asinhl, std::asinh(x))
WINAPK_QUAD1(atanhl, std::atanh(x))
WINAPK_QUAD1(sinhl, std::sinh(x))
WINAPK_QUAD1(coshl, std::cosh(x))
WINAPK_QUAD1(tanhl, std::tanh(x))
WINAPK_QUAD1(cbrtl, std::cbrt(x))
WINAPK_QUAD1(erfl, std::erf(x))
WINAPK_QUAD1(erfcl, std::erfc(x))
WINAPK_QUAD1(expm1l, std::expm1(x))
WINAPK_QUAD1(log1pl, std::log1p(x))
WINAPK_QUAD1(logbl, std::logb(x))
WINAPK_QUAD1(nearbyintl, std::nearbyint(x))
WINAPK_QUAD1(rintl, std::rint(x))
WINAPK_QUAD1(lgammal, std::lgamma(x))
WINAPK_QUAD2(fdiml, std::fdim(x, y))
WINAPK_QUAD2(hypotl, std::hypot(x, y))
WINAPK_QUAD2(remainderl, std::remainder(x, y))
#undef WINAPK_QUAD1
#undef WINAPK_QUAD2
// tgammal is the double's tgamma on a device too (FreeBSD's imprecise.c): it overflows where tgamma does.
WINAPK_GUEST_ABI GuestQuad m_tgammal(GuestQuad x) {
    return ld_to_quad(std::tgamma(static_cast<double>(quad_to_ld(x))));
}
WINAPK_GUEST_ABI GuestQuad m_nanl(const char*) {
    GuestQuad q = {0, static_cast<long long>(0x7fff800000000000ull)};
    return q;
}
// -1, 0 or 1 as x is below, equal to or above y; neither is a NaN.
int quad_compare(GuestQuad x, GuestQuad y) {
    const auto magnitude = [](GuestQuad q) {
        return (static_cast<unsigned __int128>(static_cast<uint64_t>(q[1]) & 0x7fffffffffffffffull) << 64) |
               static_cast<uint64_t>(q[0]);
    };
    const unsigned __int128 mx = magnitude(x), my = magnitude(y);
    if (mx == 0 && my == 0) return 0;
    const bool nx = quad_negative(x), ny = quad_negative(y);
    if (nx != ny) return nx ? -1 : 1;
    if (mx == my) return 0;
    return ((mx < my) != nx) ? -1 : 1;
}
WINAPK_GUEST_ABI GuestQuad m_copysignl(GuestQuad x, GuestQuad y) {
    const uint64_t sign = 0x8000000000000000ull;
    x[1] = static_cast<int64_t>((static_cast<uint64_t>(x[1]) & ~sign) | (static_cast<uint64_t>(y[1]) & sign));
    return x;
}
WINAPK_GUEST_ABI GuestQuad m_fmal(GuestQuad x, GuestQuad y, GuestQuad z) {
    return ld_to_quad(std::fma(quad_to_ld(x), quad_to_ld(y), quad_to_ld(z)));
}
WINAPK_GUEST_ABI int m_finitef(float x) { return std::isfinite(x); }
WINAPK_GUEST_ABI GuestQuad m_fmaxl(GuestQuad x, GuestQuad y) {
    if (quad_class(x) == kFpNan) return y;
    if (quad_class(y) == kFpNan) return x;
    const int c = quad_compare(x, y);
    if (c == 0) return quad_negative(x) ? y : x;  // +0 over -0
    return c > 0 ? x : y;
}
WINAPK_GUEST_ABI GuestQuad m_fminl(GuestQuad x, GuestQuad y) {
    if (quad_class(x) == kFpNan) return y;
    if (quad_class(y) == kFpNan) return x;
    const int c = quad_compare(x, y);
    if (c == 0) return quad_negative(x) ? x : y;  // -0 under +0
    return c < 0 ? x : y;
}
WINAPK_GUEST_ABI GuestQuad m_nextafterl(GuestQuad x, GuestQuad y) {
    if (quad_class(x) == kFpNan) return x;
    if (quad_class(y) == kFpNan) return y;
    const int c = quad_compare(x, y);
    if (c == 0) return y;
    unsigned __int128 bits = (static_cast<unsigned __int128>(static_cast<uint64_t>(x[1])) << 64) |
                             static_cast<uint64_t>(x[0]);
    const unsigned __int128 sign = static_cast<unsigned __int128>(1) << 127;
    if ((bits & ~sign) == 0) {
        bits = (c < 0 ? 0 : sign) | 1;  // the smallest subnormal, toward y
    } else if ((c < 0) != quad_negative(x)) {
        ++bits;  // away from zero
    } else {
        --bits;
    }
    GuestQuad q = {static_cast<long long>(static_cast<uint64_t>(bits)),
                   static_cast<long long>(static_cast<uint64_t>(bits >> 64))};
    return q;
}
WINAPK_GUEST_ABI GuestQuad m_frexpl(GuestQuad x, int* e) { return ld_to_quad(std::frexp(quad_to_ld(x), e)); }
WINAPK_GUEST_ABI GuestQuad m_modfl(GuestQuad x, GuestQuad* whole) {
    long double w = 0;
    const long double r = std::modf(quad_to_ld(x), &w);
    *whole = ld_to_quad(w);
    return ld_to_quad(r);
}
WINAPK_GUEST_ABI GuestQuad m_scalbnl(GuestQuad x, int n) { return ld_to_quad(std::scalbn(quad_to_ld(x), n)); }
WINAPK_GUEST_ABI GuestQuad m_scalblnl(GuestQuad x, int64_t n) {
    return ld_to_quad(std::scalbn(quad_to_ld(x), exponent_of(n)));
}
WINAPK_GUEST_ABI int m_ilogbl(GuestQuad x) { return ilogb_of(quad_to_ld(x)); }
WINAPK_GUEST_ABI GuestQuad m_significandl(GuestQuad x) {
    const long double v = quad_to_ld(x);
    return ld_to_quad(scalb_of(v, static_cast<long double>(-std::ilogb(v))));
}
WINAPK_GUEST_ABI GuestQuad m_remquol(GuestQuad x, GuestQuad y, int* q) {
    return ld_to_quad(std::remquo(quad_to_ld(x), quad_to_ld(y), q));
}
WINAPK_GUEST_ABI void m_sincosl(GuestQuad x, GuestQuad* s, GuestQuad* c) {
    const long double v = quad_to_ld(x);
    *s = ld_to_quad(std::sin(v));
    *c = ld_to_quad(std::cos(v));
}
WINAPK_GUEST_ABI GuestQuad m_lgammal_r(GuestQuad x, int* sign) {
    const long double v = quad_to_ld(x);
    *sign = (v < 0 && std::floor(v) != v && std::fmod(std::floor(v), 2.0L) != 0) ? -1 : 1;
    if (v == 0 && std::signbit(v)) *sign = -1;
    return ld_to_quad(std::lgamma(v));
}

// ---- <complex.h> -----------------------------------------------------------------------------
// A C complex number is passed and returned as its two parts (two doubles in xmm0 and xmm1, two
// floats in one register), which a struct of the two is as well; a long double one, two
// binary128s, goes through memory, as that struct does. The functions are the host's C++ ones.
template <typename T>
struct GuestComplex {
    T re, im;
};
using Cd = GuestComplex<double>;
using Cf = GuestComplex<float>;
using Cl = GuestComplex<GuestQuad>;
template <typename T> std::complex<T> host_complex(GuestComplex<T> z) { return {z.re, z.im}; }
std::complex<long double> host_complex(const Cl& z) { return {quad_to_ld(z.re), quad_to_ld(z.im)}; }
template <typename T> GuestComplex<T> guest_complex(std::complex<T> z) { return {z.real(), z.imag()}; }
Cl guest_complex_l(std::complex<long double> z) { return {ld_to_quad(z.real()), ld_to_quad(z.imag())}; }
#define WINAPK_C1(name, expr)                                                                      \
    WINAPK_GUEST_ABI Cd c_##name(Cd gz) { const auto z = host_complex(gz); return guest_complex(expr); }       \
    WINAPK_GUEST_ABI Cf c_##name##f(Cf gz) { const auto z = host_complex(gz); return guest_complex(expr); }    \
    WINAPK_GUEST_ABI Cl c_##name##l(Cl gz) { const auto z = host_complex(gz); return guest_complex_l(expr); }
WINAPK_C1(cacos, std::acos(z)) WINAPK_C1(casin, std::asin(z)) WINAPK_C1(catan, std::atan(z))
WINAPK_C1(cacosh, std::acosh(z)) WINAPK_C1(casinh, std::asinh(z)) WINAPK_C1(catanh, std::atanh(z))
WINAPK_C1(ccos, std::cos(z)) WINAPK_C1(csin, std::sin(z)) WINAPK_C1(ctan, std::tan(z))
WINAPK_C1(ccosh, std::cosh(z)) WINAPK_C1(csinh, std::sinh(z)) WINAPK_C1(ctanh, std::tanh(z))
WINAPK_C1(cexp, std::exp(z)) WINAPK_C1(clog, std::log(z)) WINAPK_C1(csqrt, std::sqrt(z))
WINAPK_C1(cproj, std::proj(z))
#undef WINAPK_C1
// cpow as Bionic's (NetBSD's, from Cephes): by modulus and argument, so a real power of a real is exact.
template <typename T>
std::complex<T> cpow_of(std::complex<T> a, std::complex<T> z) {
    const T x = z.real(), y = z.imag(), absa = std::abs(a);
    if (absa == 0) return {0, 0};
    const T arga = std::arg(a);
    T r = std::pow(absa, x), theta = x * arga;
    if (y != 0) {
        r *= std::exp(-y * arga);
        theta += y * std::log(absa);
    }
    return {r * std::cos(theta), r * std::sin(theta)};
}
WINAPK_GUEST_ABI Cd c_cpow(Cd x, Cd y) { return guest_complex(cpow_of(host_complex(x), host_complex(y))); }
WINAPK_GUEST_ABI Cf c_cpowf(Cf x, Cf y) { return guest_complex(cpow_of(host_complex(x), host_complex(y))); }
WINAPK_GUEST_ABI Cl c_cpowl(Cl x, Cl y) { return guest_complex_l(cpow_of(host_complex(x), host_complex(y))); }
WINAPK_GUEST_ABI double c_cabs(Cd z) { return std::abs(host_complex(z)); }
WINAPK_GUEST_ABI float c_cabsf(Cf z) { return std::abs(host_complex(z)); }
WINAPK_GUEST_ABI GuestQuad c_cabsl(Cl z) { return ld_to_quad(std::abs(host_complex(z))); }
// The parts and the conjugate. A compiler answers these itself; code built without its builtins
// (-O0, -fno-builtin) calls them.
WINAPK_GUEST_ABI double c_creal(Cd z) { return z.re; }
WINAPK_GUEST_ABI float c_crealf(Cf z) { return z.re; }
WINAPK_GUEST_ABI GuestQuad c_creall(Cl z) { return z.re; }
WINAPK_GUEST_ABI double c_cimag(Cd z) { return z.im; }
WINAPK_GUEST_ABI float c_cimagf(Cf z) { return z.im; }
WINAPK_GUEST_ABI GuestQuad c_cimagl(Cl z) { return z.im; }
WINAPK_GUEST_ABI Cd c_conj(Cd z) { return {z.re, -z.im}; }
WINAPK_GUEST_ABI Cf c_conjf(Cf z) { return {z.re, -z.im}; }
WINAPK_GUEST_ABI Cl c_conjl(Cl z) {
    z.im[1] ^= static_cast<int64_t>(0x8000000000000000ull);  // the sign bit of a binary128
    return z;
}
WINAPK_GUEST_ABI double c_carg(Cd z) { return std::arg(host_complex(z)); }
WINAPK_GUEST_ABI float c_cargf(Cf z) { return std::arg(host_complex(z)); }
WINAPK_GUEST_ABI GuestQuad c_cargl(Cl z) { return ld_to_quad(std::arg(host_complex(z))); }

#define M(name) WINAPK_SHIM(#name, m_##name), WINAPK_SHIM(#name "f", m_##name##f)

// ---- scheduling policy and the passwd database ---------------------------------
//
// sched_getscheduler and the priority range: everything runs as SCHED_OTHER
// (0), whose priority range on Linux is 0..0; SCHED_FIFO (1) and SCHED_RR (2)
// span 1..99. ffmpeg and Hermes size thread priorities from these; the stub's
// 0 for both ends made the range empty.
WINAPK_GUEST_ABI int g_sched_getscheduler(int) { return 0; }
// An app may ask for the ordinary policies (SCHED_OTHER, SCHED_BATCH, SCHED_IDLE), at their one
// priority, 0; the real-time ones are not an app's to have.
WINAPK_GUEST_ABI int g_sched_setscheduler(int, int policy, const int* priority) {
    const bool real_time = policy == 1 || policy == 2;
    const bool ordinary = policy == 0 || policy == 3 || policy == 5;
    if (!priority || (!ordinary && !real_time) || (real_time ? *priority < 1 || *priority > 99 : *priority != 0)) {
        return *guest_errno() = kEINVAL, -1;
    }
    return real_time ? (*guest_errno() = kEPERM, -1) : 0;
}
WINAPK_GUEST_ABI int g_sched_setparam(int pid, const int* priority) { return g_sched_setscheduler(pid, 0, priority); }
WINAPK_GUEST_ABI int g_sched_get_priority_min(int policy) { return policy == 1 || policy == 2 ? 1 : 0; }
WINAPK_GUEST_ABI int g_sched_get_priority_max(int policy) { return policy == 1 || policy == 2 ? 99 : 0; }

// ---- users and groups: getpwnam, getpwuid, getgrnam, getgrgid and their _r forms ----
//
// Bionic's (libc/bionic/grp_pwd.cpp), which reads no /etc/passwd: Android's own ids by name
// (android_ids.inc), and an app's id as u<user>_a<n> (uid 10000+n of that user), u<user>_i<n> for
// an isolated process, and for groups the cache, external and shared ones (u0_a5_cache, all_a5).
// A system user's home is "/", an app's "/data", the shell "/bin/sh"; the passwd's password and
// gecos are null. No entry is null with ENOENT; the _r forms return the error and keep errno, and
// fail with ERANGE when the buffer cannot hold Bionic's own state (152 bytes for a user, 88 for a
// group, aligned). A device's vendor-defined ids (/vendor/etc/passwd, the OEM ranges) are none here.
// Bionic's LP64 structs.
struct GuestPasswd {
    char* pw_name;
    char* pw_passwd;
    uint32_t pw_uid;
    uint32_t pw_gid;
    char* pw_gecos;
    char* pw_dir;
    char* pw_shell;
};
struct GuestGroup {
    char* gr_name;
    char* gr_passwd;
    uint32_t gr_gid;
    char** gr_mem;
};
constexpr size_t kGrpPwdBufferSize = 32;
struct PasswdState {
    GuestPasswd passwd;
    char name[kGrpPwdBufferSize];
    char dir[kGrpPwdBufferSize];
    char sh[kGrpPwdBufferSize];
    int64_t getpwent_idx;
};
struct GroupState {
    GuestGroup group;
    char* members[2];
    char name[kGrpPwdBufferSize];
    int64_t getgrent_idx;
};
struct AndroidId {
    const char* name;
    uint32_t aid;
};
constexpr AndroidId kAndroidIds[] = {
#include "android_ids.inc"
};
constexpr uint32_t kAidSystem = 1000, kAidRadio = 1001, kAidBluetooth = 1002, kAidLog = 1007, kAidNfc = 1027,
                   kAidSecureElement = 1068, kAidNetworkStack = 1073, kAidShell = 2000, kAidAppStart = 10000,
                   kAidAppEnd = 19999, kAidCacheGidStart = 20000, kAidCacheGidEnd = 29999,
                   kAidExtGidStart = 30000, kAidExtGidEnd = 39999, kAidExtCacheGidStart = 40000,
                   kAidExtCacheGidEnd = 49999, kAidSharedGidStart = 50000, kAidSharedGidEnd = 59999,
                   kAidOverflowUid = 65534, kAidIsolatedStart = 90000, kAidIsolatedEnd = 99999,
                   kAidUserOffset = 100000;

void init_passwd_state(PasswdState* state) {
    std::memset(state, 0, sizeof(PasswdState) - sizeof(state->getpwent_idx));
    state->passwd.pw_name = state->name;
    state->passwd.pw_dir = state->dir;
    state->passwd.pw_shell = state->sh;
}
void init_group_state(GroupState* state) {
    std::memset(state, 0, sizeof(GroupState) - sizeof(state->getgrent_idx));
    state->group.gr_name = state->name;
    state->group.gr_mem = state->members;
    state->group.gr_mem[0] = state->group.gr_name;
}
const AndroidId* find_android_id(uint32_t id) {
    for (const AndroidId& a : kAndroidIds) if (a.aid == id) return &a;
    return nullptr;
}
const AndroidId* find_android_id(const char* name) {
    for (const AndroidId& a : kAndroidIds) if (!std::strcmp(a.name, name)) return &a;
    return nullptr;
}
// The platform ids a secondary user has too (PackageManagerService's shared users).
bool platform_id_secondary_user_allowed(uint32_t id) {
    for (uint32_t allowed : {kAidSystem, kAidRadio, kAidLog, kAidNfc, kAidBluetooth, kAidShell, kAidSecureElement,
                             kAidNetworkStack}) {
        if (allowed == id) return true;
    }
    return false;
}
bool is_valid_app_id(uint32_t id, bool is_group) {
    const uint32_t appid = id % kAidUserOffset;
    if (appid == kAidOverflowUid) return false;
    if (appid < kAidAppStart && platform_id_secondary_user_allowed(appid)) return true;
    // The shared GID range is only valid for the first user.
    if (appid >= kAidSharedGidStart && appid <= kAidSharedGidEnd && appid != id) return false;
    if (appid >= kAidAppStart && appid <= kAidAppEnd) return true;
    if (appid >= kAidIsolatedStart && appid <= kAidIsolatedEnd) return true;
    return is_group && appid >= kAidCacheGidStart && appid <= kAidSharedGidEnd;
}
// The id a name such as u0_a123 stands for, or 0 with ENOENT.
uint32_t app_id_from_name(const char* name, bool is_group) {
    auto none = [] { return *guest_errno() = kENOENT, 0u; };
    auto digit = [](char c) { return c >= '0' && c <= '9'; };
    char* end;
    unsigned long userid;
    bool is_shared_gid = false;
    if (is_group && name[0] == 'a' && name[1] == 'l' && name[2] == 'l') {
        end = const_cast<char*>(name + 3);
        userid = 0;
        is_shared_gid = true;
    } else if (name[0] == 'u' && digit(name[1])) {
        userid = std::strtoul(name + 1, &end, 10);
    } else {
        return none();
    }
    if (end[0] != '_' || end[1] == 0) return none();
    unsigned long appid = 0;
    if (end[1] == 'a' && digit(end[2])) {
        if (is_shared_gid) {
            appid = std::strtoul(end + 2, &end, 10) + kAidSharedGidStart;
            if (appid > kAidSharedGidEnd) return none();
        } else {
            appid = std::strtoul(end + 2, &end, 10);
            if (is_group && !std::strcmp(end, "_ext_cache")) {
                end += 10;
                appid += kAidExtCacheGidStart;
            } else if (is_group && !std::strcmp(end, "_ext")) {
                end += 4;
                appid += kAidExtGidStart;
            } else if (is_group && !std::strcmp(end, "_cache")) {
                end += 6;
                appid += kAidCacheGidStart;
            } else {
                appid += kAidAppStart;
            }
        }
    } else if (end[1] == 'i' && digit(end[2])) {
        appid = std::strtoul(end + 2, &end, 10) + kAidIsolatedStart;
    } else if (const AndroidId* a = find_android_id(end + 1)) {
        appid = a->aid;
        end += std::strlen(a->name) + 1;
        if (!platform_id_secondary_user_allowed(static_cast<uint32_t>(appid))) return none();
    }
    // The whole string was one of the three, the user is a real one and the id is inside it.
    if (end[0] != 0 || userid > 1000 || appid >= kAidUserOffset) return none();
    return static_cast<uint32_t>(appid + userid * kAidUserOffset);
}
void print_app_name_from_uid(uint32_t uid, char* buffer, size_t n) {
    const uint32_t appid = uid % kAidUserOffset, userid = uid / kAidUserOffset;
    if (appid >= kAidIsolatedStart) {
        std::snprintf(buffer, n, "u%u_i%u", userid, appid - kAidIsolatedStart);
    } else if (appid < kAidAppStart) {
        if (const AndroidId* a = find_android_id(appid)) std::snprintf(buffer, n, "u%u_%s", userid, a->name);
    } else {
        std::snprintf(buffer, n, "u%u_a%u", userid, appid - kAidAppStart);
    }
}
void print_app_name_from_gid(uint32_t gid, char* buffer, size_t n) {
    const uint32_t appid = gid % kAidUserOffset, userid = gid / kAidUserOffset;
    if (appid >= kAidIsolatedStart) {
        std::snprintf(buffer, n, "u%u_i%u", userid, appid - kAidIsolatedStart);
    } else if (userid == 0 && appid >= kAidSharedGidStart && appid <= kAidSharedGidEnd) {
        std::snprintf(buffer, n, "all_a%u", appid - kAidSharedGidStart);
    } else if (appid >= kAidExtCacheGidStart && appid <= kAidExtCacheGidEnd) {
        std::snprintf(buffer, n, "u%u_a%u_ext_cache", userid, appid - kAidExtCacheGidStart);
    } else if (appid >= kAidExtGidStart && appid <= kAidExtGidEnd) {
        std::snprintf(buffer, n, "u%u_a%u_ext", userid, appid - kAidExtGidStart);
    } else if (appid >= kAidCacheGidStart && appid <= kAidCacheGidEnd) {
        std::snprintf(buffer, n, "u%u_a%u_cache", userid, appid - kAidCacheGidStart);
    } else if (appid < kAidAppStart) {
        if (const AndroidId* a = find_android_id(appid)) std::snprintf(buffer, n, "u%u_%s", userid, a->name);
    } else {
        std::snprintf(buffer, n, "u%u_a%u", userid, appid - kAidAppStart);
    }
}
GuestPasswd* android_id_to_passwd(PasswdState* state, const AndroidId* a) {
    std::snprintf(state->name, sizeof state->name, "%s", a->name);
    std::snprintf(state->dir, sizeof state->dir, "/");
    std::snprintf(state->sh, sizeof state->sh, "/bin/sh");
    state->passwd.pw_uid = a->aid;
    state->passwd.pw_gid = a->aid;
    return &state->passwd;
}
GuestPasswd* app_id_to_passwd(uint32_t uid, PasswdState* state) {
    if (uid < kAidAppStart || !is_valid_app_id(uid, false)) return *guest_errno() = kENOENT, nullptr;
    print_app_name_from_uid(uid, state->name, sizeof state->name);
    std::snprintf(state->dir, sizeof state->dir, uid % kAidUserOffset < kAidAppStart ? "/" : "/data");
    std::snprintf(state->sh, sizeof state->sh, "/bin/sh");
    state->passwd.pw_uid = uid;
    state->passwd.pw_gid = uid;
    return &state->passwd;
}
GuestGroup* app_id_to_group(uint32_t gid, GroupState* state) {
    if (gid < kAidAppStart || !is_valid_app_id(gid, true)) return *guest_errno() = kENOENT, nullptr;
    print_app_name_from_gid(gid, state->name, sizeof state->name);
    state->group.gr_gid = gid;
    return &state->group;
}
// The ids left to a device's maker: "oem_2900".
bool is_oem_id(uint32_t id) { return (id >= 2900 && id <= 2999) || (id >= 5000 && id <= 5999); }
uint32_t oem_id_from_name(const char* name) {
    unsigned id = 0;
    return std::sscanf(name, "oem_%u", &id) == 1 && is_oem_id(id) ? id : 0;
}
GuestPasswd* passwd_of_uid(uint32_t uid, PasswdState* state) {
    if (const AndroidId* a = find_android_id(uid)) return android_id_to_passwd(state, a);
    if (is_oem_id(uid)) {
        const std::string name = "oem_" + std::to_string(uid);
        const AndroidId oem{name.c_str(), uid};
        return android_id_to_passwd(state, &oem);
    }
    return app_id_to_passwd(uid, state);
}
GuestPasswd* passwd_of_name(const char* login, PasswdState* state) {
    if (const AndroidId* a = find_android_id(login)) return android_id_to_passwd(state, a);
    if (const uint32_t id = oem_id_from_name(login)) return passwd_of_uid(id, state);
    return app_id_to_passwd(app_id_from_name(login, false), state);
}
GuestGroup* group_of(const AndroidId* a, GroupState* state) {
    std::snprintf(state->name, sizeof state->name, "%s", a->name);
    state->group.gr_gid = a->aid;
    return &state->group;
}
GuestGroup* group_of_gid(uint32_t gid, GroupState* state) {
    if (const AndroidId* a = find_android_id(gid)) return group_of(a, state);
    if (is_oem_id(gid)) {
        const std::string name = "oem_" + std::to_string(gid);
        const AndroidId oem{name.c_str(), gid};
        return group_of(&oem, state);
    }
    return app_id_to_group(gid, state);
}
GuestGroup* group_of_name(const char* name, GroupState* state) {
    if (const AndroidId* a = find_android_id(name)) return group_of(a, state);
    if (const uint32_t id = oem_id_from_name(name)) return group_of_gid(id, state);
    return app_id_to_group(app_id_from_name(name, true), state);
}
PasswdState* passwd_tls() {
    thread_local PasswdState state;
    init_passwd_state(&state);
    return &state;
}
GroupState* group_tls() {
    thread_local GroupState state;
    init_group_state(&state);
    return &state;
}
WINAPK_GUEST_ABI GuestPasswd* g_getpwuid(uint32_t uid) { return passwd_of_uid(uid, passwd_tls()); }
WINAPK_GUEST_ABI GuestPasswd* g_getpwnam(const char* login) { return passwd_of_name(login, passwd_tls()); }
WINAPK_GUEST_ABI GuestGroup* g_getgrgid(uint32_t gid) { return group_of_gid(gid, group_tls()); }
WINAPK_GUEST_ABI GuestGroup* g_getgrnam(const char* name) { return group_of_name(name, group_tls()); }
// Walking all of them: Android's own ids, the maker's, then the first user's apps and what else has an
// id of its own (a group walk has the caches' and the shared ones too). Further users' are not listed.
struct IdRange {
    uint32_t start, end;
};
constexpr IdRange kUserRanges[] = {{kAidAppStart, kAidAppEnd}, {kAidIsolatedStart, kAidIsolatedEnd}};
constexpr IdRange kGroupRanges[] = {{kAidAppStart, kAidAppEnd},
                                    {kAidCacheGidStart, kAidCacheGidEnd},
                                    {kAidExtGidStart, kAidExtGidEnd},
                                    {kAidExtCacheGidStart, kAidExtCacheGidEnd},
                                    {kAidSharedGidStart, kAidSharedGidEnd},
                                    {kAidIsolatedStart, kAidIsolatedEnd}};
// The id at place `index` of the walk; false past its end.
template <size_t N>
bool id_at(int64_t index, const IdRange (&apps)[N], uint32_t* id) {
    constexpr int64_t kNamed = sizeof kAndroidIds / sizeof kAndroidIds[0];
    if (index < kNamed) return *id = kAndroidIds[index].aid, true;
    index -= kNamed;
    for (const IdRange& r : {IdRange{2900, 2999}, IdRange{5000, 5999}}) {
        if (index <= r.end - r.start) return *id = r.start + static_cast<uint32_t>(index), true;
        index -= r.end - r.start + 1;
    }
    for (const IdRange& r : apps) {
        if (index <= r.end - r.start) return *id = r.start + static_cast<uint32_t>(index), true;
        index -= r.end - r.start + 1;
    }
    return false;
}
WINAPK_GUEST_ABI GuestPasswd* g_getpwent() {
    PasswdState* state = passwd_tls();
    uint32_t id;
    return id_at(state->getpwent_idx, kUserRanges, &id) ? ++state->getpwent_idx, passwd_of_uid(id, state) : nullptr;
}
WINAPK_GUEST_ABI void g_setpwent() { passwd_tls()->getpwent_idx = 0; }  // endpwent too
WINAPK_GUEST_ABI GuestGroup* g_getgrent() {
    GroupState* state = group_tls();
    uint32_t id;
    return id_at(state->getgrent_idx, kGroupRanges, &id) ? ++state->getgrent_idx, group_of_gid(id, state) : nullptr;
}
WINAPK_GUEST_ABI void g_setgrent() { group_tls()->getgrent_idx = 0; }  // endgrent too
// The _r forms: Bionic's state lives in the caller's buffer, aligned; errno is as it was.
int getpasswd_r(bool by_name, const char* name, uint32_t uid, GuestPasswd* pwd, char* buf, size_t buflen,
                GuestPasswd** result) {
    const int saved = *guest_errno();
    *result = nullptr;
    char* p = reinterpret_cast<char*>((reinterpret_cast<uintptr_t>(buf) + 7) & ~uintptr_t{7});
    if (p + sizeof(PasswdState) > buf + buflen) return kERANGE;
    PasswdState* state = reinterpret_cast<PasswdState*>(p);
    init_passwd_state(state);
    const GuestPasswd* found = by_name ? passwd_of_name(name, state) : passwd_of_uid(uid, state);
    const int error = *guest_errno();
    *guest_errno() = saved;
    if (!found) return error;
    *pwd = *found;
    *result = pwd;
    return 0;
}
int getgroup_r(bool by_name, const char* name, uint32_t gid, GuestGroup* grp, char* buf, size_t buflen,
               GuestGroup** result) {
    const int saved = *guest_errno();
    *result = nullptr;
    char* p = reinterpret_cast<char*>((reinterpret_cast<uintptr_t>(buf) + 7) & ~uintptr_t{7});
    if (p + sizeof(GroupState) > buf + buflen) return kERANGE;
    GroupState* state = reinterpret_cast<GroupState*>(p);
    init_group_state(state);
    const GuestGroup* found = by_name ? group_of_name(name, state) : group_of_gid(gid, state);
    const int error = *guest_errno();
    *guest_errno() = saved;
    if (!found) return error;
    *grp = *found;
    *result = grp;
    return 0;
}
WINAPK_GUEST_ABI int g_getpwuid_r(uint32_t uid, GuestPasswd* pwd, char* buf, size_t buflen, GuestPasswd** result) {
    return getpasswd_r(false, nullptr, uid, pwd, buf, buflen, result);
}
WINAPK_GUEST_ABI int g_getpwnam_r(const char* name, GuestPasswd* pwd, char* buf, size_t buflen,
                                  GuestPasswd** result) {
    return getpasswd_r(true, name, 0, pwd, buf, buflen, result);
}
WINAPK_GUEST_ABI int g_getgrgid_r(uint32_t gid, GuestGroup* grp, char* buf, size_t buflen, GuestGroup** result) {
    return getgroup_r(false, nullptr, gid, grp, buf, buflen, result);
}
WINAPK_GUEST_ABI int g_getgrnam_r(const char* name, GuestGroup* grp, char* buf, size_t buflen, GuestGroup** result) {
    return getgroup_r(true, name, 0, grp, buf, buflen, result);
}
// All users are in just one group, the one passed in (Bionic).
WINAPK_GUEST_ABI int g_getgrouplist(const char*, uint32_t group, uint32_t* groups, int* ngroups) {
    if (*ngroups < 1) return *ngroups = 1, -1;
    groups[0] = group;
    return *ngroups = 1;
}

// <search.h>'s hash table (hcreate, hsearch and the _r forms), as Bionic has FreeBSD's: keys are
// compared as strings and kept by pointer, an entry's address stays the same while the table
// lives, and the table grows as it fills. hsearch_data holds one pointer, the table.
struct GuestHashEntry {
    char* key;
    void* data;
};
using GuestHashTable = std::unordered_map<std::string, GuestHashEntry>;
struct GuestHsearchData {
    GuestHashTable* table;
};
GuestHsearchData g_hsearch_global;
WINAPK_GUEST_ABI int g_hcreate_r(size_t, GuestHsearchData* htab) {
    htab->table = new (std::nothrow) GuestHashTable();
    return htab->table ? 1 : 0;
}
WINAPK_GUEST_ABI void g_hdestroy_r(GuestHsearchData* htab) {
    delete htab->table;
    htab->table = nullptr;
}
WINAPK_GUEST_ABI int g_hsearch_r(GuestHashEntry item, int action, GuestHashEntry** result, GuestHsearchData* htab) {
    GuestHashTable& table = *htab->table;
    auto found = table.find(item.key);
    if (found == table.end()) {
        if (action == 0) {  // FIND
            *result = nullptr;
            *guest_errno() = 3;  // ESRCH
            return 0;
        }
        found = table.emplace(item.key, item).first;
    }
    *result = &found->second;
    return 1;
}
WINAPK_GUEST_ABI int g_hcreate(size_t n) { return g_hcreate_r(n, &g_hsearch_global); }
WINAPK_GUEST_ABI void g_hdestroy() { g_hdestroy_r(&g_hsearch_global); }
WINAPK_GUEST_ABI GuestHashEntry* g_hsearch(GuestHashEntry item, int action) {
    GuestHashEntry* result = nullptr;
    return g_hsearch_r(item, action, &result, &g_hsearch_global) ? result : nullptr;
}
// ---- <search.h>: tsearch and friends ----------------------------------------
//
// A plain binary search tree, as bionic's: the node's first member is the
// key, which is what a caller reads through the returned pointer. The
// comparator and twalk's action are the guest's, called as System V
// functions (an arm64 guest's through the bridge).
struct TNode {
    const void* key;
    TNode* left;
    TNode* right;
};
using TCompare = int(WINAPK_GUEST_ABI*)(const void*, const void*);
using TAction = void(WINAPK_GUEST_ABI*)(const void*, int, int);  // node, VISIT, level
WINAPK_GUEST_ABI void* g_tsearch(const void* key, void** rootp, TCompare cmp) {
    if (!rootp || !cmp) return nullptr;
    TNode** p = reinterpret_cast<TNode**>(rootp);
    while (*p) {
        const int c = cmp(key, (*p)->key);
        if (c == 0) return *p;
        p = c < 0 ? &(*p)->left : &(*p)->right;
    }
    *p = new TNode{key, nullptr, nullptr};
    return *p;
}
WINAPK_GUEST_ABI void* g_tfind(const void* key, void* const* rootp, TCompare cmp) {
    if (!rootp || !cmp) return nullptr;
    TNode* n = static_cast<TNode*>(*rootp);
    while (n) {
        const int c = cmp(key, n->key);
        if (c == 0) return n;
        n = c < 0 ? n->left : n->right;
    }
    return nullptr;
}
WINAPK_GUEST_ABI void* g_tdelete(const void* key, void** rootp, TCompare cmp) {
    if (!rootp || !*rootp || !cmp) return nullptr;
    TNode** p = reinterpret_cast<TNode**>(rootp);
    TNode* parent = nullptr;
    while (*p) {
        const int c = cmp(key, (*p)->key);
        if (c == 0) break;
        parent = *p;
        p = c < 0 ? &(*p)->left : &(*p)->right;
    }
    TNode* n = *p;
    if (!n) return nullptr;
    if (!n->left) {
        *p = n->right;
    } else if (!n->right) {
        *p = n->left;
    } else {
        // Two children: the in-order successor takes the node's place.
        TNode** s = &n->right;
        while ((*s)->left) s = &(*s)->left;
        TNode* succ = *s;
        *s = succ->right;
        succ->left = n->left;
        succ->right = n->right;
        *p = succ;
    }
    delete n;
    return parent ? static_cast<void*>(parent) : static_cast<void*>(rootp);  // the parent, or "the root went"
}
void twalk_from(const TNode* n, TAction action, int level) {
    if (!n) return;
    if (!n->left && !n->right) {
        action(n, 3, level);  // leaf
        return;
    }
    action(n, 0, level);  // preorder
    twalk_from(n->left, action, level + 1);
    action(n, 1, level);  // postorder
    twalk_from(n->right, action, level + 1);
    action(n, 2, level);  // endorder
}
WINAPK_GUEST_ABI void g_twalk(const void* root, TAction action) {
    if (root && action) twalk_from(static_cast<const TNode*>(root), action, 0);
}
using TFree = void(WINAPK_GUEST_ABI*)(void*);
void tdestroy_from(TNode* n, TFree free_node) {
    if (!n) return;
    tdestroy_from(n->left, free_node);
    tdestroy_from(n->right, free_node);
    if (free_node) free_node(const_cast<void*>(n->key));
    delete n;
}
WINAPK_GUEST_ABI void g_tdestroy(void* root, TFree free_node) { tdestroy_from(static_cast<TNode*>(root), free_node); }

// ---- calls that were missing ---------------------------------------------------------------
// See the same heading in stdio.cpp: the loader's fallback answers 0, which for these is "done" or a
// valid-looking result. Each now fails as Linux reports the failure, the unsupported ones saying so once.

// mremap(old, old_len, new_len, flags[, new]) for private memory (anonymous mappings, a thread's or the
// heap's pages). Windows cannot move pages to another address, so a move copies: the new mapping gets
// the old one's bytes and protection, and the old one is unmapped, or with MREMAP_DONTUNMAP stays
// mapped and reads back as zeros, as a private anonymous mapping's pages do after the move. Shrinking
// unmaps the tail in place. Growing in place takes the free address space right after the mapping when
// Windows can allocate there (an allocation starts on a 64 KiB boundary); otherwise MREMAP_MAYMOVE
// moves, and without it the answer is ENOMEM, Linux's when the next pages are taken. As on Linux, the
// old range must be one mapping (here: one state and one protection throughout), else EFAULT. A file's
// view, or the private copy that stands for a shared file mapping, cannot move or grow (another
// mapping of the file would no longer see it): ENOMEM, on which callers map, copy and unmap themselves.
// The flags' rules and the errors are mremap(2)'s and the kernel's (mm/mremap.c): EINVAL for an address off
// a page, new_len 0, unknown flags, MREMAP_FIXED or MREMAP_DONTUNMAP without MREMAP_MAYMOVE, DONTUNMAP with a
// change of size, a fixed destination overlapping the source, and old_len 0 on private memory (only a shared
// mapping can be duplicated that way).
constexpr int kMremapMaymove = 1, kMremapFixed = 2, kMremapDontunmap = 4;

// Sets Windows protection `prot` over [p, p + n), region by region (a MAP_FIXED range may span several).
void protect_regions(uintptr_t p, size_t n, DWORD prot) {
    const uintptr_t end = p + n;
    while (p < end) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(reinterpret_cast<void*>(p), &mbi, sizeof mbi)) return;
        const uintptr_t next = std::min(end, reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize);
        DWORD old;
        if (mbi.State == MEM_COMMIT) VirtualProtect(reinterpret_cast<void*>(p), next - p, prot, &old);
        p = next;
    }
}

bool in_shared_copy(uintptr_t a, size_t len) {
    std::lock_guard<std::mutex> hold(g_maps_lock);
    auto it = g_copies.lower_bound(a + len);
    if (it == g_copies.begin()) return false;
    --it;
    return it->first + it->second.len > a;
}

WINAPK_GUEST_ABI void* g_mremap(void* old_addr, size_t old_len, size_t new_len, int flags, void* new_addr) {
    void* const kFailed = reinterpret_cast<void*>(-1);
    const auto a = reinterpret_cast<uintptr_t>(old_addr);
    const bool may_move = flags & kMremapMaymove, fixed = flags & kMremapFixed, dont_unmap = flags & kMremapDontunmap;
    if ((a & 4095) || new_len == 0 || (flags & ~7) || (fixed && !may_move) ||
        (dont_unmap && (!may_move || old_len != new_len)) || old_len > UINTPTR_MAX - a - 4095 ||
        new_len > UINTPTR_MAX - 4095) {
        return *guest_errno() = kEINVAL, kFailed;
    }
    old_len = (old_len + 4095) & ~size_t{4095};
    new_len = (new_len + 4095) & ~size_t{4095};
    // old_len 0 makes a second mapping of shared memory on Linux; there is none of that here.
    if (old_len == 0) return *guest_errno() = kEINVAL, kFailed;

    // The old range: one state and protection throughout, private memory.
    MEMORY_BASIC_INFORMATION first{};
    if (!VirtualQuery(old_addr, &first, sizeof first) || first.State == MEM_FREE) {
        return *guest_errno() = kEFAULT, kFailed;
    }
    for (uintptr_t p = a; p < a + old_len;) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(reinterpret_cast<void*>(p), &mbi, sizeof mbi) || mbi.State == MEM_FREE ||
            mbi.State != first.State || (mbi.State == MEM_COMMIT && mbi.Protect != first.Protect)) {
            return *guest_errno() = kEFAULT, kFailed;
        }
        p = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    if (first.Type != MEM_PRIVATE || in_shared_view(old_addr, old_len) || in_shared_copy(a, old_len)) {
        if (!fixed && !dont_unmap && new_len == old_len) return old_addr;
        static std::atomic<bool> said{false};
        say_once(said, "mremap() of a file mapping", "a file's mapping cannot move or grow; the call fails with ENOMEM");
        return *guest_errno() = kENOMEM, kFailed;
    }
    const bool committed = first.State == MEM_COMMIT;

    if (!fixed && !dont_unmap) {
        if (new_len <= old_len) {
            if (new_len < old_len) g_munmap(reinterpret_cast<void*>(a + new_len), old_len - new_len);
            return old_addr;
        }
        // Growing in place: free address space right after, on an allocation boundary.
        const uintptr_t tail = a + old_len;
        const size_t extra = new_len - old_len;
        MEMORY_BASIC_INFORMATION next{};
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        if (tail % si.dwAllocationGranularity == 0 && VirtualQuery(reinterpret_cast<void*>(tail), &next, sizeof next) &&
            next.State == MEM_FREE && next.RegionSize >= extra) {
            void* got = VirtualAlloc(reinterpret_cast<void*>(tail), extra, committed ? MEM_RESERVE | MEM_COMMIT : MEM_RESERVE,
                                     committed ? first.Protect : PAGE_NOACCESS);
            if (got == reinterpret_cast<void*>(tail)) {
                std::lock_guard<std::mutex> hold(g_maps_lock);
                g_maps[tail] = extra;
                return old_addr;
            }
            if (got) VirtualFree(got, 0, MEM_RELEASE);
        }
        if (!may_move) return *guest_errno() = kENOMEM, kFailed;
    }

    // Moving: a fresh mapping, at `new_addr` with MREMAP_FIXED, the bytes copied over.
    if (fixed) {
        const auto n = reinterpret_cast<uintptr_t>(new_addr);
        if ((n & 4095) || n > UINTPTR_MAX - new_len || (n < a + old_len && a < n + new_len)) {
            return *guest_errno() = kEINVAL, kFailed;
        }
    }
    const int map_flags = 0x22 | (fixed ? 0x10 : 0);  // MAP_PRIVATE | MAP_ANONYMOUS [| MAP_FIXED]
    void* dest = g_mmap(fixed ? new_addr : nullptr, new_len, committed ? 3 : 0, map_flags, -1, 0);
    if (dest == kFailed) return kFailed;
    if (committed) {
        // Pages the guest cannot read (PROT_NONE or execute-only, committed) still hold bytes to carry over.
        const DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                               PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
        const bool open = (first.Protect & readable) && !(first.Protect & PAGE_GUARD);
        DWORD old;
        if (!open) VirtualProtect(old_addr, old_len, PAGE_READONLY, &old);
        std::memcpy(dest, old_addr, std::min(old_len, new_len));
        if (!open) VirtualProtect(old_addr, old_len, first.Protect, &old);
        protect_regions(reinterpret_cast<uintptr_t>(dest), new_len, first.Protect);
    }
    if (dont_unmap) {
        if (committed) {
            // Fresh zero pages under the same protection: decommitted and committed again.
            DWORD old;
            if (VirtualFree(old_addr, old_len, MEM_DECOMMIT)) VirtualAlloc(old_addr, old_len, MEM_COMMIT, first.Protect);
            else if (VirtualProtect(old_addr, old_len, PAGE_READWRITE, &old)) {
                std::memset(old_addr, 0, old_len);
                VirtualProtect(old_addr, old_len, old, &old);
            }
        }
    } else {
        g_munmap(old_addr, old_len);
    }
    return dest;
}
// System V shared memory: ENOSYS, as on Android, whose kernels are built without it. shmat's failure
// is (void*)-1, not null.
WINAPK_GUEST_ABI int64_t g_sysv_shm() {
    static std::atomic<bool> said{false};
    say_once(said, "shmget()/shmat()", "System V shared memory does not exist on Android; the call fails with ENOSYS");
    return *guest_errno() = kENOSYS, -1;
}
// What only root may do: EPERM, the answer an app gets on a device.
WINAPK_GUEST_ABI int g_root_only() { return *guest_errno() = kEPERM, -1; }
// Extended attributes: ENOTSUP, as on a file system without them.
WINAPK_GUEST_ABI int64_t g_no_xattr() { return *guest_errno() = kENOTSUP, -1; }

// sysinfo(2): memory and uptime, the fields callers size caches by. (Unwritten, the struct was read
// as it lay on the caller's stack.)
struct GuestSysinfo {
    int64_t uptime;
    uint64_t loads[3], totalram, freeram, sharedram, bufferram, totalswap, freeswap;
    uint16_t procs, pad;
    uint64_t totalhigh, freehigh;
    uint32_t mem_unit;
};
static_assert(sizeof(GuestSysinfo) == 112, "Linux struct sysinfo on x86_64");
WINAPK_GUEST_ABI int g_sysinfo(GuestSysinfo* out) {
    if (!out) return *guest_errno() = kEFAULT, -1;
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof(ms);
    GlobalMemoryStatusEx(&ms);
    std::memset(out, 0, sizeof(*out));
    out->uptime = static_cast<int64_t>(GetTickCount64() / 1000);
    out->totalram = ms.ullTotalPhys;
    out->freeram = ms.ullAvailPhys;
    out->totalswap = ms.ullTotalPageFile > ms.ullTotalPhys ? ms.ullTotalPageFile - ms.ullTotalPhys : 0;
    out->freeswap = std::min<uint64_t>(out->totalswap, ms.ullAvailPageFile);
    out->procs = 1;
    out->mem_unit = 1;
    return 0;
}

// ---- <regex.h> -------------------------------------------------------------------------------
// POSIX regular expressions over the C++ library's, which has both POSIX grammars and their
// leftmost-longest rule; Bionic's own is Henry Spencer's. regex_t is Bionic's: the count of
// subexpressions at offset 8, which callers read, and a pointer that is ours.
struct GuestRegex {
    int magic;
    size_t nsub;
    const char* endp;  // REG_PEND: where the pattern ends
    void* guts;
};
struct GuestRegmatch {
    int64_t so, eo;
};
struct CompiledRegex {
    std::regex re;
    bool nosub = false, newline = false;
};
constexpr int kRegMagic = 62053;  // Spencer's MAGIC1, what a compiled regex_t starts with
constexpr int kRegNoMatch = 1, kRegBadPat = 2, kRegEspace = 12, kRegInvArg = 16;

int reg_error_of(std::regex_constants::error_type e) {
    using namespace std::regex_constants;
    if (e == error_collate) return 3;
    if (e == error_ctype) return 4;
    if (e == error_escape) return 5;
    if (e == error_backref) return 6;
    if (e == error_brack) return 7;
    if (e == error_paren) return 8;
    if (e == error_brace) return 9;
    if (e == error_badbrace) return 10;
    if (e == error_range) return 11;
    if (e == error_badrepeat) return 13;
    if (e == error_space || e == error_complexity || e == error_stack) return kRegEspace;
    return kRegBadPat;
}

// cflags: REG_EXTENDED 1, REG_ICASE 2, REG_NOSUB 4, REG_NEWLINE 8, REG_NOSPEC 16, REG_PEND 32.
WINAPK_GUEST_ABI int g_regcomp(GuestRegex* preg, const char* pattern, int cflags) {
    if ((cflags & 1) && (cflags & 16)) return kRegInvArg;
    std::string text = (cflags & 32) ? std::string(pattern, preg->endp) : std::string(pattern);
    if (cflags & 16) {  // REG_NOSPEC: the pattern is a plain string
        std::string plain;
        for (const char c : text) {
            if (std::strchr("\\[]*.^$", c)) plain += '\\';
            plain += c;
        }
        text.swap(plain);
    }
    auto flags = (cflags & 1) ? std::regex::extended : std::regex::basic;
    if (cflags & 2) flags |= std::regex::icase;
    if (cflags & 4) flags |= std::regex::nosubs;
    auto* compiled = new CompiledRegex;
    try {
        compiled->re.assign(text, flags);
    } catch (const std::regex_error& e) {
        delete compiled;
        return reg_error_of(e.code());
    } catch (const std::bad_alloc&) {
        delete compiled;
        return kRegEspace;
    }
    compiled->nosub = (cflags & 4) != 0;
    compiled->newline = (cflags & 8) != 0;
    preg->magic = kRegMagic;
    preg->nsub = compiled->re.mark_count();
    preg->guts = compiled;
    return 0;
}

// eflags: REG_NOTBOL 1, REG_NOTEOL 2, REG_STARTEND 4 (the string is pmatch[0]'s range).
WINAPK_GUEST_ABI int g_regexec(const GuestRegex* preg, const char* string, size_t nmatch, GuestRegmatch* pmatch,
                               int eflags) {
    if (!preg || preg->magic != kRegMagic || !preg->guts) return 2;
    const auto* compiled = static_cast<const CompiledRegex*>(preg->guts);
    const char* first = string;
    const char* last;
    if (eflags & 4) {
        if (!pmatch || pmatch[0].eo < pmatch[0].so) return kRegInvArg;
        first = string + pmatch[0].so;
        last = string + pmatch[0].eo;
    } else {
        last = string + std::strlen(string);
    }
    if (compiled->nosub) nmatch = 0;
    std::cmatch found;
    bool matched = false;
    try {
        // REG_NEWLINE: ^ and $ also match at a newline and no '.' or bracket crosses one, so each
        // line is searched as a string of its own.
        for (const char* line = first;;) {
            const char* end = compiled->newline ? std::find(line, last, '\n') : last;
            auto flags = std::regex_constants::match_default;
            if ((eflags & 1) && line == first) flags |= std::regex_constants::match_not_bol;
            if ((eflags & 2) && end == last) flags |= std::regex_constants::match_not_eol;
            if (std::regex_search(line, end, found, compiled->re, flags)) {
                matched = true;
                break;
            }
            if (end == last) break;
            line = end + 1;
        }
    } catch (const std::regex_error&) {
        return kRegEspace;
    } catch (const std::bad_alloc&) {
        return kRegEspace;
    }
    if (!matched) return kRegNoMatch;
    for (size_t i = 0; i < nmatch; ++i) {
        const bool has = i < found.size() && found[i].matched;
        pmatch[i].so = has ? found[i].first - string : -1;
        pmatch[i].eo = has ? found[i].second - string : -1;
    }
    return 0;
}

// Bionic's texts (Spencer's regerror). The length the whole text needs, with its NUL.
WINAPK_GUEST_ABI size_t g_regerror(int code, const GuestRegex*, char* buf, size_t size) {
    static const char* const kTexts[] = {
        "*** unknown regexp error code ***",
        "regexec() failed to match",
        "invalid regular expression",
        "invalid collating element",
        "invalid character class",
        "trailing backslash (\\)",
        "invalid backreference number",
        "brackets ([ ]) not balanced",
        "parentheses not balanced",
        "braces not balanced",
        "invalid repetition count(s)",
        "invalid character range",
        "out of memory",
        "repetition-operator operand invalid",
        "empty (sub)expression",
        "\"can't happen\" -- you found a bug",
        "invalid argument to regex routine",
        "illegal byte sequence",
    };
    const char* text = kTexts[code >= 1 && code <= 17 ? code : 0];
    if (buf && size) {
        std::strncpy(buf, text, size - 1);
        buf[size - 1] = '\0';
    }
    return std::strlen(text) + 1;
}
WINAPK_GUEST_ABI void g_regfree(GuestRegex* preg) {
    if (!preg || preg->magic != kRegMagic) return;
    delete static_cast<CompiledRegex*>(preg->guts);
    preg->magic = 0;
    preg->guts = nullptr;
}

// ---- what popular apps import that nothing answered -----------------------------------------
// Each of these went to the loader's missing-function stub, which returns 0: a quotient of 0
// from div(), no processors from __sched_cpucount, a null string from ctime(), "success"
// from getrusage() over a struct nobody filled. Found by listing the imports of the hundred
// apps most installed in Israel against the shim's tables.

// div_t is two ints (one register); ldiv_t and lldiv_t two 64-bit values (rax:rdx).
struct GuestDiv { int quot, rem; };
struct GuestLDiv { int64_t quot, rem; };
WINAPK_GUEST_ABI GuestDiv g_div(int a, int b) { return {a / b, a % b}; }
WINAPK_GUEST_ABI GuestLDiv g_ldiv(int64_t a, int64_t b) { return {a / b, a % b}; }
WINAPK_GUEST_ABI int m_ilogbf(float x) { return ilogb_of(x); }

// asctime's fixed form, "Thu Jan  1 00:00:00 1970\n" (26 bytes with the NUL).
WINAPK_GUEST_ABI char* g_asctime_r(const GuestTm* g, char* buf) {
    static const char kDays[] = "SunMonTueWedThuFriSat", kMonths[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    if (!g || !buf || g->tm_wday < 0 || g->tm_wday > 6 || g->tm_mon < 0 || g->tm_mon > 11) {
        *guest_errno() = kEINVAL;
        return nullptr;
    }
    std::snprintf(buf, 26, "%.3s %.3s%3d %.2d:%.2d:%.2d %d\n", kDays + 3 * g->tm_wday, kMonths + 3 * g->tm_mon,
                  g->tm_mday, g->tm_hour, g->tm_min, g->tm_sec, 1900 + g->tm_year);
    return buf;
}
WINAPK_GUEST_ABI char* g_asctime(const GuestTm* g) {
    static thread_local char buf[26];
    return g_asctime_r(g, buf);
}
WINAPK_GUEST_ABI char* g_ctime_r(const int64_t* t, char* buf) {
    GuestTm tm;
    return g_localtime_r(t, &tm) ? g_asctime_r(&tm, buf) : nullptr;
}
WINAPK_GUEST_ABI char* g_ctime(const int64_t* t) {
    static thread_local char buf[26];
    return g_ctime_r(t, buf);
}

// getrusage and times: the process's (or the thread's) processor time, the peak working set
// as ru_maxrss (kilobytes) and the page faults; what Windows does not count stays 0.
struct GuestRusage {
    GuestTimeval ru_utime, ru_stime;
    int64_t ru_maxrss, ru_ixrss, ru_idrss, ru_isrss, ru_minflt, ru_majflt, ru_nswap, ru_inblock, ru_oublock,
        ru_msgsnd, ru_msgrcv, ru_nsignals, ru_nvcsw, ru_nivcsw;
};
static_assert(sizeof(GuestRusage) == 144, "struct rusage on LP64");
int64_t filetime_100ns(const FILETIME& f) { return (static_cast<int64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime; }
// Kernel and user time, in 100 ns, of the process (who 0, or -1 for its children: none) or the thread (1).
bool cpu_times(int who, int64_t* user, int64_t* kernel) {
    FILETIME created, exited, k{}, u{};
    if (who == -1) return *user = *kernel = 0, true;
    const BOOL ok = who == 1 ? GetThreadTimes(GetCurrentThread(), &created, &exited, &k, &u)
                             : GetProcessTimes(GetCurrentProcess(), &created, &exited, &k, &u);
    *user = filetime_100ns(u);
    *kernel = filetime_100ns(k);
    return ok != 0;
}
WINAPK_GUEST_ABI int g_getrusage(int who, GuestRusage* out) {
    if (who < -1 || who > 1) return *guest_errno() = kEINVAL, -1;
    if (!out) return *guest_errno() = kEFAULT, -1;
    std::memset(out, 0, sizeof *out);
    int64_t user = 0, kernel = 0;
    cpu_times(who, &user, &kernel);
    out->ru_utime = {user / 10000000, user % 10000000 / 10};
    out->ru_stime = {kernel / 10000000, kernel % 10000000 / 10};
    if (who != -1) {
        // psapi's PROCESS_MEMORY_COUNTERS, through the entry kernel32 has had since Windows 7.
        struct Counters {
            DWORD cb, PageFaultCount;
            SIZE_T PeakWorkingSetSize, WorkingSetSize, QuotaPeakPagedPoolUsage, QuotaPagedPoolUsage,
                QuotaPeakNonPagedPoolUsage, QuotaNonPagedPoolUsage, PagefileUsage, PeakPagefileUsage;
        } c{};
        using Fn = BOOL(WINAPI*)(HANDLE, Counters*, DWORD);
        static const Fn fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(
            GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "K32GetProcessMemoryInfo")));
        if (fn && fn(GetCurrentProcess(), &c, sizeof c)) {
            out->ru_maxrss = static_cast<int64_t>(c.PeakWorkingSetSize / 1024);
            out->ru_minflt = c.PageFaultCount;
        }
    }
    return 0;
}
// times: clock ticks (sysconf(_SC_CLK_TCK) is 100) since an arbitrary point, and the four times in them.
struct GuestTms { int64_t tms_utime, tms_stime, tms_cutime, tms_cstime; };
WINAPK_GUEST_ABI int64_t g_times(GuestTms* out) {
    if (out) {
        int64_t user = 0, kernel = 0;
        cpu_times(0, &user, &kernel);
        *out = {user / 100000, kernel / 100000, 0, 0};
    }
    return static_cast<int64_t>(GetTickCount64() / 10);
}

// mallinfo: Bionic's struct of ten size_t, returned through a hidden pointer. The heap is the
// CRT's, which keeps no such totals: zeros, as a fresh heap reports.
struct GuestMallinfo { size_t arena, ordblks, smblks, hblks, hblkhd, usmblks, fsmblks, uordblks, fordblks, keepcost; };
WINAPK_GUEST_ABI GuestMallinfo g_mallinfo() { return {}; }

// The CPU sets of <sched.h>: __sched_cpucount is what CPU_COUNT() calls. Answered 0 it said
// "no processors", and thread pools sized by it had no thread.
WINAPK_GUEST_ABI int g_sched_cpucount(size_t size, const uint64_t* set) {
    int n = 0;
    for (size_t i = 0; set && i < size / 8; ++i) n += __builtin_popcountll(set[i]);
    return n;
}
// Pinning threads is tuning: accepted, and the scheduler keeps its own counsel.
WINAPK_GUEST_ABI int g_sched_setaffinity(int, size_t, const void*) { return 0; }
// SCHED_OTHER's time slice, as Linux's scheduler has it on an idle machine.
WINAPK_GUEST_ABI int g_sched_rr_get_interval(int, GuestTimespec* slice) {
    *slice = {0, 4000000};
    return 0;
}
WINAPK_GUEST_ABI int g_sched_getcpu() { return static_cast<int>(GetCurrentProcessorNumber()); }
WINAPK_GUEST_ABI int g_sched_getparam(int, int* param) {
    if (!param) return *guest_errno() = kEINVAL, -1;
    *param = 0;  // sched_priority of SCHED_OTHER
    return 0;
}

// The process's name, as an app process has it.
const char kProgname[] = "app_process64";
const char* g_progname_var = kProgname;  // __progname
WINAPK_GUEST_ABI const char* g_getprogname() { return g_progname_var; }
// setprogname as Bionic's: the name's last path component, kept by reference.
WINAPK_GUEST_ABI void g_setprogname(const char* name) {
    const char* slash = std::strrchr(name, '/');
    g_progname_var = slash ? slash + 1 : name;
}
// getloadavg: Bionic scales sysinfo's loads; Windows keeps no load average, so sysinfo's are 0.
WINAPK_GUEST_ABI int g_getloadavg(double* averages, int n) {
    if (n < 0) return -1;
    if (n > 3) n = 3;
    for (int i = 0; i < n; ++i) averages[i] = 0.0;
    return n;
}

// Signal names: sys_signame[SIGSEGV] is "segv", sys_siglist and strsignal give the description.
const char* kSigNames[65] = {
    nullptr, "hup", "int", "quit", "ill", "trap", "abrt", "bus", "fpe", "kill", "usr1", "segv", "usr2", "pipe",
    "alrm", "term", "stkflt", "chld", "cont", "stop", "tstp", "ttin", "ttou", "urg", "xcpu", "xfsz", "vtalrm",
    "prof", "winch", "io", "pwr", "sys"};
const char* kSigList[65] = {
    nullptr, "Hangup", "Interrupt", "Quit", "Illegal instruction", "Trap", "Aborted", "Bus error",
    "Floating point exception", "Killed", "User signal 1", "Segmentation fault", "User signal 2", "Broken pipe",
    "Alarm clock", "Terminated", "Stack fault", "Child exited", "Continue", "Stopped (signal)", "Stopped",
    "Stopped (tty input)", "Stopped (tty output)", "Urgent I/O condition", "CPU time limit exceeded",
    "File size limit exceeded", "Virtual timer expired", "Profiling timer expired", "Window size changed",
    "I/O possible", "Power failure", "Bad system call"};
WINAPK_GUEST_ABI int g_sigrtmin();
// Bionic's strsignal: a real-time signal is numbered from __libc_current_sigrtmin(), and one below
// it (Bionic's own reserved ones) is unknown like any other.
WINAPK_GUEST_ABI char* g_strsignal(int sig) {
    static thread_local char buf[40];
    if (sig >= 1 && sig < 32) return const_cast<char*>(kSigList[sig]);
    const bool real_time = sig >= g_sigrtmin() && sig <= 64;
    std::snprintf(buf, sizeof buf, real_time ? "Real-time signal %d" : "Unknown signal %d",
                  real_time ? sig - g_sigrtmin() : sig);
    return buf;
}

// __system_property_foreach: every property, as the prop_info __system_property_find hands out.
// The entries are copied out first: a callback may read or set properties, which takes the lock.
using PropForeach = void(WINAPK_GUEST_ABI*)(const void*, void*);
WINAPK_GUEST_ABI int g_property_foreach(PropForeach cb, void* cookie) {
    std::vector<const void*> all;
    {
        std::lock_guard<std::mutex> hold(g_props_lock);
        for (const auto& e : props()) all.push_back(&e);
    }
    for (const void* e : all) cb(e, cookie);
    return 0;
}
WINAPK_GUEST_ABI const void* g_property_find_nth(unsigned) { return nullptr; }  // as Android 8 and later answer

// Calls with no meaning for one app process on Windows, which Android lets an app make: owners,
// sessions and process groups are the app's own already, niceness is tuning. Named here so that
// the log does not report each as a function nobody implemented.
WINAPK_GUEST_ABI int g_ok0() { return 0; }
// ptrace: what an app gets on a device, where nothing may trace an app and an app traces nothing.
//   - PTRACE_TRACEME: the kernel (ptrace_traceme) answers EPERM when the process is traced already, and
//     otherwise asks the security module whether the *parent* may trace it (security_ptrace_traceme;
//     SELinux checks the parent's domain for process:ptrace on the caller's). An app's parent is the
//     zygote, and AOSP's policy forbids every domain but crash_dump (and llkd on debug builds) to ptrace
//     an app (system/sepolicy public/app.te: neverallow { domain -appdomain -crash_dump ... }
//     appdomain:process ptrace, a CTS-checked rule), so the call fails with EACCES and changes nothing:
//     every call does. Anti-debugging code reads EPERM as "a debugger holds me"; EACCES is a refusal.
//     (0, as before, was a device that let the zygote trace its apps. ptrace(2): "EPERM ... the process is
//     already being traced", which a TRACEME that succeeded would make true of every later one.)
//   - PTRACE_ATTACH, PTRACE_SEIZE: EPERM for this process's own threads (the kernel refuses its own thread
//     group) and for any other live process (no permission on Windows' side), ESRCH for none.
//   - Anything else asks for a tracee this process does not have: ESRCH, as the kernel's
//     ptrace_check_attach answers.
WINAPK_GUEST_ABI glong g_ptrace(int request, int pid, void*, void*) {
    constexpr int kTraceme = 0, kAttach = 16, kSeize = 0x4206;
    if (request == kTraceme) return *guest_errno() = kEACCES, -1;
    if (request == kAttach || request == kSeize) {
        if (pid <= 0) return *guest_errno() = kESRCH, -1;
        const DWORD id = static_cast<DWORD>(pid);
        if (id == GetCurrentProcessId()) return *guest_errno() = kEPERM, -1;
        if (HANDLE t = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, id)) {
            CloseHandle(t);
            return *guest_errno() = kEPERM, -1;
        }
        if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id)) {
            CloseHandle(p);
            return *guest_errno() = kEPERM, -1;
        }
        return *guest_errno() = (GetLastError() == ERROR_ACCESS_DENIED ? kEPERM : kESRCH), -1;
    }
    return *guest_errno() = kESRCH, -1;
}
WINAPK_GUEST_ABI int g_setsid() { return static_cast<int>(GetCurrentProcessId()); }
// The app's process leads its own group and session, as setsid above made it; Win.apk keeps no
// other process's.
WINAPK_GUEST_ABI int g_getpgid(int pid) {
    if (pid != 0 && static_cast<DWORD>(pid) != GetCurrentProcessId()) return *guest_errno() = kESRCH, -1;
    return static_cast<int>(GetCurrentProcessId());
}
WINAPK_GUEST_ABI int g_getpgrp() { return g_getpgid(0); }
// uname's domain name, "(none)" on a phone.
WINAPK_GUEST_ABI int g_getdomainname(char* name, size_t size) {
    static const char kNone[] = "(none)";
    if (size < sizeof(kNone)) return *guest_errno() = kEINVAL, -1;
    std::memcpy(name, kNone, sizeof(kNone));
    return 0;
}
// System V semaphores and message queues: ENOSYS, as shared memory above.
WINAPK_GUEST_ABI int64_t g_sysv_ipc() {
    static std::atomic<bool> said{false};
    say_once(said, "semget()/msgget()", "System V IPC does not exist on Android; the call fails with ENOSYS");
    return *guest_errno() = kENOSYS, -1;
}
// What a kernel older than the call answers, and its callers fall back on: pidfd_open (5.3) and
// close_range (5.9), whose descriptors here are the host's own as well.
WINAPK_GUEST_ABI int g_newer_kernel() { return *guest_errno() = kENOSYS, -1; }
// adjtimex and clock_adjtime read the clock's state (modes 0): a clock in step, TIME_OK. Changing it
// is root's.
WINAPK_GUEST_ABI int g_adjtimex(void* tx) {
    if (!tx) return *guest_errno() = kEFAULT, -1;
    if (*static_cast<uint32_t*>(tx) != 0) return *guest_errno() = kEPERM, -1;
    std::memset(tx, 0, 208);  // struct timex
    return 0;
}
WINAPK_GUEST_ABI int g_clock_adjtime(int clock, void* tx) {
    if (clock != 0) return *guest_errno() = kEINVAL, -1;
    return g_adjtimex(tx);
}
// capget: an app holds no capability. Version 3's two 12-byte sets when the header asks for it.
WINAPK_GUEST_ABI int g_capget(uint32_t* header, uint32_t* data) {
    if (!header) return *guest_errno() = kEFAULT, -1;
    if (header[1] != 0 && header[1] != GetCurrentProcessId()) return *guest_errno() = kESRCH, -1;
    const bool v3 = header[0] == 0x20080522u, v1 = header[0] == 0x19980330u, v2 = header[0] == 0x20071026u;
    if (!v1 && !v2 && !v3) {  // the kernel names the version it prefers
        header[0] = 0x20080522u;
        return *guest_errno() = kEINVAL, -1;
    }
    if (data) std::memset(data, 0, (v1 ? 1 : 2) * 12);
    return 0;
}
// personality: PER_LINUX (0), which is also the answer to "what is it" (0xffffffff).
WINAPK_GUEST_ABI int g_personality(unsigned long persona) {
    if (persona != 0 && persona != 0xffffffffu) return *guest_errno() = kEINVAL, -1;
    return 0;
}
// process_vm_readv and writev on the app's own process: memory copied between the two lists.
struct GuestIovec {
    char* base;
    size_t len;
};
int64_t process_vm_copy(int pid, const GuestIovec* to, glong to_count, const GuestIovec* from, glong from_count) {
    if (static_cast<DWORD>(pid) != GetCurrentProcessId()) return *guest_errno() = kESRCH, -1;
    int64_t copied = 0;
    size_t used = 0;  // of to[t]
    glong t = 0;
    for (glong f = 0; f < from_count; ++f) {
        for (size_t done = 0; done < from[f].len;) {
            while (t < to_count && used == to[t].len) ++t, used = 0;
            if (t == to_count) return copied;
            const size_t n = std::min(from[f].len - done, to[t].len - used);
            std::memcpy(to[t].base + used, from[f].base + done, n);
            done += n, used += n, copied += static_cast<int64_t>(n);
        }
    }
    return copied;
}
WINAPK_GUEST_ABI int64_t g_process_vm_readv(int pid, const GuestIovec* local, glong local_count,
                                            const GuestIovec* remote, glong remote_count, gulong) {
    return process_vm_copy(pid, local, local_count, remote, remote_count);
}
WINAPK_GUEST_ABI int64_t g_process_vm_writev(int pid, const GuestIovec* local, glong local_count,
                                             const GuestIovec* remote, glong remote_count, gulong) {
    return process_vm_copy(pid, remote, remote_count, local, local_count);
}
// ctermid: the controlling terminal's name, whether or not there is one.
WINAPK_GUEST_ABI char* g_ctermid(char* buf) {
    static char own[16];
    return std::strcpy(buf ? buf : own, "/dev/tty");
}
// CPU_ALLOC and CPU_FREE: a set of `count` CPUs, in 64-bit words.
WINAPK_GUEST_ABI void* g_sched_cpualloc(size_t count) { return std::malloc(((count + 63) / 64) * 8); }
WINAPK_GUEST_ABI void g_sched_cpufree(void* set) { std::free(set); }
WINAPK_GUEST_ABI void g_void0() {}
WINAPK_GUEST_ABI void g_android_set_abort_message(const char* message) { set_abort_message(message); }
// The real-time signals an app may use: Bionic keeps the first nine for itself (32 to 40, AOSP 14's
// reserved_signals.h; signal.cpp's apply_libc_mask).
WINAPK_GUEST_ABI int g_sigrtmin() { return 41; }
WINAPK_GUEST_ABI int g_sigrtmax() { return 64; }
// mincore: whether each page of the range is in memory. Linux answers from the page tables: a page is
// resident when it is in RAM, whether or not the process touched it lately. Windows' nearest answer is
// the working set (QueryWorkingSetEx's Valid bit: the page is mapped in RAM for this process now); a
// page trimmed from the working set but still in the standby list reads 0 here where Linux would say 1,
// and a page only reserved, or committed and never touched, reads 0 as an untouched anonymous page does.
// EINVAL for an address off a page, ENOMEM when any page of the range is not mapped, as Linux.
struct WorkingSetEx {
    void* address;
    ULONG_PTR attributes;  // bit 0: Valid
};
WINAPK_GUEST_ABI int g_mincore(void* addr, size_t len, unsigned char* vec) {
    const auto lo = reinterpret_cast<uintptr_t>(addr);
    if (lo & 4095) return *guest_errno() = kEINVAL, -1;
    if (len > UINTPTR_MAX - lo - 4095) return *guest_errno() = kENOMEM, -1;
    const uintptr_t hi = (lo + len + 4095) & ~uintptr_t{4095};
    for (uintptr_t p = lo; p < hi;) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(reinterpret_cast<void*>(p), &mbi, sizeof mbi) || mbi.State == MEM_FREE) {
            return *guest_errno() = kENOMEM, -1;
        }
        p = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    if (!vec) return *guest_errno() = kEFAULT, -1;
    using QueryEx = BOOL(WINAPI*)(HANDLE, void*, DWORD);
    static const auto query = reinterpret_cast<QueryEx>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "K32QueryWorkingSetEx")));
    constexpr size_t kBatch = 512;
    WorkingSetEx batch[kBatch];
    for (uintptr_t p = lo; p < hi;) {
        const size_t n = std::min<size_t>(kBatch, (hi - p) / 4096);
        for (size_t i = 0; i < n; ++i) batch[i] = {reinterpret_cast<void*>(p + i * 4096), 0};
        const bool known = query && query(GetCurrentProcess(), batch, static_cast<DWORD>(n * sizeof(WorkingSetEx)));
        for (size_t i = 0; i < n; ++i) {
            unsigned char resident = 0;
            if (known) {
                resident = batch[i].attributes & 1;
            } else {  // no working-set query (old Wine): committed pages count as resident
                MEMORY_BASIC_INFORMATION mbi;
                resident = VirtualQuery(batch[i].address, &mbi, sizeof mbi) && mbi.State == MEM_COMMIT;
            }
            vec[(p - lo) / 4096 + i] = resident;
        }
        p += n * 4096;
    }
    return 0;
}


// ---- <utmp.h>: Android keeps no utmp file; Bionic's functions do nothing, and so do these ------
WINAPK_GUEST_ABI void* g_getutent() { return nullptr; }
WINAPK_GUEST_ABI void* g_pututline(const void*) { return nullptr; }
WINAPK_GUEST_ABI int g_utmpname(const char*) { return -1; }
// getlogin: the name of the user the process runs as, as Bionic takes it from getpwuid.
WINAPK_GUEST_ABI char* g_getlogin() {
    GuestPasswd* pw = g_getpwuid(g_getuid());
    return pw ? pw->pw_name : nullptr;
}
WINAPK_GUEST_ABI int g_getlogin_r(char* buf, size_t size) {
    const char* name = g_getlogin();
    if (!name) return 6;  // ENXIO
    if (std::strlen(name) + 1 > size) return kERANGE;
    std::strcpy(buf, name);
    return 0;
}
// ---- <termios.h>'s speed and raw-mode functions, which only edit the struct ---------------------
// Linux's termios: four 32-bit flag words, the line discipline byte, then c_cc.
struct GuestTermios {
    uint32_t c_iflag, c_oflag, c_cflag, c_lflag;
    unsigned char c_line;
    unsigned char c_cc[19];
};
constexpr uint32_t kCbaud = 0x100f;
WINAPK_GUEST_ABI uint32_t g_cfgetspeed(const GuestTermios* t) { return t->c_cflag & kCbaud; }
WINAPK_GUEST_ABI int g_cfsetspeed(GuestTermios* t, uint32_t speed) {
    if (speed & ~kCbaud) return *guest_errno() = kEINVAL, -1;
    t->c_cflag = (t->c_cflag & ~kCbaud) | speed;
    return 0;
}
WINAPK_GUEST_ABI void g_cfmakeraw(GuestTermios* t) {
    t->c_iflag &= ~(0x1u | 0x2u | 0x8u | 0x20u | 0x40u | 0x80u | 0x100u | 0x400u);  // IGNBRK ... IXON
    t->c_oflag &= ~0x1u;                                                            // OPOST
    t->c_lflag &= ~(0x8u | 0x40u | 0x2u | 0x1u | 0x8000u);                          // ECHO ECHONL ICANON ISIG IEXTEN
    t->c_cflag &= ~(0x30u | 0x100u);                                                // CSIZE PARENB
    t->c_cflag |= 0x30u;                                                            // CS8
    t->c_cc[6] = 1;                                                                 // VMIN
    t->c_cc[5] = 0;                                                                 // VTIME
}

const ShimSymbol kSymbols[] = {
    WINAPK_SHIM("div", g_div),
    WINAPK_SHIM("ldiv", g_ldiv),
    WINAPK_SHIM("lldiv", g_ldiv),
    WINAPK_SHIM("ilogbf", m_ilogbf),
    WINAPK_SHIM("asctime", g_asctime),
    WINAPK_SHIM("asctime_r", g_asctime_r),
    WINAPK_SHIM("ctime", g_ctime),
    WINAPK_SHIM("ctime_r", g_ctime_r),
    WINAPK_SHIM("getrusage", g_getrusage),
    WINAPK_SHIM("times", g_times),
    WINAPK_SHIM("mallinfo", g_mallinfo),
    WINAPK_SHIM("__sched_cpucount", g_sched_cpucount),
    WINAPK_SHIM("sched_setaffinity", g_sched_setaffinity),
    WINAPK_SHIM("sched_getcpu", g_sched_getcpu),
    WINAPK_SHIM("sched_getparam", g_sched_getparam),
    WINAPK_SHIM("sched_rr_get_interval", g_sched_rr_get_interval),
    WINAPK_SHIM("__progname", g_progname_var),
    WINAPK_SHIM("getprogname", g_getprogname),
    WINAPK_SHIM("setprogname", g_setprogname),
    WINAPK_SHIM("getloadavg", g_getloadavg),
    WINAPK_SHIM("sys_signame", kSigNames),
    WINAPK_SHIM("sys_siglist", kSigList),
    WINAPK_SHIM("strsignal", g_strsignal),
    WINAPK_SHIM("__system_property_foreach", g_property_foreach),
    WINAPK_SHIM("__system_property_find_nth", g_property_find_nth),
    WINAPK_SHIM("ptrace", g_ptrace),
    WINAPK_SHIM("setsid", g_setsid),
    WINAPK_SHIM("getpgid", g_getpgid),
    WINAPK_SHIM("getsid", g_getpgid),
    WINAPK_SHIM("getpgrp", g_getpgrp),
    WINAPK_SHIM("getdomainname", g_getdomainname),
    WINAPK_SHIM("setdomainname", g_root_only),
    WINAPK_SHIM("semget", g_sysv_ipc),
    WINAPK_SHIM("semctl", g_sysv_ipc),
    WINAPK_SHIM("semop", g_sysv_ipc),
    WINAPK_SHIM("semtimedop", g_sysv_ipc),
    WINAPK_SHIM("msgget", g_sysv_ipc),
    WINAPK_SHIM("msgctl", g_sysv_ipc),
    WINAPK_SHIM("msgsnd", g_sysv_ipc),
    WINAPK_SHIM("msgrcv", g_sysv_ipc),
    WINAPK_SHIM("pidfd_open", g_newer_kernel),
    WINAPK_SHIM("pidfd_getfd", g_newer_kernel),
    WINAPK_SHIM("pidfd_send_signal", g_newer_kernel),
    WINAPK_SHIM("close_range", g_newer_kernel),
    WINAPK_SHIM("capget", g_capget),
    WINAPK_SHIM("capset", g_root_only),
    WINAPK_SHIM("personality", g_personality),
    WINAPK_SHIM("process_vm_readv", g_process_vm_readv),
    WINAPK_SHIM("process_vm_writev", g_process_vm_writev),
    WINAPK_SHIM("ctermid", g_ctermid),
    WINAPK_SHIM("__sched_cpualloc", g_sched_cpualloc),
    WINAPK_SHIM("__sched_cpufree", g_sched_cpufree),
    WINAPK_SHIM("res_init", g_ok0),
    WINAPK_SHIM("quotactl", g_root_only),
    WINAPK_SHIM("adjtimex", g_adjtimex),
    WINAPK_SHIM("clock_adjtime", g_clock_adjtime),
    WINAPK_SHIM("setpgid", g_ok0),
    WINAPK_SHIM("killpg", g_ok0),
    WINAPK_SHIM("nice", g_ok0),
    WINAPK_SHIM("setuid", g_ok0),
    WINAPK_SHIM("setgid", g_ok0),
    WINAPK_SHIM("posix_fadvise", g_ok0),
    WINAPK_SHIM("posix_fadvise64", g_ok0),
    WINAPK_SHIM("posix_madvise", g_ok0),
    WINAPK_SHIM("__register_atfork", g_ok0),  // no fork here (fork fails), so no handler ever runs
    WINAPK_SHIM("mincore", g_mincore),
    WINAPK_SHIM("__libc_current_sigrtmin", g_sigrtmin),
    WINAPK_SHIM("__libc_current_sigrtmax", g_sigrtmax),
    WINAPK_SHIM("android_set_abort_message", g_android_set_abort_message),
    WINAPK_SHIM("tsearch", g_tsearch),
    WINAPK_SHIM("hcreate", g_hcreate),
    WINAPK_SHIM("hdestroy", g_hdestroy),
    WINAPK_SHIM("hsearch", g_hsearch),
    WINAPK_SHIM("hcreate_r", g_hcreate_r),
    WINAPK_SHIM("hdestroy_r", g_hdestroy_r),
    WINAPK_SHIM("hsearch_r", g_hsearch_r),
    WINAPK_SHIM("tfind", g_tfind),
    WINAPK_SHIM("tdelete", g_tdelete),
    WINAPK_SHIM("twalk", g_twalk),
    WINAPK_SHIM("tdestroy", g_tdestroy),
    WINAPK_SHIM("sched_getscheduler", g_sched_getscheduler),
    WINAPK_SHIM("sched_setscheduler", g_sched_setscheduler),
    WINAPK_SHIM("sched_setparam", g_sched_setparam),
    WINAPK_SHIM("sched_get_priority_min", g_sched_get_priority_min),
    WINAPK_SHIM("sched_get_priority_max", g_sched_get_priority_max),
    WINAPK_SHIM("getpwuid_r", g_getpwuid_r),
    WINAPK_SHIM("getpwnam_r", g_getpwnam_r),
    WINAPK_SHIM("getgrnam_r", g_getgrnam_r),
    WINAPK_SHIM("getgrgid_r", g_getgrgid_r),
    WINAPK_SHIM("getpwnam", g_getpwnam),
    WINAPK_SHIM("getgrnam", g_getgrnam),
    WINAPK_SHIM("getgrgid", g_getgrgid),
    WINAPK_SHIM("getpwent", g_getpwent),
    WINAPK_SHIM("setpwent", g_setpwent),
    WINAPK_SHIM("endpwent", g_setpwent),
    WINAPK_SHIM("getgrent", g_getgrent),
    WINAPK_SHIM("setgrent", g_setgrent),
    WINAPK_SHIM("endgrent", g_setgrent),
    WINAPK_SHIM("getgrouplist", g_getgrouplist),
    WINAPK_SHIM("getpwuid", g_getpwuid),
    WINAPK_SHIM("getlogin", g_getlogin),
    WINAPK_SHIM("getlogin_r", g_getlogin_r),
    WINAPK_SHIM("getutent", g_getutent),
    WINAPK_SHIM("pututline", g_pututline),
    WINAPK_SHIM("utmpname", g_utmpname),
    WINAPK_SHIM("setutent", g_void0),
    WINAPK_SHIM("endutent", g_void0),
    WINAPK_SHIM("cfgetispeed", g_cfgetspeed),
    WINAPK_SHIM("cfgetospeed", g_cfgetspeed),
    WINAPK_SHIM("cfsetispeed", g_cfsetspeed),
    WINAPK_SHIM("cfsetospeed", g_cfsetspeed),
    WINAPK_SHIM("cfsetspeed", g_cfsetspeed),
    WINAPK_SHIM("cfmakeraw", g_cfmakeraw),
    WINAPK_SHIM("clock_gettime", g_clock_gettime_call),
    WINAPK_SHIM("timespec_get", g_timespec_get),
    WINAPK_SHIM("clock_getres", g_clock_getres),
    WINAPK_SHIM("gettimeofday", g_gettimeofday_call),
    WINAPK_SHIM("time", g_time),
    WINAPK_SHIM("difftime", g_difftime),
    WINAPK_SHIM("clock", g_clock),
    WINAPK_SHIM("nanosleep", g_nanosleep),
    WINAPK_SHIM("thrd_sleep", g_thrd_sleep),
    WINAPK_SHIM("clock_nanosleep", g_clock_nanosleep),
    WINAPK_SHIM("usleep", g_usleep),
    WINAPK_SHIM("sleep", g_sleep),
    WINAPK_SHIM("gmtime_r", g_gmtime_r),
    WINAPK_SHIM("localtime_r", g_localtime_r),
    WINAPK_SHIM("gmtime", g_gmtime),
    WINAPK_SHIM("localtime", g_localtime),
    WINAPK_SHIM("mktime", g_mktime),
    WINAPK_SHIM("timelocal", g_mktime),
    WINAPK_SHIM("timegm", g_timegm),
    WINAPK_SHIM("strftime", g_strftime),
    WINAPK_SHIM("tzset", g_tzset),
    WINAPK_SHIM("mmap", g_mmap),
    WINAPK_SHIM("mmap64", g_mmap),
    WINAPK_SHIM("munmap", g_munmap),
    WINAPK_SHIM("mprotect", g_mprotect),
    WINAPK_SHIM("madvise", g_madvise),
    WINAPK_SHIM("msync", g_msync),
    WINAPK_SHIM("mlock", g_mlock),
    WINAPK_SHIM("munlock", g_munlock),
    WINAPK_SHIM("mlock2", g_mlock2),
    WINAPK_SHIM("mlockall", g_mlockall),
    WINAPK_SHIM("munlockall", g_munlockall),
    WINAPK_SHIM("__system_property_get", g_property_get),
    WINAPK_SHIM("__system_property_find", g_property_find),
    WINAPK_SHIM("__system_property_read", g_property_read),
    WINAPK_SHIM("__system_property_read_callback", g_property_read_callback),
    WINAPK_SHIM("__system_property_set", g_property_set),
    WINAPK_SHIM("__system_property_area_serial", g_property_area_serial),
    WINAPK_SHIM("__system_property_serial", g_property_serial),
    WINAPK_SHIM("__system_property_wait", g_property_wait),
    WINAPK_SHIM("__system_property_wait_any", g_property_wait_any),
    WINAPK_SHIM("android_get_device_api_level", g_get_device_api_level),
    WINAPK_SHIM("android_get_application_target_sdk_version", g_get_application_target_sdk_version),
    WINAPK_SHIM("syscall", g_syscall),
    WINAPK_SHIM("strftime_l", g_strftime),
    WINAPK_SHIM("wcsftime", g_wcsftime),
    WINAPK_SHIM("wcsftime_l", g_wcsftime),
    WINAPK_SHIM("strptime", g_strptime),
    WINAPK_SHIM("strptime_l", g_strptime),
    {"timezone", &g_timezone},
    {"daylight", &g_daylight},
    {"tzname", g_tzname},
    {"in6addr_any", g_in6addr_any},
    {"in6addr_loopback", g_in6addr_loopback},
    WINAPK_SHIM("getenv", g_getenv),
    {"environ", &g_environ},
    WINAPK_SHIM("secure_getenv", g_getenv),
    WINAPK_SHIM("setenv", g_setenv),
    WINAPK_SHIM("unsetenv", g_unsetenv),
    WINAPK_SHIM("putenv", g_putenv),
    WINAPK_SHIM("clearenv", g_clearenv),
    WINAPK_SHIM("getpid", g_getpid),
    WINAPK_SHIM("getppid", g_getppid),
    WINAPK_SHIM("getuid", g_getuid),
    WINAPK_SHIM("geteuid", g_getuid),
    WINAPK_SHIM("getgid", g_getuid),
    WINAPK_SHIM("getegid", g_getuid),
    WINAPK_SHIM("kill", g_kill),
    WINAPK_SHIM("tgkill", g_tgkill),
    WINAPK_SHIM("tkill", g_tkill),
    WINAPK_SHIM("fork", g_fork),
    WINAPK_SHIM("vfork", g_fork),
    WINAPK_SHIM("clone", g_clone),
    WINAPK_SHIM("mremap", g_mremap),
    WINAPK_SHIM("shmget", g_sysv_shm),
    WINAPK_SHIM("shmat", g_sysv_shm),
    WINAPK_SHIM("shmdt", g_sysv_shm),
    WINAPK_SHIM("shmctl", g_sysv_shm),
    WINAPK_SHIM("chroot", g_root_only),
    WINAPK_SHIM("mount", g_root_only),
    WINAPK_SHIM("umount", g_root_only),
    WINAPK_SHIM("umount2", g_root_only),
    WINAPK_SHIM("unshare", g_root_only),
    WINAPK_SHIM("setns", g_root_only),
    WINAPK_SHIM("reboot", g_root_only),
    WINAPK_SHIM("swapon", g_root_only),
    WINAPK_SHIM("swapoff", g_root_only),
    WINAPK_SHIM("settimeofday", g_root_only),
    WINAPK_SHIM("clock_settime", g_clock_settime),
    WINAPK_SHIM("clock_getcpuclockid", g_clock_getcpuclockid),
    WINAPK_SHIM("sethostname", g_root_only),
    WINAPK_SHIM("getxattr", g_no_xattr),
    WINAPK_SHIM("lgetxattr", g_no_xattr),
    WINAPK_SHIM("fgetxattr", g_no_xattr),
    WINAPK_SHIM("setxattr", g_no_xattr),
    WINAPK_SHIM("lsetxattr", g_no_xattr),
    WINAPK_SHIM("fsetxattr", g_no_xattr),
    WINAPK_SHIM("listxattr", g_no_xattr),
    WINAPK_SHIM("llistxattr", g_no_xattr),
    WINAPK_SHIM("flistxattr", g_no_xattr),
    WINAPK_SHIM("removexattr", g_no_xattr),
    WINAPK_SHIM("lremovexattr", g_no_xattr),
    WINAPK_SHIM("fremovexattr", g_no_xattr),
    WINAPK_SHIM("sysinfo", g_sysinfo),
    WINAPK_SHIM("regcomp", g_regcomp),
    WINAPK_SHIM("regexec", g_regexec),
    WINAPK_SHIM("regerror", g_regerror),
    WINAPK_SHIM("regfree", g_regfree),
    WINAPK_SHIM("sched_getaffinity", g_sched_getaffinity),
    WINAPK_SHIM("ATrace_isEnabled", g_atrace_is_enabled),
    WINAPK_SHIM("ATrace_beginSection", g_atrace_begin_section),
    WINAPK_SHIM("ATrace_endSection", g_atrace_end_section),
    WINAPK_SHIM("ATrace_beginAsyncSection", g_atrace_async_section),
    WINAPK_SHIM("ATrace_endAsyncSection", g_atrace_async_section),
    WINAPK_SHIM("ATrace_setCounter", g_atrace_set_counter),
    WINAPK_SHIM("getrlimit", g_getrlimit),
    WINAPK_SHIM("getrlimit64", g_getrlimit),
    WINAPK_SHIM("setrlimit", g_setrlimit),
    WINAPK_SHIM("setrlimit64", g_setrlimit),
    WINAPK_SHIM("prlimit", g_prlimit),
    WINAPK_SHIM("prlimit64", g_prlimit),
    WINAPK_SHIM("sysconf", g_sysconf),
    WINAPK_SHIM("getpagesize", g_getpagesize),
    WINAPK_SHIM("get_nprocs", g_get_nprocs),
    WINAPK_SHIM("get_nprocs_conf", g_get_nprocs),
    WINAPK_SHIM("get_phys_pages", g_get_phys_pages),
    WINAPK_SHIM("get_avphys_pages", g_get_avphys_pages),
    WINAPK_SHIM("uname", g_uname),
    WINAPK_SHIM("getauxval", g_getauxval),
    {"__stack_chk_guard", &g_stack_chk_guard},
    {"__fe_dfl_env", &g_fe_dfl_env},
    WINAPK_SHIM("fetestexcept", g_fetestexcept),
    WINAPK_SHIM("feclearexcept", g_feclearexcept),
    WINAPK_SHIM("feraiseexcept", g_feraiseexcept),
    WINAPK_SHIM("fegetexceptflag", g_fegetexceptflag),
    WINAPK_SHIM("fesetexceptflag", g_fesetexceptflag),
    WINAPK_SHIM("fegetround", g_fegetround),
    WINAPK_SHIM("fesetround", g_fesetround),
    WINAPK_SHIM("fegetenv", g_fegetenv),
    WINAPK_SHIM("fesetenv", g_fesetenv),
    WINAPK_SHIM("feholdexcept", g_feholdexcept),
    WINAPK_SHIM("feupdateenv", g_feupdateenv),
    WINAPK_SHIM("fegetexcept", g_fegetexcept),
    WINAPK_SHIM("feenableexcept", g_feenableexcept),
    WINAPK_SHIM("fedisableexcept", g_fedisableexcept),
    WINAPK_SHIM("arc4random", g_arc4random),
    WINAPK_SHIM("arc4random_buf", g_arc4random_buf),
    WINAPK_SHIM("arc4random_uniform", g_arc4random_uniform),
    WINAPK_SHIM("getrandom", g_getrandom),
    WINAPK_SHIM("getentropy", g_getentropy),
    WINAPK_SHIM("srand", g_srand),
    WINAPK_SHIM("rand", g_rand),
    WINAPK_SHIM("srandom", g_srandom),
    WINAPK_SHIM("random", g_random),
    WINAPK_SHIM("initstate", g_initstate),
    WINAPK_SHIM("setstate", g_setstate),
    WINAPK_SHIM("drand48", g_drand48),
    WINAPK_SHIM("erand48", g_erand48),
    WINAPK_SHIM("lrand48", g_lrand48),
    WINAPK_SHIM("nrand48", g_nrand48),
    WINAPK_SHIM("mrand48", g_mrand48),
    WINAPK_SHIM("jrand48", g_jrand48),
    WINAPK_SHIM("srand48", g_srand48),
    WINAPK_SHIM("seed48", g_seed48),
    WINAPK_SHIM("lcong48", g_lcong48),
    WINAPK_SHIM("getopt", g_getopt),
    WINAPK_SHIM("getopt_long", g_getopt_long),
    WINAPK_SHIM("getopt_long_only", g_getopt_long_only),
    WINAPK_SHIM("optarg", optarg),
    WINAPK_SHIM("optind", optind),
    WINAPK_SHIM("opterr", opterr),
    WINAPK_SHIM("optopt", optopt),
    WINAPK_SHIM("optreset", __mingw_optreset),
    WINAPK_SHIM("exit", g_exit),
    WINAPK_SHIM("_exit", g__exit),
    WINAPK_SHIM("__libc_init", g___libc_init),
    WINAPK_SHIM("_Exit", g__exit),
    WINAPK_SHIM("atexit", g_atexit),
    M(sqrt), M(cbrt), M(sin), M(cos), M(tan), M(asin), M(acos), M(atan), M(sinh), M(cosh), M(tanh), M(asinh),
    M(acosh), M(atanh), M(exp), M(exp2), M(expm1), M(log), M(log2), M(log10), M(log1p), M(fabs), M(floor),
    M(ceil), M(round), M(trunc), M(rint), M(nearbyint), M(erf), M(erfc), M(tgamma), M(lgamma), M(logb),
    M(pow), M(atan2), M(fmod), M(hypot), M(fmin), M(fmax), M(copysign), M(remainder), M(fdim), M(nextafter),
    M(ldexp), M(scalbn), M(frexp), M(modf), M(fma), M(lround), M(lrint), M(sincos), M(nan), M(isinf), M(isnan),
    WINAPK_SHIM("llround", m_llround),
    WINAPK_SHIM("llrint", m_llrint),
    WINAPK_SHIM("llroundf", m_llroundf),
    WINAPK_SHIM("llrintf", m_llrintf),
    WINAPK_SHIM("lroundl", m_lroundl),
    WINAPK_SHIM("powl", m_powl),
    WINAPK_SHIM("fmodl", m_fmodl),
    WINAPK_SHIM("atan2l", m_atan2l),
    WINAPK_SHIM("sqrtl", m_sqrtl),
    WINAPK_SHIM("expl", m_expl),
    WINAPK_SHIM("exp2l", m_exp2l),
    WINAPK_SHIM("logl", m_logl),
    WINAPK_SHIM("log2l", m_log2l),
    WINAPK_SHIM("log10l", m_log10l),
    WINAPK_SHIM("sinl", m_sinl),
    WINAPK_SHIM("cosl", m_cosl),
    WINAPK_SHIM("tanl", m_tanl),
    WINAPK_SHIM("atanl", m_atanl),
    WINAPK_SHIM("floorl", m_floorl),
    WINAPK_SHIM("ceill", m_ceill),
    WINAPK_SHIM("truncl", m_truncl),
    WINAPK_SHIM("roundl", m_roundl),
    WINAPK_SHIM("fabsl", m_fabsl),
    WINAPK_SHIM("ldexpl", m_ldexpl),
    WINAPK_SHIM("llroundl", m_llroundl),
    WINAPK_SHIM("lrintl", m_lrintl),
    WINAPK_SHIM("llrintl", m_llrintl),
    WINAPK_SHIM("ilogb", m_ilogb),
    WINAPK_SHIM("cacos", c_cacos),
    WINAPK_SHIM("cacosf", c_cacosf),
    WINAPK_SHIM("cacosl", c_cacosl),
    WINAPK_SHIM("casin", c_casin),
    WINAPK_SHIM("casinf", c_casinf),
    WINAPK_SHIM("casinl", c_casinl),
    WINAPK_SHIM("catan", c_catan),
    WINAPK_SHIM("catanf", c_catanf),
    WINAPK_SHIM("catanl", c_catanl),
    WINAPK_SHIM("cacosh", c_cacosh),
    WINAPK_SHIM("cacoshf", c_cacoshf),
    WINAPK_SHIM("cacoshl", c_cacoshl),
    WINAPK_SHIM("casinh", c_casinh),
    WINAPK_SHIM("casinhf", c_casinhf),
    WINAPK_SHIM("casinhl", c_casinhl),
    WINAPK_SHIM("catanh", c_catanh),
    WINAPK_SHIM("catanhf", c_catanhf),
    WINAPK_SHIM("catanhl", c_catanhl),
    WINAPK_SHIM("ccos", c_ccos),
    WINAPK_SHIM("ccosf", c_ccosf),
    WINAPK_SHIM("ccosl", c_ccosl),
    WINAPK_SHIM("csin", c_csin),
    WINAPK_SHIM("csinf", c_csinf),
    WINAPK_SHIM("csinl", c_csinl),
    WINAPK_SHIM("ctan", c_ctan),
    WINAPK_SHIM("ctanf", c_ctanf),
    WINAPK_SHIM("ctanl", c_ctanl),
    WINAPK_SHIM("ccosh", c_ccosh),
    WINAPK_SHIM("ccoshf", c_ccoshf),
    WINAPK_SHIM("ccoshl", c_ccoshl),
    WINAPK_SHIM("csinh", c_csinh),
    WINAPK_SHIM("csinhf", c_csinhf),
    WINAPK_SHIM("csinhl", c_csinhl),
    WINAPK_SHIM("ctanh", c_ctanh),
    WINAPK_SHIM("ctanhf", c_ctanhf),
    WINAPK_SHIM("ctanhl", c_ctanhl),
    WINAPK_SHIM("cexp", c_cexp),
    WINAPK_SHIM("cexpf", c_cexpf),
    WINAPK_SHIM("cexpl", c_cexpl),
    WINAPK_SHIM("clog", c_clog),
    WINAPK_SHIM("clogf", c_clogf),
    WINAPK_SHIM("clogl", c_clogl),
    WINAPK_SHIM("csqrt", c_csqrt),
    WINAPK_SHIM("csqrtf", c_csqrtf),
    WINAPK_SHIM("csqrtl", c_csqrtl),
    WINAPK_SHIM("cproj", c_cproj),
    WINAPK_SHIM("cprojf", c_cprojf),
    WINAPK_SHIM("cprojl", c_cprojl),
    WINAPK_SHIM("cpow", c_cpow),
    WINAPK_SHIM("cpowf", c_cpowf),
    WINAPK_SHIM("cpowl", c_cpowl),
    WINAPK_SHIM("cabs", c_cabs),
    WINAPK_SHIM("cabsf", c_cabsf),
    WINAPK_SHIM("cabsl", c_cabsl),
    WINAPK_SHIM("carg", c_carg),
    WINAPK_SHIM("cargf", c_cargf),
    WINAPK_SHIM("cargl", c_cargl),
    WINAPK_SHIM("fpclassifyl", m_fpclassifyl),
    WINAPK_SHIM("isfinitef", m_isfinitef),
    WINAPK_SHIM("isfinitel", m_isfinitel),
    WINAPK_SHIM("isinfl", m_isinfl),
    WINAPK_SHIM("isnanl", m_isnanl),
    WINAPK_SHIM("isnormalf", m_isnormalf),
    WINAPK_SHIM("isnormall", m_isnormall),
    WINAPK_SHIM("lgamma_r", m_lgamma_r),
    WINAPK_SHIM("lgammaf_r", m_lgammaf_r),
    {"signgam", &g_signgam},
    WINAPK_SHIM("gamma", m_gamma),
    WINAPK_SHIM("gammaf", m_gammaf),
    WINAPK_SHIM("j0", m_j0),
    WINAPK_SHIM("j1", m_j1),
    WINAPK_SHIM("jn", m_jn),
    WINAPK_SHIM("y0", m_y0),
    WINAPK_SHIM("y1", m_y1),
    WINAPK_SHIM("yn", m_yn),
    WINAPK_SHIM("j0f", m_j0f),
    WINAPK_SHIM("j1f", m_j1f),
    WINAPK_SHIM("jnf", m_jnf),
    WINAPK_SHIM("y0f", m_y0f),
    WINAPK_SHIM("y1f", m_y1f),
    WINAPK_SHIM("ynf", m_ynf),
    WINAPK_SHIM("remquo", m_remquo),
    WINAPK_SHIM("remquof", m_remquof),
    WINAPK_SHIM("scalbln", m_scalbln),
    WINAPK_SHIM("scalblnf", m_scalblnf),
    WINAPK_SHIM("scalb", m_scalb),
    WINAPK_SHIM("scalbf", m_scalbf),
    WINAPK_SHIM("significand", m_significand),
    WINAPK_SHIM("significandf", m_significandf),
    WINAPK_SHIM("nexttoward", m_nexttoward),
    WINAPK_SHIM("nexttowardf", m_nexttowardf),
    WINAPK_SHIM("acosl", m_acosl),
    WINAPK_SHIM("asinl", m_asinl),
    WINAPK_SHIM("acoshl", m_acoshl),
    WINAPK_SHIM("asinhl", m_asinhl),
    WINAPK_SHIM("atanhl", m_atanhl),
    WINAPK_SHIM("sinhl", m_sinhl),
    WINAPK_SHIM("coshl", m_coshl),
    WINAPK_SHIM("tanhl", m_tanhl),
    WINAPK_SHIM("cbrtl", m_cbrtl),
    WINAPK_SHIM("erfl", m_erfl),
    WINAPK_SHIM("erfcl", m_erfcl),
    WINAPK_SHIM("expm1l", m_expm1l),
    WINAPK_SHIM("log1pl", m_log1pl),
    WINAPK_SHIM("logbl", m_logbl),
    WINAPK_SHIM("nearbyintl", m_nearbyintl),
    WINAPK_SHIM("rintl", m_rintl),
    WINAPK_SHIM("tgammal", m_tgammal),
    WINAPK_SHIM("lgammal", m_lgammal),
    WINAPK_SHIM("fdiml", m_fdiml),
    WINAPK_SHIM("hypotl", m_hypotl),
    WINAPK_SHIM("remainderl", m_remainderl),
    WINAPK_SHIM("nanl", m_nanl),
    WINAPK_SHIM("fmaxl", m_fmaxl),
    WINAPK_SHIM("copysignl", m_copysignl),
    WINAPK_SHIM("fmal", m_fmal),
    WINAPK_SHIM("finitef", m_finitef),
    WINAPK_SHIM("creal", c_creal),
    WINAPK_SHIM("crealf", c_crealf),
    WINAPK_SHIM("creall", c_creall),
    WINAPK_SHIM("cimag", c_cimag),
    WINAPK_SHIM("cimagf", c_cimagf),
    WINAPK_SHIM("cimagl", c_cimagl),
    WINAPK_SHIM("conj", c_conj),
    WINAPK_SHIM("conjf", c_conjf),
    WINAPK_SHIM("conjl", c_conjl),
    WINAPK_SHIM("fminl", m_fminl),
    WINAPK_SHIM("nextafterl", m_nextafterl),
    WINAPK_SHIM("frexpl", m_frexpl),
    WINAPK_SHIM("modfl", m_modfl),
    WINAPK_SHIM("scalbnl", m_scalbnl),
    WINAPK_SHIM("scalblnl", m_scalblnl),
    WINAPK_SHIM("ilogbl", m_ilogbl),
    WINAPK_SHIM("significandl", m_significandl),
    WINAPK_SHIM("remquol", m_remquol),
    WINAPK_SHIM("sincosl", m_sincosl),
    WINAPK_SHIM("lgammal_r", m_lgammal_r),
    WINAPK_SHIM("__fpclassify", m_fpclassify),
    WINAPK_SHIM("__fpclassifyd", m_fpclassify),
    WINAPK_SHIM("__fpclassifyf", m_fpclassifyf),
    WINAPK_SHIM("__fpclassifyl", m_fpclassifyl),
    WINAPK_SHIM("__isfinitef", m_isfinitef),
    WINAPK_SHIM("__isfinitel", m_isfinitel),
    WINAPK_SHIM("__isinff", m_isinff),
    WINAPK_SHIM("__isinfl", m_isinfl),
    WINAPK_SHIM("__isnanf", m_isnanf),
    WINAPK_SHIM("__isnanl", m_isnanl),
    WINAPK_SHIM("__isnormal", m_isnormal),
    WINAPK_SHIM("__isnormalf", m_isnormalf),
    WINAPK_SHIM("__isnormall", m_isnormall),
    WINAPK_SHIM("__signbit", m_signbit),
    WINAPK_SHIM("__signbitf", m_signbitf),
    WINAPK_SHIM("__signbitl", m_signbitl),
    WINAPK_SHIM("drem", m_remainder),
    WINAPK_SHIM("dremf", m_remainderf),
    WINAPK_SHIM("gamma_r", m_lgamma_r),
    WINAPK_SHIM("gammaf_r", m_lgammaf_r),
    WINAPK_SHIM("nexttowardl", m_nextafterl),
    WINAPK_SHIM("finite", m_finite),
    WINAPK_SHIM("__isinf", m_isinf),
    WINAPK_SHIM("__isnan", m_isnan),
    WINAPK_SHIM("__isfinite", m_finite),
};

#undef M

}  // namespace

}  // namespace winapk::bionic

namespace winapk {

void property_set(const char* name, const char* value) {
    if (!name) return;
    std::lock_guard<std::mutex> hold(bionic::g_props_lock);
    if (value) bionic::props()[name] = value;
    else bionic::props().erase(name);
    ++bionic::prop_changes()[name];
    ++bionic::g_props_serial;
    bionic::g_props_changed.notify_all();
}

const char* bionic_getenv(const char* name) {
    if (!name) return nullptr;
    std::lock_guard<std::mutex> hold(bionic::g_env_lock);
    auto it = bionic::env().find(name);
    return it == bionic::env().end() ? nullptr : bionic::intern(it->second);
}

int bionic_setenv(const char* name, const char* value, int overwrite) {
    if (!name || !*name || std::strchr(name, '=') || !value) return -bionic::kEINVAL;
    std::lock_guard<std::mutex> hold(bionic::g_env_lock);
    auto& e = bionic::env();
    if (overwrite || e.find(name) == e.end()) {
        e[name] = value;
        bionic::rebuild_environ();
    }
    return 0;
}

int bionic_unsetenv(const char* name) {
    if (!name || !*name || std::strchr(name, '=')) return -bionic::kEINVAL;
    std::lock_guard<std::mutex> hold(bionic::g_env_lock);
    if (bionic::env().erase(name)) bionic::rebuild_environ();
    return 0;
}

void mini_bionic_program_mode(const std::vector<std::string>& env) {
    bionic::g_program_mode = true;
    for (const std::string& kv : env) {
        const size_t eq = kv.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        bionic_setenv(kv.substr(0, eq).c_str(), kv.substr(eq + 1).c_str(), 1);
    }
}

}  // namespace winapk

namespace winapk::bionic {
long double guest_quad_to_ld(GuestQuad q) { return quad_to_ld(q); }
void set_application_target_sdk(int version) { g_target_sdk = version; }

ShimTable misc_symbols() { return WINAPK_SHIM_TABLE(kSymbols); }

char** guest_environ() {
    std::lock_guard<std::mutex> hold(g_env_lock);
    return g_environ;
}

const char* program_name() { return g_progname_var; }

void say_once(std::atomic<bool>& said, const char* call, const char* what) {
    if (said.exchange(true)) return;
    std::fprintf(stderr, "[win.apk] %s: %s\n", call, what);
    std::fflush(stderr);
}
}  // namespace winapk::bionic

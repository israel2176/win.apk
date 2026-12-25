// time_zone.cpp -- <time.h>'s calendar: localtime, mktime, strftime and the zone they go by.
//
// The code is Bionic's own tzcode (third_party/tzcode) over Android's zone file, bin\aosp\tz\tzdata, which
// guest code finds at /apex/com.android.tzdata/etc/tz/tzdata too (paths.cpp): Go and cctz read it themselves.
// This file is what Bionic's tzcode/bionic.cpp is there: which zone is in effect, the TZ variable or the
// device's (persist.sys.timezone, here Windows' zone by its IANA name), and its data out of the file.
#include <windows.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "bionic_internal.h"
#include "winapk/mini_bionic.h"

extern "C" {
// tzcode's, named by private.h's time_tz build (tzcode_port.h). A GuestTm is its struct tm.
using winapk::bionic::GuestTm;
GuestTm* tz_localtime_r(const int64_t* t, GuestTm* out);
GuestTm* tz_gmtime_r(const int64_t* t, GuestTm* out);
int64_t tz_mktime(GuestTm* t);
int64_t tz_timegm(GuestTm* t);
size_t tz_strftime(char* s, size_t n, const char* format, const GuestTm* t);
char* tz_asctime_r(const GuestTm* t, char* s);
void tz_tzset(void);
void tzsetlcl(const char* name);
extern char* tz_tzname[2];
extern long tz_timezone;
extern int tz_daylight;

void tzset_unlocked(void);
int __bionic_open_tzdata(const char* name, int32_t* length);
int winapk_tz_read(void* to, size_t size);
}

namespace winapk::bionic {

glong g_timezone = 0;

namespace {

std::mutex g_lock;  // tzcode's state, and what follows
const unsigned char* g_zone = nullptr;  // the data __bionic_open_tzdata found, and its size
size_t g_zone_size = 0;

std::wstring exe_dir() {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return path.substr(0, path.find_last_of(L"\\/"));
}

uint32_t big_endian(const unsigned char* p) {
    return static_cast<uint32_t>(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

// The zone file, whole: a header (its version, where the index, the data and the end are), an index of
// 52-byte entries (a name of 40, where its data starts, its length, 0) and each zone's TZif data. Empty
// when it is not there or is not one.
const std::vector<unsigned char>& zone_file() {
    static const std::vector<unsigned char> file = [] {
        std::vector<unsigned char> all;
        if (FILE* f = _wfopen((tzdata_dir() + L"\\tzdata").c_str(), L"rb")) {
            unsigned char part[65536];
            for (size_t n; (n = std::fread(part, 1, sizeof part, f)) > 0;) all.insert(all.end(), part, part + n);
            std::fclose(f);
        }
        if (all.size() < 24 || std::memcmp(all.data(), "tzdata", 6) != 0 ||
            big_endian(&all[12]) > big_endian(&all[16]) || big_endian(&all[16]) > all.size()) {
            all.clear();
        }
        return all;
    }();
    return file;
}

std::string narrow(const wchar_t* s) {
    char out[128];
    return WideCharToMultiByte(CP_UTF8, 0, s, -1, out, sizeof out, nullptr, nullptr) > 0 ? out : "";
}

// Windows' zone as IANA names it, in the user's country (one Windows zone is several of IANA's), from
// Windows' ICU; "GMT+02:00" when the user turned daylight saving off, which no named zone has, or when there
// is no ICU (before Windows 10 1903).
std::string windows_zone() {
    DYNAMIC_TIME_ZONE_INFORMATION zone{};
    if (GetDynamicTimeZoneInformation(&zone) == TIME_ZONE_ID_INVALID) return "GMT";
    const bool fixed = zone.DynamicDaylightTimeDisabled;
    if (const HMODULE icu = fixed ? nullptr : LoadLibraryExW(L"icu.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        using IdForWindowsId = int32_t (*)(const wchar_t*, int32_t, const char*, wchar_t*, int32_t, int*);
        const auto id_of = reinterpret_cast<IdForWindowsId>(GetProcAddress(icu, "ucal_getTimeZoneIDForWindowsID"));
        wchar_t country[8] = L"", id[128] = L"";
        GetGeoInfoW(GetUserGeoID(GEOCLASS_NATION), GEO_ISO2, country, 8, 0);
        int error = 0;
        if (id_of && id_of(zone.TimeZoneKeyName, -1, narrow(country).c_str(), id, 128, &error) > 0 && error <= 0) {
            return narrow(id);
        }
    }
    const LONG east = -zone.Bias;
    char id[32];
    std::snprintf(id, sizeof id, "GMT%c%02ld:%02ld", east < 0 ? '-' : '+', std::labs(east) / 60, std::labs(east) % 60);
    return id;
}

// Windows' zone with its rules, as a POSIX TZ says them: for a Windows whose zone has no IANA name here
// though it has daylight saving time.
std::string posix_zone() {
    TIME_ZONE_INFORMATION zone{};
    if (GetTimeZoneInformation(&zone) == TIME_ZONE_ID_INVALID) return "GMT0";
    const auto offset = [](LONG bias) {
        char s[24];
        std::snprintf(s, sizeof s, "%s%ld:%02ld", bias < 0 ? "-" : "", std::labs(bias) / 60, std::labs(bias) % 60);
        return std::string(s);
    };
    const auto rule = [](const SYSTEMTIME& at) {
        char s[40];
        std::snprintf(s, sizeof s, ",M%d.%d.%d/%d:%02d", at.wMonth, at.wDay, at.wDayOfWeek, at.wHour, at.wMinute);
        return std::string(s);
    };
    std::string s = "STD" + offset(zone.Bias + zone.StandardBias);
    if (zone.DaylightDate.wMonth != 0 && zone.DaylightDate.wYear == 0) {
        s += "DST" + offset(zone.Bias + zone.DaylightBias) + rule(zone.DaylightDate) + rule(zone.StandardDate);
    }
    return s;
}

// Under the lock, after a call that may have changed the zone.
void publish_timezone() { g_timezone = tz_timezone; }

WINAPK_GUEST_ABI GuestTm* g_gmtime_r(const int64_t* t, GuestTm* out) {
    std::lock_guard<std::mutex> hold(g_lock);
    errno = 0;
    GuestTm* const r = tz_gmtime_r(t, out);
    if (!r) set_errno_from_crt(errno);
    return r;
}
WINAPK_GUEST_ABI GuestTm* g_gmtime(const int64_t* t) {
    static thread_local GuestTm tm;
    return g_gmtime_r(t, &tm);
}
WINAPK_GUEST_ABI GuestTm* g_localtime(const int64_t* t) {
    static thread_local GuestTm tm;
    return g_localtime_r(t, &tm);
}
WINAPK_GUEST_ABI int64_t g_mktime(GuestTm* t) {
    std::lock_guard<std::mutex> hold(g_lock);
    const int64_t r = tz_mktime(t);
    publish_timezone();
    if (r == -1) *guest_errno() = kEOVERFLOW;  // for a real -1 too, as Bionic
    return r;
}
WINAPK_GUEST_ABI int64_t g_timegm(GuestTm* t) {
    std::lock_guard<std::mutex> hold(g_lock);
    return tz_timegm(t);
}
WINAPK_GUEST_ABI char* g_asctime_r(const GuestTm* t, char* s) {
    std::lock_guard<std::mutex> hold(g_lock);
    errno = 0;
    char* const r = tz_asctime_r(t, s);
    if (!r) set_errno_from_crt(errno);
    return r;
}
WINAPK_GUEST_ABI char* g_asctime(const GuestTm* t) {
    static thread_local char s[74];  // the longest, a year of ten digits and out-of-range numbers
    return g_asctime_r(t, s);
}
WINAPK_GUEST_ABI char* g_ctime_r(const int64_t* t, char* s) {
    GuestTm tm;
    return g_localtime_r(t, &tm) ? g_asctime_r(&tm, s) : nullptr;
}
WINAPK_GUEST_ABI char* g_ctime(const int64_t* t) {
    static thread_local char s[74];
    return g_ctime_r(t, s);
}

}  // namespace

std::wstring tzdata_dir() { return exe_dir() + L"\\aosp\\tz"; }

const std::string& device_time_zone() {
    static const std::string zone = windows_zone();
    return zone;
}

WINAPK_GUEST_ABI GuestTm* g_localtime_r(const int64_t* t, GuestTm* out) {
    std::lock_guard<std::mutex> hold(g_lock);
    errno = 0;
    GuestTm* const r = tz_localtime_r(t, out);
    publish_timezone();
    if (!r) set_errno_from_crt(errno);
    return r;
}
WINAPK_GUEST_ABI size_t g_strftime(char* s, size_t n, const char* format, const GuestTm* t) {
    std::lock_guard<std::mutex> hold(g_lock);
    const size_t r = tz_strftime(s, n, format, t);
    publish_timezone();
    return r;
}
WINAPK_GUEST_ABI void g_tzset() {
    std::lock_guard<std::mutex> hold(g_lock);
    tz_tzset();
    publish_timezone();
}

ShimTable time_zone_symbols() {
    static const ShimSymbol kSymbols[] = {
        WINAPK_SHIM("gmtime", g_gmtime),       WINAPK_SHIM("gmtime_r", g_gmtime_r),
        WINAPK_SHIM("localtime", g_localtime), WINAPK_SHIM("localtime_r", g_localtime_r),
        WINAPK_SHIM("mktime", g_mktime),       WINAPK_SHIM("timelocal", g_mktime),
        WINAPK_SHIM("timegm", g_timegm),       WINAPK_SHIM("strftime", g_strftime),
        WINAPK_SHIM("strftime_l", g_strftime), WINAPK_SHIM("asctime", g_asctime),
        WINAPK_SHIM("asctime_r", g_asctime_r), WINAPK_SHIM("ctime", g_ctime),
        WINAPK_SHIM("ctime_r", g_ctime_r),     WINAPK_SHIM("tzset", g_tzset),
        {"timezone", &g_timezone},             {"daylight", &tz_daylight},
        {"tzname", tz_tzname},
    };
    return WINAPK_SHIM_TABLE(kSymbols);
}

}  // namespace winapk::bionic

using namespace winapk::bionic;

// As Bionic's: TZ, else the device's zone. Java's "GMT+2" is two hours east, POSIX' two hours west.
extern "C" void tzset_unlocked(void) {
    using GetEnv = const char*(WINAPK_GUEST_ABI*)(const char*);
    static const auto guest_getenv = reinterpret_cast<GetEnv>(winapk::mini_bionic_resolve("getenv"));
    if (const char* name = guest_getenv ? guest_getenv("TZ") : nullptr) return tzsetlcl(name);
    std::string zone = property_value("persist.sys.timezone");
    if (zone.size() > 3 && zone[3] == '+') {
        zone[3] = '-';
    } else if (zone.size() > 3 && zone[3] == '-') {
        zone[3] = '+';
    }
    static const std::string posix = posix_zone();
    const bool unnamed = zone.compare(0, 3, "GMT") == 0 && posix.find("DST") != std::string::npos;
    tzsetlcl(unnamed || zone_file().empty() ? posix.c_str() : zone.c_str());
}

extern "C" int __bionic_open_tzdata(const char* name, int32_t* length) {
    const std::vector<unsigned char>& file = zone_file();
    if (!file.empty()) {
        const size_t index = big_endian(&file[12]), data = big_endian(&file[16]);
        for (size_t at = index; at + 52 <= data; at += 52) {
            if (std::strncmp(reinterpret_cast<const char*>(&file[at]), name, 40) != 0) continue;
            const size_t start = data + big_endian(&file[at + 40]), size = big_endian(&file[at + 44]);
            if (start + size > file.size()) break;
            g_zone = file.data() + start;
            g_zone_size = size;
            *length = static_cast<int32_t>(size);
            return 0;
        }
    }
    errno = ENOENT;
    return -1;
}
extern "C" int winapk_tz_read(void* to, size_t size) {
    const size_t n = size < g_zone_size ? size : g_zone_size;
    std::memcpy(to, g_zone, n);
    return static_cast<int>(n);
}

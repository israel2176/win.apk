// tzcode_port.h -- Bionic's tzcode (third_party/tzcode, unmodified) on the host's C runtime.
//
// Included before each of its files (CMakeLists.txt). The C runtime has its own struct tm, localtime and
// tzname, so tzcode's are named tz_*, Bionic's struct tm its two more members, and the zone's data comes from
// time_zone.cpp, which also holds the lock its global state needs. A C long is 32 bits here: `timezone` is
// carried into Bionic's 64-bit one by time_zone.cpp.
#pragma once

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <limits.h>
#include <locale.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

struct bionic_tm {
    int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
    int64_t tm_gmtoff;
    const char* tm_zone;
};
#define tm bionic_tm

// tzcode's own way to be built beside another C library: every function and variable of its named tz_*.
#define time_tz __time64_t
#undef localtime_rz
#undef mktime_z
#undef time2posix_z
#undef posix2time_z
#undef timezone

// The zone's TZif data, as __bionic_open_tzdata leaves its descriptor at it: one at a time, under the lock.
int winapk_tz_read(void* to, size_t size);
#define read(fd, to, size) winapk_tz_read(to, size)
#define close(fd) 0
#define TEMP_FAILURE_RETRY(call) (call)
#define __BIONIC__ 1
#ifndef __LP64__
#define __LP64__ 1
#endif

// libc/Android.bp's flags for tzcode; THREAD_SAFE is time_zone.cpp's lock.
#define ALL_STATE 1
#define STD_INSPIRED 1
#define TM_GMTOFF tm_gmtoff
#define TM_ZONE tm_zone
#define TZDEFAULT NULL
#define TZDIR "/system/usr/share/zoneinfo"
#define HAVE_POSIX_DECLS 0
#define USG_COMPAT 2
#define HAVE_TZNAME 2
#define HAVE_STDBOOL_H 1
#define WILDABBR ""

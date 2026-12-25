# tzcode

The time zone code of Android 14's C library, unmodified: `asctime.c`, `localtime.c`, `strftime.c`, `private.h` and
`tzfile.h` from AOSP `platform/bionic`, tag `android-14.0.0_r1`, `libc/tzcode/` (IANA's tzcode with Android's
changes; public domain, `strftime.c` BSD, as their headers say). `src/bionic/tzcode_port.h`, included before
them, gives them what they expect of Bionic, and `src/bionic/time_zone.cpp` the zone and its data.

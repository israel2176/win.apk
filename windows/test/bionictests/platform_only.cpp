// Functions of the platform's libc that the NDK's libc.so does not export: a test that calls one fails here.
#include <stdio.h>
#include <stdlib.h>
extern "C" void android_set_application_target_sdk_version(int) { fputs("platform-only function\n", stderr); abort(); }
extern "C" void android_run_on_all_threads(bool (*)(void*), void*) { fputs("platform-only function\n", stderr); abort(); }

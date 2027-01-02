// probe.c -- the native half of the NDK symbols probe: every library of names.inc opened with dlopen and
// every name of it looked up with dlsym, as an app that loads a library late does. names.inc is made by
// build.sh from the NDK's own stub libraries: "<lib>.so", its names, 0, for each library.
#include <dlfcn.h>
#include <jni.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char* const kNames[] = {
#include "names.inc"
    0,
};

static char* g_text;
static size_t g_used, g_size;

static void line(const char* what, const char* lib, size_t lib_length, const char* name) {
    const size_t need = strlen(what) + lib_length + strlen(name) + 4;
    if (g_used + need > g_size) {
        g_size = (g_size + need) * 2;
        g_text = realloc(g_text, g_size);
    }
    g_used += (size_t)snprintf(g_text + g_used, g_size - g_used, "%s %.*s%s%s\n", what, (int)lib_length, lib,
                               *name ? " " : "", name);
}

JNIEXPORT jstring JNICALL Java_dev_winapk_ndksymbols_ProbeActivity_missing(JNIEnv* env, jclass cls) {
    (void)cls;
    long asked = 0;
    g_used = 0;
    for (const char* const* p = kNames; *p; ++p) {
        const char* lib = *p;
        void* handle = dlopen(lib, RTLD_NOW);
        if (!handle) line("NOLIB", lib, strlen(lib), "");
        for (++p; *p; ++p) {
            ++asked;
            if (handle && !dlsym(handle, *p)) line("MISSING", lib, strlen(lib) - 3, *p);  // the name without ".so"
        }
    }
    char count[32];
    snprintf(count, sizeof count, "%ld", asked);
    line("ASKED", count, strlen(count), "");
    return (*env)->NewStringUTF(env, g_text);
}

#include <jni.h>
#include <android/log.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define TAG "WINAPKPROBE"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)

// The protector's scan: start 0x9e77e, h = h*0x1003f + byte, over 21 bytes, match 0x12c87c2e.
// Walk UP (higher addresses) from this native frame into ART's generic-JNI trampoline frames,
// bounded to the mapping that contains our frame (the thread stack), so no fault.
static void scan_from(const char* tag, const uint8_t* base) {
    const uint32_t K = 0x1003f, START = 0x9e77e, TARGET = 0x12c87c2e;
    uintptr_t hi = (uintptr_t)base + 0x40000;
    FILE* f = fopen("/proc/self/maps", "r");
    char line[512];
    while (f && fgets(line, sizeof line, f)) {
        uintptr_t lo2 = 0, hi2 = 0;
        if (sscanf(line, "%zx-%zx", &lo2, &hi2) == 2 && (uintptr_t)base >= lo2 && (uintptr_t)base < hi2) { hi = hi2; break; }
    }
    if (f) fclose(f);
    size_t span = (uintptr_t)hi - (uintptr_t)base;
    int found = 0;
    for (size_t off = 0; off + 21 <= span; off++) {
        const uint8_t* p = base + off;
        uint32_t h = START;
        for (int i = 0; i < 21; i++) h = h * K + p[i];
        if (h == TARGET) {
            char hex[48] = {0}, as[22] = {0};
            for (int i = 0; i < 21; i++) { sprintf(hex + i * 2, "%02x", p[i]); as[i] = (p[i] >= 32 && p[i] < 127) ? p[i] : '.'; }
            LOGI("FOUND[%s] off=%zu addr=%p hex=%s ascii='%s'", tag, off, (void*)p, hex, as);
            if (++found >= 40) break;
        }
    }
    LOGI("DONE[%s] found=%d span=0x%zx base=%p", tag, found, span, (void*)base);
}

JNIEXPORT jlong JNICALL
Java_com_winapkprobe_MainActivity_e(JNIEnv* env, jclass clazz, jstring a, jint b, jlong c, jlongArray d) {
    volatile uint8_t anchor = 0;
    scan_from("jni", (const uint8_t*)&anchor);
    return 0;
}

// native_wake_locks.cpp -- com.macapk.loader.HostWakeLocks: the app's wake locks and keep-screen-on windows as this
// process's Windows power request, which `powercfg /requests` lists with the reason below. Windows drops it
// when the process ends.

#include <windows.h>

#include <mutex>

#include "host_natives.h"

namespace winapk::host {

namespace {

std::mutex g_lock;
HANDLE g_request = INVALID_HANDLE_VALUE;
bool g_display = false, g_system = false;

void require(POWER_REQUEST_TYPE type, bool on, bool& now) {
    if (on == now) return;
    if (on ? PowerSetRequest(g_request, type) : PowerClearRequest(g_request, type)) now = on;
}

void JNICALL Power_require(JNIEnv*, jclass, jboolean display, jboolean system) {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_request == INVALID_HANDLE_VALUE) {
        wchar_t reason[] = L"An Android app keeps the PC awake";
        REASON_CONTEXT context{};
        context.Version = POWER_REQUEST_CONTEXT_VERSION;
        context.Flags = POWER_REQUEST_CONTEXT_SIMPLE_STRING;
        context.Reason.SimpleReasonString = reason;
        g_request = PowerCreateRequest(&context);
        if (g_request == INVALID_HANDLE_VALUE) return;
    }
    require(PowerRequestDisplayRequired, display == JNI_TRUE, g_display);
    require(PowerRequestSystemRequired, system == JNI_TRUE, g_system);
}

constexpr const char* kCls = "com.macapk.loader.HostWakeLocks";
const HostMethod kMethods[] = {
    WINAPK_HOST_NATIVE(kCls, "nativeRequire", "(ZZ)V", Power_require),
};

}  // namespace

HostMethods native_wake_locks_methods() { return {kMethods, sizeof(kMethods) / sizeof(kMethods[0])}; }

}  // namespace winapk::host

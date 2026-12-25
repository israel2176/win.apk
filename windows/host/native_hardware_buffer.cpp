// native_hardware_buffer.cpp -- libandroid's AHardwareBuffer_fromHardwareBuffer and AHardwareBuffer_toHardwareBuffer
// (android/hardware_buffer_jni.h): android.hardware.HardwareBuffer and the AHardwareBuffer behind it
// (ndk_hardware_buffer.h). A buffer Java made has none until native code asks for it.

#include <cstring>

#include "host_natives.h"
#include "ndk_hardware_buffer.h"
#include "winapk/guest_abi.h"
#include "winapk/guest_jni.h"

namespace winapk::host {

namespace {

void JNICALL HB_release(JNIEnv*, jclass, jlong buffer) { hardware_buffer_release(reinterpret_cast<void*>(buffer)); }
jlong JNICALL HB_create(JNIEnv*, jclass, jint width, jint height, jint format, jint layers, jlong usage, jlong id) {
    const HardwareBufferDesc d{static_cast<uint32_t>(width),  static_cast<uint32_t>(height),
                               static_cast<uint32_t>(layers), static_cast<uint32_t>(format),
                               static_cast<uint64_t>(usage),  0, 0, 0};
    return reinterpret_cast<jlong>(hardware_buffer_create(d, static_cast<uint64_t>(id)));
}

const HostMethod kMethods[] = {
    WINAPK_HOST_NATIVE("android.hardware.HardwareBuffer", "nCreate", "(IIIIJJ)J", HB_create),
    WINAPK_HOST_NATIVE("android.hardware.HardwareBuffer", "nRelease", "(J)V", HB_release),
};

// The Java object's own reference, as on Android: the app acquires one to keep the buffer past it.
WINAPK_GUEST_ABI void* AHardwareBuffer_fromHardwareBuffer(JNIEnv* guest_env, jobject buffer) {
    JNIEnv* env = winapk::host_env_of(guest_env);
    if (!env || !buffer) return nullptr;
    jclass cls = env->GetObjectClass(buffer);
    jmethodID m = cls ? env->GetMethodID(cls, "macapkNativeObject", "()J") : nullptr;
    const jlong p = m ? env->CallLongMethod(buffer, m) : 0;
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (cls) env->DeleteLocalRef(cls);
    return reinterpret_cast<void*>(p);
}

WINAPK_GUEST_ABI jobject AHardwareBuffer_toHardwareBuffer(JNIEnv* guest_env, void* buffer) {
    JNIEnv* env = winapk::host_env_of(guest_env);
    HardwareBufferDesc d{};
    uint64_t id = 0;
    if (!env || !hardware_buffer_describe(buffer, &d, &id)) return nullptr;
    jclass cls = env->FindClass("android/hardware/HardwareBuffer");
    jmethodID make = cls ? env->GetStaticMethodID(cls, "macapkOfNative", "(JIIIIJJ)Landroid/hardware/HardwareBuffer;")
                         : nullptr;
    jobject out = nullptr;
    if (make) {
        hardware_buffer_acquire(buffer);  // the Java object's
        out = env->CallStaticObjectMethod(cls, make, reinterpret_cast<jlong>(buffer), static_cast<jint>(d.width),
                                          static_cast<jint>(d.height), static_cast<jint>(d.format),
                                          static_cast<jint>(d.layers), static_cast<jlong>(d.usage),
                                          static_cast<jlong>(id));
        if (!out) hardware_buffer_release(buffer);
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (cls) env->DeleteLocalRef(cls);
    return out;
}

}  // namespace

HostMethods native_hardware_buffer_methods() { return {kMethods, sizeof(kMethods) / sizeof(kMethods[0])}; }

void* native_hardware_buffer_resolve(const char* name) {
    if (std::strcmp(name, "AHardwareBuffer_fromHardwareBuffer") == 0) {
        return reinterpret_cast<void*>(&AHardwareBuffer_fromHardwareBuffer);
    }
    if (std::strcmp(name, "AHardwareBuffer_toHardwareBuffer") == 0) {
        return reinterpret_cast<void*>(&AHardwareBuffer_toHardwareBuffer);
    }
    return nullptr;
}

}  // namespace winapk::host

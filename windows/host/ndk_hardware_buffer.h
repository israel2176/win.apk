// ndk_hardware_buffer.h -- the NDK's AHardwareBuffer (libnativewindow, libandroid): a graphics buffer an app's native
// code allocates, writes through a pointer and draws from or into through an EGLImage.
//
// On a device gralloc allocates it in memory the GPU and the CPU both reach. Here it is a block of memory until EGL
// makes an image of it (eglCreateImageKHR with EGL_NATIVE_BUFFER_ANDROID); from then on it is a texture on the
// display, which every image of the buffer shares, and AHardwareBuffer_lock copies the texture into the memory and
// AHardwareBuffer_unlock the memory back into it. What an app sees is the same buffer on both sides.
//
// What a device has and this does not (AHardwareBuffer_isSupported says so before an app allocates one): buffers of
// several layers or mip levels, depth buffers the CPU reaches, YUV buffers the GPU samples. A buffer does not leave
// its process.

#pragma once

#include <EGL/egl.h>

#include <cstdint>

namespace winapk::host {

// android/hardware_buffer.h's AHardwareBuffer_Desc.
struct HardwareBufferDesc {
    uint32_t width, height, layers, format;
    uint64_t usage;
    uint32_t stride, rfu0;
    uint64_t rfu1;
};

// The guest-callable functions, by name; null for other names.
void* ndk_hardware_buffer_resolve(const char* name);

// AHardwareBuffer_fromHardwareBuffer and AHardwareBuffer_toHardwareBuffer (native_hardware_buffer.cpp).
void* native_hardware_buffer_resolve(const char* name);

// For the host's own use (native_hardware_buffer.cpp): a buffer with one reference, or null; one more, one less.
// `id` is AHardwareBuffer_getId's.
void* hardware_buffer_create(const HardwareBufferDesc& desc, uint64_t id);
void hardware_buffer_acquire(void* buffer);
void hardware_buffer_release(void* buffer);
bool hardware_buffer_describe(const void* buffer, HardwareBufferDesc* desc, uint64_t* id);

// An EGLImage of the buffer on `dpy`, which holds the buffer as Android's does; EGL_NO_IMAGE for what is no buffer
// or cannot be one. The calling thread's context is what it was afterwards.
EGLImage hardware_buffer_image(EGLDisplay dpy, void* buffer);
// The image is destroyed: the buffer goes if it was the last to hold it.
void hardware_buffer_image_destroyed(EGLImage image);

}  // namespace winapk::host

// hwui_host_api.h -- what the graphics DLL (AOSP's HWUI, windows/hwui_build) and winapk-runtime
// tell each other about the host window. C only: the host loads the DLL with LoadLibrary and finds
// these by name.
//
// The DLL composes the app's windows (Android's window layers) on the GPU, on HWUI's render thread
// with HWUI's own EGL context, into the host window (an ANGLE window surface on its HWND), as
// SurfaceFlinger composes layers into the display. The host says where in its client area the
// app's display goes and is told of every frame that reached the window.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

// Where the app's display (frame_w x frame_h px) is shown in the host window's client area.
typedef struct WinApkHwuiLayout {
    int client_w, client_h;  // the client area, px
    int x, y, w, h;          // the display's rectangle in it (top-left origin): scaled when w, h differ
    uint32_t background;     // 0xRRGGBB, under the display where no window covers it
} WinApkHwuiLayout;

typedef struct WinApkHwuiHost {
    uint32_t size;  // sizeof(WinApkHwuiHost)
    // The window to present into; NULL when there is none (headless).
    HWND (*window)(void);
    // Fills *out for a display of frame_w x frame_h px; 0 when nothing is shown (minimized).
    int (*layout)(int frame_w, int frame_h, WinApkHwuiLayout* out);
    // A composed frame was presented. Times in ns on one steady clock (QueryPerformanceCounter's):
    // the first window's frame start (its vsync), the compose's start, the swap's start and end.
    void (*presented)(int frame_w, int frame_h, int64_t start_ns, int64_t compose_ns, int64_t swap_ns,
                      int64_t end_ns);
    // Headless only: whether the host wants this frame's pixels (a frame file), and then the pixels
    // (0xAARRGGBB rows, top row first).
    int (*wants_pixels)(void);
    void (*pixels)(const uint32_t* argb, int w, int h);
    // The display's vsync, for the render thread's: its period, and the time of one (the same clock's ns).
    void (*vsync)(int64_t* period_ns, int64_t* phase_ns);
} WinApkHwuiHost;

// The host's callbacks; before the first window is shown. Any thread.
__declspec(dllexport) void winapk_hwui_attach(const WinApkHwuiHost* host);
// Compose again with what each window last posted (the host window was resized or exposed).
__declspec(dllexport) void winapk_hwui_recompose(void);
// A frame the host has as pixels (an app's native GL or video surface read back, a SurfaceView's
// canvas), shown under every window (0xAARRGGBB, top row first, stretched over the display); NULL
// drops it. Copied.
__declspec(dllexport) void winapk_hwui_host_layer(const uint32_t* argb, int w, int h);
// The same over every window (a setZOrderOnTop surface, a native window on top): 0xAARRGGBB with
// alpha 0 where nothing is, stretched over the display; NULL drops it.
__declspec(dllexport) void winapk_hwui_host_layer_above(const uint32_t* argb, int w, int h);
// A SurfaceView's frame as pixels (0xAARRGGBB, top row first, drawn opaque), at its own size; NULL drops the
// surface `key`. Copied. Shown where winapk_hwui_surface_places last put it.
__declspec(dllexport) void winapk_hwui_surface(int key, const uint32_t* argb, int w, int h);
// Where the surfaces are shown, in the display's px, bottom to top: over the host's layer under the windows,
// or (`above`) over every window. A surface not named is not shown.
typedef struct WinApkHwuiPlace {
    int key, x, y, w, h, above;
} WinApkHwuiPlace;
__declspec(dllexport) void winapk_hwui_surface_places(const WinApkHwuiPlace* places, int count);
// A frame that stays on the GPU, in place of the pixels above. `handles` are the Direct3D share handles
// of `count` (at most 3) textures of w x h px on another ANGLE display's device (EGL_ANGLE_surface_d3d_texture_2d_
// share_handle), their first row the bottom one, of the config with EGL_CONFIG_ID config_id: a
// stream's id, or 0 when this display cannot open them (another adapter, no share handles). Waits for
// the render thread.
__declspec(dllexport) int winapk_hwui_shared_open(void* const* handles, int count, int w, int h, int config_id);
// The producer is gone; a frame on show stays until another replaces it.
__declspec(dllexport) void winapk_hwui_shared_close(int id);
// A buffer the compositor neither shows nor still draws from (a queued one not shown yet, when there is
// no other); -1 for no such stream.
__declspec(dllexport) int winapk_hwui_shared_dequeue(int id);
// The bottom left w x h px of buffer `index` are the next frame, its drawing done on the GPU: shown
// under every window or over every window, opaque, stretched over the display, until the next one or a layer of pixels there.
__declspec(dllexport) void winapk_hwui_shared_queue(int id, int index, int w, int h, int above);
// The app's display in px, as the window manager last gave it (0 x 0 before).
__declspec(dllexport) void winapk_hwui_display_size(int* w, int* h);

// The NDK's libjnigraphics (glue/ndk_graphics.cpp). An AImageDecoder_* or AImageDecoder*Info_* function by name, AOSP's
// own, called System V as an app's native code calls it; NULL for another name.
__declspec(dllexport) void* winapk_hwui_image_decoder(const char* name);
// AImageDecoder_createFromBuffer on a copy of the bytes, which the decoder keeps: ANDROID_IMAGE_DECODER_*.
__declspec(dllexport) int winapk_hwui_image_decoder_from_copy(const void* bytes, size_t size, void** decoder);
// AndroidBitmap_compress: `info` an AndroidBitmapInfo, `write` given the encoded bytes; ANDROID_BITMAP_RESULT_*.
__declspec(dllexport) int winapk_hwui_bitmap_compress(const void* info, int32_t data_space, const void* pixels,
                                                      int32_t format, int32_t quality, void* context,
                                                      int (*write)(void* context, const void* bytes, size_t size));
// AndroidBitmap_getDataSpace of an android.graphics.Bitmap (`env` a JNIEnv*, `bitmap` a jobject): an ADataSpace.
__declspec(dllexport) int32_t winapk_hwui_bitmap_data_space(void* env, void* bitmap);

#ifdef __cplusplus
}
#endif

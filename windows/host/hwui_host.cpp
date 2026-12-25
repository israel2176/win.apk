// hwui_host.cpp -- see hwui_host.h.
#include "hwui_host.h"

#include <windows.h>

#include <atomic>
#include <cstdio>

#include "../hwui_build/glue/hwui_host_api.h"
#include "win32_window.h"

namespace winapk::host {

// native_cocoa.cpp: a composed frame was shown (counted, timed, the first one logged); headless,
// whether a frame file wants its pixels, and the pixels.
void hwui_frame_presented(int w, int h, int64_t start_ns, int64_t compose_ns, int64_t swap_ns, int64_t end_ns);
bool hwui_wants_frame_pixels();
void hwui_frame_pixels(const uint32_t* argb, int w, int h);
// win32_window.cpp: where the display goes in the window, and that a frame reached it.
int window_gpu_layout(int frame_w, int frame_h, WinApkHwuiLayout* out);

namespace {

using attach_t = void (*)(const WinApkHwuiHost*);
using recompose_t = void (*)();
using host_layer_t = void (*)(const uint32_t*, int, int);
using surface_t = void (*)(int, const uint32_t*, int, int);
using surface_places_t = void (*)(const WinApkHwuiPlace*, int);
using shared_open_t = int (*)(void* const*, int, int, int, int);
using shared_close_t = void (*)(int);
using shared_dequeue_t = int (*)(int);
using shared_queue_t = void (*)(int, int, int, int, int);
using refresh_t = void (*)(double);
using size_t_fn = void (*)(int*, int*);

std::atomic<bool> g_active{false};
recompose_t g_recompose = nullptr;
host_layer_t g_host_layer = nullptr;
host_layer_t g_host_layer_above = nullptr;
surface_t g_surface = nullptr;
surface_places_t g_surface_places = nullptr;
shared_open_t g_shared_open = nullptr;
shared_close_t g_shared_close = nullptr;
shared_dequeue_t g_shared_dequeue = nullptr;
shared_queue_t g_shared_queue = nullptr;
size_t_fn g_display_size = nullptr;

HWND host_window() { return window_running() ? static_cast<HWND>(window_handle()) : nullptr; }

int layout(int frame_w, int frame_h, WinApkHwuiLayout* out) { return window_gpu_layout(frame_w, frame_h, out); }

void presented(int w, int h, int64_t start_ns, int64_t compose_ns, int64_t swap_ns, int64_t end_ns) {
    hwui_frame_presented(w, h, start_ns, compose_ns, swap_ns, end_ns);
}

int wants_pixels() { return hwui_wants_frame_pixels() ? 1 : 0; }

void pixels(const uint32_t* argb, int w, int h) { hwui_frame_pixels(argb, w, h); }

const WinApkHwuiHost kHost = {sizeof(WinApkHwuiHost), host_window, layout, presented, wants_pixels, pixels};

}  // namespace

bool hwui_attach() {
    HMODULE dll = GetModuleHandleW(L"aosp-hwui.dll");
    auto attach = dll ? reinterpret_cast<attach_t>(GetProcAddress(dll, "winapk_hwui_attach")) : nullptr;
    g_recompose = dll ? reinterpret_cast<recompose_t>(GetProcAddress(dll, "winapk_hwui_recompose")) : nullptr;
    g_host_layer = dll ? reinterpret_cast<host_layer_t>(GetProcAddress(dll, "winapk_hwui_host_layer")) : nullptr;
    auto refresh = dll ? reinterpret_cast<refresh_t>(GetProcAddress(dll, "winapk_hwui_refresh_rate")) : nullptr;
    g_host_layer_above =
        dll ? reinterpret_cast<host_layer_t>(GetProcAddress(dll, "winapk_hwui_host_layer_above")) : nullptr;
    g_display_size = dll ? reinterpret_cast<size_t_fn>(GetProcAddress(dll, "winapk_hwui_display_size")) : nullptr;
    if (!attach || !g_recompose || !g_host_layer || !g_host_layer_above || !g_display_size) return false;
    g_shared_open = reinterpret_cast<shared_open_t>(GetProcAddress(dll, "winapk_hwui_shared_open"));
    g_shared_close = reinterpret_cast<shared_close_t>(GetProcAddress(dll, "winapk_hwui_shared_close"));
    g_shared_dequeue = reinterpret_cast<shared_dequeue_t>(GetProcAddress(dll, "winapk_hwui_shared_dequeue"));
    g_shared_queue = reinterpret_cast<shared_queue_t>(GetProcAddress(dll, "winapk_hwui_shared_queue"));
    g_surface = reinterpret_cast<surface_t>(GetProcAddress(dll, "winapk_hwui_surface"));
    g_surface_places = reinterpret_cast<surface_places_t>(GetProcAddress(dll, "winapk_hwui_surface_places"));
    if (!g_surface || !g_surface_places || !g_shared_close || !g_shared_dequeue || !g_shared_queue) return false;
    if (refresh) {
        DEVMODEW mode{};
        mode.dmSize = sizeof mode;
        if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1) {
            refresh(static_cast<double>(mode.dmDisplayFrequency));
        }
    }
    attach(&kHost);
    g_active = true;
    return true;
}

bool hwui_active() { return g_active.load(); }

void hwui_recompose() {
    if (g_active && g_recompose) g_recompose();
}

void hwui_host_layer(const uint32_t* argb, int w, int h) {
    if (g_active && g_host_layer) g_host_layer(argb, w, h);
}

void hwui_host_layer_above(const uint32_t* argb, int w, int h) {
    if (g_active && g_host_layer_above) g_host_layer_above(argb, w, h);
}

void hwui_surface(int key, const uint32_t* argb, int w, int h) {
    if (g_active) g_surface(key, argb, w, h);
}

void hwui_surface_places(const WinApkHwuiPlace* places, int count) {
    if (g_active) g_surface_places(places, count);
}

int hwui_shared_open(void* const* handles, int count, int w, int h, int config_id) {
    return g_active && g_shared_open ? g_shared_open(handles, count, w, h, config_id) : 0;
}

void hwui_shared_close(int id) {
    if (g_active) g_shared_close(id);
}

int hwui_shared_dequeue(int id) { return g_active ? g_shared_dequeue(id) : -1; }

void hwui_shared_queue(int id, int index, int w, int h, bool above) {
    if (g_active) g_shared_queue(id, index, w, h, above ? 1 : 0);
}

bool hwui_display_size(int* w, int* h) {
    *w = *h = 0;
    if (g_active && g_display_size) g_display_size(w, h);
    return *w > 0 && *h > 0;
}

}  // namespace winapk::host

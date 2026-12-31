// layers.cpp -- the app's windows as layers, and their compositor (Win.apk's SurfaceFlinger).
//
// Every Android window (AospWindows' window, its SurfaceControl and Surface) has a Layer here: an
// ANativeWindow HWUI renders into (ANativeWindow_fromSurface gives it to ThreadedRenderer) and,
// for a window that draws in software (an activity with hardwareAccelerated="false"), the pixels
// it posts from Surface.unlockCanvasAndPost. HWUI's EglManager makes each window's EGL surface a
// pbuffer of the window's size (createWindowSurface); when a window swaps, the compositor runs on
// the render thread, in HWUI's own EGL context: each layer, bottom to top, at its place in the
// display (Java's Compositor gives the order, the places and the dim behind a dialog), the pbuffer
// bound as a texture (eglBindTexImage) and drawn into the host window's EGL window surface, then
// one swap. Headless, the display is a pbuffer and is read back only when the host asks.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <android/native_window.h>
#include <apex/window.h>
#include <hwui/Bitmap.h>
#include <jni.h>
#include <log/log.h>
#include <renderthread/RenderThread.h>
#include <DeviceInfo.h>
#include <system/window.h>
#include <utils/Timers.h>
#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <cstdarg>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

#include "GrDirectContext.h"
#include "hwui_host_api.h"
#include "window_surface.h"

using android::uirenderer::renderthread::RenderThread;

namespace winapk::hwui {
extern std::atomic<void (*)(int64_t*, int64_t*)> g_host_vsync;  // choreographer.cpp
void attach_blob_cache(EGLDisplay display);  // blob_cache.cpp
}

namespace {

struct Layer;
void layer_unref(Layer* l);

// The process's memory now (Windows' counters, as Task Manager shows them), in the run's log.
void log_memory_now(const char* when) {
    PROCESS_MEMORY_COUNTERS_EX m{};
    m.cb = sizeof m;
    if (!K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m)) return;
    ALOGW("graphics memory, %s: working set %.1f MB, private %.1f MB", when, m.WorkingSetSize / 1048576.0,
          m.PrivateUsage / 1048576.0);
}
bool g_logged_first = false;

// Where the process's committed memory is, by owner, after a memory line: each module's image
// (its writable copies and data), each heap (Windows' own heaps, walked), the other private
// regions (the largest listed: a driver's or a runtime's own allocations), and mapped views.
// For telling the GPU driver's and ANGLE's floor from the graphics' own memory.
void log_memory_map(const char* when) {
    struct Region {
        uintptr_t base;
        size_t committed;
        DWORD protect;
    };
    std::map<uintptr_t, size_t> image;  // allocation base -> committed
    std::map<uintptr_t, Region> priv;   // allocation base -> committed private
    size_t mapped = 0, image_total = 0, priv_total = 0;
    MEMORY_BASIC_INFORMATION mbi;
    for (uintptr_t a = 0; VirtualQuery(reinterpret_cast<void*>(a), &mbi, sizeof mbi) == sizeof mbi;
         a = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize) {
        if (mbi.State != MEM_COMMIT) continue;
        const uintptr_t base = reinterpret_cast<uintptr_t>(mbi.AllocationBase);
        if (mbi.Type == MEM_IMAGE) {
            image[base] += mbi.RegionSize;
            image_total += mbi.RegionSize;
        } else if (mbi.Type == MEM_MAPPED) {
            mapped += mbi.RegionSize;
        } else {
            Region& r = priv[base];
            r.base = base;
            r.committed += mbi.RegionSize;
            r.protect = mbi.Protect;
            priv_total += mbi.RegionSize;
        }
        if (reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize < a) break;
    }
    // Heaps: their regions' allocation bases, and what is allocated in them.
    // GetProcessHeaps fills nothing when there are more than asked for: ask with room to spare.
    std::vector<HANDLE> heaps(GetProcessHeaps(0, nullptr) + 64);
    DWORD nheaps = GetProcessHeaps(static_cast<DWORD>(heaps.size()), heaps.data());
    if (nheaps > heaps.size()) nheaps = 0;
    size_t heap_committed = 0;
    std::vector<std::pair<size_t, std::string>> heap_lines;
    for (DWORD i = 0; i < nheaps; i++) {
        if (!HeapLock(heaps[i])) continue;
        PROCESS_HEAP_ENTRY e{};
        size_t busy = 0, committed = 0;
        while (HeapWalk(heaps[i], &e)) {
            if (e.wFlags & PROCESS_HEAP_REGION) {
                committed += e.Region.dwCommittedSize;
                auto it = priv.find(reinterpret_cast<uintptr_t>(e.lpData));
                if (it != priv.end()) it->second.protect = 0xFFFFFFFF;  // a heap's
            } else if (e.wFlags & PROCESS_HEAP_ENTRY_BUSY) {
                busy += e.cbData;
                if (e.cbData >= (1u << 20)) {  // a large block lives in its own region
                    MEMORY_BASIC_INFORMATION b;
                    if (VirtualQuery(e.lpData, &b, sizeof b) == sizeof b) {
                        auto it = priv.find(reinterpret_cast<uintptr_t>(b.AllocationBase));
                        if (it != priv.end()) {
                            it->second.protect = 0xFFFFFFFF;
                            committed += it->second.committed;
                        }
                    }
                }
            }
        }
        HeapUnlock(heaps[i]);
        heap_committed += committed;
        char line[160];
        std::snprintf(line, sizeof line, "heap %p: %.1f MB committed, %.1f MB in use", heaps[i],
                      committed / 1048576.0, busy / 1048576.0);
        heap_lines.emplace_back(committed, line);
    }
    std::vector<std::pair<size_t, std::string>> mods;
    for (const auto& [base, size] : image) {
        char name[MAX_PATH] = "?";
        GetModuleFileNameA(reinterpret_cast<HMODULE>(base), name, MAX_PATH);
        const char* leaf = std::strrchr(name, '\\');
        mods.emplace_back(size, leaf ? leaf + 1 : name);
    }
    std::sort(mods.rbegin(), mods.rend());
    std::sort(heap_lines.rbegin(), heap_lines.rend());
    std::vector<Region> other;
    size_t other_total = 0;
    for (const auto& [base, r] : priv) {
        if (r.protect == 0xFFFFFFFF) continue;
        other.push_back(r);
        other_total += r.committed;
    }
    std::sort(other.begin(), other.end(), [](const Region& x, const Region& y) { return x.committed > y.committed; });
    ALOGW("memory map, %s: committed private %.1f MB (heaps %.1f MB in %u, other private %.1f MB in %zu "
          "allocations), images %.1f MB, mapped %.1f MB", when, priv_total / 1048576.0, heap_committed / 1048576.0,
          static_cast<unsigned>(nheaps), other_total / 1048576.0, other.size(), image_total / 1048576.0,
          mapped / 1048576.0);
    std::string top;
    for (size_t i = 0; i < mods.size() && i < 12; i++) {
        char b[96];
        std::snprintf(b, sizeof b, "%s%s %.1f", i ? ", " : "", mods[i].second.c_str(), mods[i].first / 1048576.0);
        top += b;
    }
    ALOGW("memory map, %s: largest images (MB): %s", when, top.c_str());
    for (size_t i = 0; i < heap_lines.size() && i < 8; i++) ALOGW("memory map, %s: %s", when, heap_lines[i].second.c_str());
    top.clear();
    for (size_t i = 0; i < other.size() && i < 15; i++) {
        // The module whose code is nearest below the region says nothing; the size and protection do.
        char b[96];
        std::snprintf(b, sizeof b, "%s%.2f (0x%lx)", i ? ", " : "", other[i].committed / 1048576.0,
                      static_cast<unsigned long>(other[i].protect));
        top += b;
    }
    ALOGW("memory map, %s: largest other private regions (MB, protection): %s", when, top.c_str());
    // What is new since the last map (the regions allocated in between, by allocation base), and
    // what grew in the ones both have.
    static std::map<uintptr_t, size_t> last;
    static std::string last_when;
    if (!last_when.empty()) {
        size_t added = 0, grown = 0;
        std::vector<std::pair<size_t, uintptr_t>> fresh;
        for (const Region& r : other) {
            auto it = last.find(r.base);
            if (it == last.end()) {
                added += r.committed;
                fresh.emplace_back(r.committed, r.base);
            } else if (r.committed > it->second) {
                grown += r.committed - it->second;
            }
        }
        std::sort(fresh.rbegin(), fresh.rend());
        std::string list;
        for (size_t i = 0; i < fresh.size() && i < 15; i++) {
            char b[64];
            std::snprintf(b, sizeof b, "%s%.2f", i ? ", " : "", fresh[i].first / 1048576.0);
            list += b;
        }
        ALOGW("memory map, %s: other private new since \"%s\": %.1f MB in %zu regions (largest, MB: %s), grown "
              "%.1f MB", when, last_when.c_str(), added / 1048576.0, fresh.size(), list.c_str(), grown / 1048576.0);
    }
    last.clear();
    for (const Region& r : other) last[r.base] = r.committed;
    last_when = when;
    size_t buckets[4] = {};  // < 64 KB, < 1 MB, < 16 MB, more
    for (const Region& r : other) {
        buckets[r.committed < (64u << 10) ? 0 : r.committed < (1u << 20) ? 1 : r.committed < (16u << 20) ? 2 : 3] +=
            r.committed;
    }
    ALOGW("memory map, %s: other private by region size: under 64 KB %.1f MB, 64 KB-1 MB %.1f MB, 1-16 MB %.1f MB, "
          "over 16 MB %.1f MB", when, buckets[0] / 1048576.0, buckets[1] / 1048576.0, buckets[2] / 1048576.0,
          buckets[3] / 1048576.0);
}

// A window's layer. ANativeWindow first: HWUI holds it as one (sp<ANativeWindow>, refcounted
// through common.incRef/decRef).
struct Layer : ANativeWindow {
    std::atomic<int> refs{1};
    std::atomic<int> width{0}, height{0};  // the window's size, px (its SurfaceControl's)
    std::atomic<int32_t> dataspace{ADATASPACE_SRGB};  // a window's buffers are sRGB
    // Render thread only.
    EGLSurface pbuffer = EGL_NO_SURFACE;
    int pb_w = 0, pb_h = 0;
    bool kept = false;  // HWUI let the pbuffer go: the layer's own, its last frame, until the next or its end
    GLuint tex = 0;  // the pbuffer's texture name, bound with eglBindTexImage while drawn
    // A software frame (unlockCanvasAndPost), under sw_lock.
    std::mutex sw_lock;
    std::vector<uint32_t> sw_pixels;
    int sw_w = 0, sw_h = 0;
    bool sw_bgra = true;
    bool sw_dirty = false;
    GLuint sw_tex = 0;
    // Which of the two the window last posted (render thread reads, any thread writes).
    std::atomic<bool> software{false};
    std::atomic<bool> has_frame{false};
};

Layer* from(ANativeWindow* w) { return static_cast<Layer*>(w); }
Layer* from(const ANativeWindow* w) { return static_cast<Layer*>(const_cast<ANativeWindow*>(w)); }

void inc_ref(android_native_base_t* base) {
    from(reinterpret_cast<ANativeWindow*>(base))->refs.fetch_add(1);
}
void dec_ref(android_native_base_t* base) { layer_unref(from(reinterpret_cast<ANativeWindow*>(base))); }

int set_swap_interval(ANativeWindow*, int) { return 0; }

int query(const ANativeWindow* window, int what, int* value) {
    const Layer* l = from(window);
    switch (what) {
        case NATIVE_WINDOW_WIDTH:
        case NATIVE_WINDOW_DEFAULT_WIDTH:
            *value = l->width.load();
            return 0;
        case NATIVE_WINDOW_HEIGHT:
        case NATIVE_WINDOW_DEFAULT_HEIGHT:
            *value = l->height.load();
            return 0;
        case NATIVE_WINDOW_FORMAT:
            *value = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
            return 0;
        case NATIVE_WINDOW_MIN_UNDEQUEUED_BUFFERS:
            *value = 1;
            return 0;
        case NATIVE_WINDOW_QUEUES_TO_WINDOW_COMPOSER:
            *value = 1;
            return 0;
        case NATIVE_WINDOW_CONCRETE_TYPE:
            *value = NATIVE_WINDOW_SURFACE;
            return 0;
        case NATIVE_WINDOW_TRANSFORM_HINT:
        case NATIVE_WINDOW_CONSUMER_RUNNING_BEHIND:
        case NATIVE_WINDOW_CONSUMER_USAGE_BITS:
        case NATIVE_WINDOW_STICKY_TRANSFORM:
        case NATIVE_WINDOW_CONSUMER_IS_PROTECTED:
        case NATIVE_WINDOW_FRAME_TIMESTAMPS_SUPPORTS_PRESENT:
            *value = 0;
            return 0;
        case NATIVE_WINDOW_DEFAULT_DATASPACE:
        case NATIVE_WINDOW_DATASPACE:
            *value = l->dataspace.load();
            return 0;
        case NATIVE_WINDOW_BUFFER_AGE:
            *value = 0;  // every frame redrawn whole: the pbuffer's content is not kept
            return 0;
        case NATIVE_WINDOW_LAYER_COUNT:
            *value = 1;
            return 0;
        case NATIVE_WINDOW_IS_VALID:
            *value = 1;
            return 0;
        case NATIVE_WINDOW_MAX_BUFFER_COUNT:
            *value = 3;
            return 0;
    }
    return -EINVAL;
}

// Settings take effect or do not matter (no buffer queue behind); the getters, which write
// through their variadic arguments, are not supported.
int perform(ANativeWindow* window, int op, ...) {
    switch (op) {
        case NATIVE_WINDOW_SET_BUFFERS_DATASPACE: {
            va_list ap;
            va_start(ap, op);
            from(window)->dataspace = va_arg(ap, int);
            va_end(ap);
            return 0;
        }
        case NATIVE_WINDOW_GET_NEXT_FRAME_ID: {
            static std::atomic<uint64_t> next{1};
            va_list ap;
            va_start(ap, op);
            *va_arg(ap, uint64_t*) = next++;
            va_end(ap);
            return 0;
        }
        case NATIVE_WINDOW_GET_REFRESH_CYCLE_DURATION:
        case NATIVE_WINDOW_GET_COMPOSITOR_TIMING:
        case NATIVE_WINDOW_GET_FRAME_TIMESTAMPS:
        case NATIVE_WINDOW_GET_LAST_DEQUEUE_START:
        case NATIVE_WINDOW_GET_LAST_DEQUEUE_DURATION:
        case NATIVE_WINDOW_GET_LAST_QUEUE_DURATION:
        case NATIVE_WINDOW_LOCK:
        case NATIVE_WINDOW_UNLOCK_AND_POST:
            return -ENOSYS;
    }
    return 0;
}

int dequeue_buffer(ANativeWindow*, ANativeWindowBuffer**, int* fence) {
    if (fence) *fence = -1;
    return -ENOSYS;
}
int queue_buffer(ANativeWindow*, ANativeWindowBuffer*, int) { return -ENOSYS; }
int cancel_buffer(ANativeWindow*, ANativeWindowBuffer*, int) { return -ENOSYS; }

// Every live layer, for a pbuffer going away (windowSurfaceReleased).
std::mutex g_layers_lock;
std::vector<Layer*> g_layers;

Layer* layer_new(int w, int h) {
    auto* l = new Layer();
    {
        std::lock_guard<std::mutex> hold(g_layers_lock);
        g_layers.push_back(l);
    }
    l->common.incRef = inc_ref;
    l->common.decRef = dec_ref;
    l->setSwapInterval = set_swap_interval;
    l->query = query;
    l->perform = perform;
    l->dequeueBuffer = dequeue_buffer;
    l->queueBuffer = queue_buffer;
    l->cancelBuffer = cancel_buffer;
    const_cast<int&>(l->minSwapInterval) = 0;
    const_cast<int&>(l->maxSwapInterval) = 1;
    l->width = w;
    l->height = h;
    return l;
}

// The GL names a layer holds go with its last reference, on the render thread (the context's).
void layer_unref(Layer* l) {
    if (l->refs.fetch_sub(1) != 1) return;
    const GLuint tex = l->tex, sw = l->sw_tex;
    const EGLSurface kept = l->kept ? l->pbuffer : EGL_NO_SURFACE;
    {
        std::lock_guard<std::mutex> hold(g_layers_lock);
        g_layers.erase(std::remove(g_layers.begin(), g_layers.end(), l), g_layers.end());
    }
    delete l;
    if ((tex || sw || kept != EGL_NO_SURFACE) && RenderThread::hasInstance()) {
        RenderThread::getInstance().queue().post([tex, sw, kept] {
            if (kept != EGL_NO_SURFACE) eglDestroySurface(winapk::hwui::eglDisplay(), kept);
            if (tex) glDeleteTextures(1, &tex);
            if (sw) glDeleteTextures(1, &sw);
        });
    }
}

// --- the scene Java's Compositor sets: the layers bottom to top, where each goes ---

struct Placed {
    Layer* layer;
    float m[6];     // its pixels to the display's: x' = m0 x + m2 y + m4, y' = m1 x + m3 y + m5
    float alpha;
    float clip[4];  // the part of it that is drawn: left, top, right, bottom
    float past[4];  // how far its edge pixels go on past that, on each side (an activity's edge extension)

    bool still() const {
        return m[0] == 1 && m[1] == 0 && m[2] == 0 && m[3] == 1 && alpha == 1 && clip[0] <= 0 && clip[1] <= 0 &&
               clip[2] >= 1e6f && clip[3] >= 1e6f && past[0] + past[1] + past[2] + past[3] == 0;
    }
};

std::mutex g_scene_lock;
std::vector<Placed> g_scene;  // each holds a reference
int g_display_w = 0, g_display_h = 0;
int g_dim_at = 0;    // black of alpha g_dim over what is under this layer (FLAG_DIM_BEHIND)
float g_dim = 0;
// The surfaces under the windows are under this layer, their activity's window, and move with it.
int g_surfaces_at = 0;
Placed g_surfaces_move{nullptr, {1, 0, 0, 1, 0, 0}, 1, {0, 0, 1e9f, 1e9f}, {}};
bool g_clear_below = false;  // nothing under the windows is black, unless a surface shows through

// The host's frames: under every window (a SurfaceView's surface, a native GL view read back) and
// over them (a setZOrderOnTop surface, a native window on top), each stretched over the display.
struct HostLayer {
    std::vector<uint32_t> px;
    int w = 0, h = 0;
    bool dirty = false;
    GLuint tex = 0;  // made and drawn by the render thread
    int tex_w = 0, tex_h = 0;  // the size of its storage
    int shared = 0;  // a Shared's id: its frame, of w x h px, in place of px
};
std::mutex g_host_lock;
HostLayer g_host_below, g_host_above;
std::map<int, HostLayer> g_surfaces;  // the SurfaceViews' frames, by key
std::vector<WinApkHwuiPlace> g_surface_places;
std::vector<GLuint> g_surface_textures;  // of dropped surfaces and frames, for the render thread to delete

// A host layer that shows no pixels of its own any more (cleared, or its frames now come shared from the GPU)
// keeps none: a full frame in memory and another in a texture, for as long as the app ran, was what a
// game that went on to shared frames or a closed overlay left behind. While frames keep arriving the
// buffer and the texture stay, to be filled again. g_host_lock held.
void drop_pixels(HostLayer& l) {
    std::vector<uint32_t>().swap(l.px);  // clear() keeps the storage
    l.dirty = false;
    if (l.tex) g_surface_textures.push_back(l.tex);
    l.tex = 0;
}

// g_host_lock held.
bool surface_shown() {
    for (const WinApkHwuiPlace& p : g_surface_places) {
        if (g_surfaces.count(p.key)) return true;
    }
    return false;
}

// The app's GL frames on the GPU (hwui_host_api.h, winapk_hwui_shared_open): another device's
// textures, opened here as pbuffers. A queue of buffers as BufferQueue keeps them: the one on show, the
// one before it until the GPU has drawn its last compose, the newest queued, one being drawn into.
struct Shared {
    static constexpr int kMax = 3;
    int count = 0, w = 0, h = 0;
    EGLSurface pb[kMax] = {};
    GLuint tex = 0;
    int ready = -1, front = -1, retired = -1;
    int ready_w = 0, ready_h = 0, front_w = 0, front_h = 0;
    GLuint fence = 0;  // set after the last compose that drew `retired`
    bool closed = false;
};
std::map<int, Shared> g_shared;  // g_host_lock; the GL in it is the render thread's
int g_shared_next = 1;

const WinApkHwuiHost* g_host = nullptr;
std::atomic<bool> g_compose_pending{false};
std::atomic<int64_t> g_first_vsync{0};

EGLDisplay g_display = EGL_NO_DISPLAY;

// --- the compositor's GL, render thread only ---

struct Gl {
    bool ready = false;
    GLuint tex_prog = 0, color_prog = 0, move_prog = 0;
    GLint move_at = -1, move_ax = -1, move_ay = -1, move_part = -1, move_bottom = -1, move_alpha = -1;
    GLint tex_rect = -1, tex_flip = -1, tex_alpha = -1, tex_sampler = -1, tex_part = -1, tex_last = -1;
    GLint color_rect = -1, color_value = -1;
    EGLSurface screen = EGL_NO_SURFACE;
    bool interval_set = false;  // eglSwapInterval(0) on the screen surface
    bool flip_y = false;        // the screen surface is upside down (its first row is the top)
    HWND screen_hwnd = nullptr;
    int screen_w = 0, screen_h = 0;  // a headless pbuffer's size
    EGLConfig config = nullptr;
};
Gl g_gl;

GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        ALOGE("compositor shader: %s", log);
    }
    return s;
}

GLuint link(const char* vs, const char* fs) {
    GLuint p = glCreateProgram();
    glAttachShader(p, compile(GL_VERTEX_SHADER, vs));
    glAttachShader(p, compile(GL_FRAGMENT_SHADER, fs));
    glBindAttribLocation(p, 0, "corner");
    glLinkProgram(p);
    return p;
}

// One quad, its corner (0..1, 0..1) mapped to rect = (x0, y0, x1, y1) in clip space.
const char* kVs =
    "attribute vec2 corner;\n"
    "uniform vec4 rect;\n"
    "uniform float flip;\n"
    "uniform vec2 part;\n"
    "varying vec2 uv;\n"
    "void main() {\n"
    "  uv = vec2(corner.x, mix(corner.y, 1.0 - corner.y, flip)) * part;\n"
    "  gl_Position = vec4(mix(rect.xy, rect.zw, corner), 0.0, 1.0);\n"
    "}\n";
const char* kTexFs =
    "precision mediump float;\n"
    "varying vec2 uv;\n"
    "uniform sampler2D sampler;\n"
    "uniform float alpha;\n"
    "uniform vec2 last;\n"
    "void main() { gl_FragColor = texture2D(sampler, min(uv, last)) * alpha; }\n";
// A quad anywhere: its corner (0..1, 0..1, from its top left) at `at` + corner.x `ax` + corner.y `ay`, the
// texture's part there; what is past the texture is its edge.
const char* kMoveVs =
    "attribute vec2 corner;\n"
    "uniform vec2 at;\n"
    "uniform vec2 ax;\n"
    "uniform vec2 ay;\n"
    "uniform vec4 part;\n"
    "uniform float bottom;\n"
    "varying vec2 uv;\n"
    "void main() {\n"
    "  uv = mix(part.xy, part.zw, corner);\n"
    "  uv.y = mix(uv.y, 1.0 - uv.y, bottom);\n"
    "  gl_Position = vec4(at + corner.x * ax + corner.y * ay, 0.0, 1.0);\n"
    "}\n";
const char* kMoveFs =
    "precision mediump float;\n"
    "varying vec2 uv;\n"
    "uniform sampler2D sampler;\n"
    "uniform float alpha;\n"
    "void main() { gl_FragColor = texture2D(sampler, uv) * alpha; }\n";
const char* kColorVs =
    "attribute vec2 corner;\n"
    "uniform vec4 rect;\n"
    "void main() { gl_Position = vec4(mix(rect.xy, rect.zw, corner), 0.0, 1.0); }\n";
const char* kColorFs =
    "precision mediump float;\n"
    "uniform vec4 color;\n"
    "void main() { gl_FragColor = color; }\n";

bool gl_ready() {
    if (g_gl.ready) return true;
    g_gl.tex_prog = link(kVs, kTexFs);
    g_gl.tex_rect = glGetUniformLocation(g_gl.tex_prog, "rect");
    g_gl.tex_flip = glGetUniformLocation(g_gl.tex_prog, "flip");
    g_gl.tex_alpha = glGetUniformLocation(g_gl.tex_prog, "alpha");
    g_gl.tex_sampler = glGetUniformLocation(g_gl.tex_prog, "sampler");
    g_gl.tex_part = glGetUniformLocation(g_gl.tex_prog, "part");
    g_gl.tex_last = glGetUniformLocation(g_gl.tex_prog, "last");
    g_gl.color_prog = link(kColorVs, kColorFs);
    g_gl.color_rect = glGetUniformLocation(g_gl.color_prog, "rect");
    g_gl.color_value = glGetUniformLocation(g_gl.color_prog, "color");
    g_gl.move_prog = link(kMoveVs, kMoveFs);
    g_gl.move_at = glGetUniformLocation(g_gl.move_prog, "at");
    g_gl.move_ax = glGetUniformLocation(g_gl.move_prog, "ax");
    g_gl.move_ay = glGetUniformLocation(g_gl.move_prog, "ay");
    g_gl.move_part = glGetUniformLocation(g_gl.move_prog, "part");
    g_gl.move_bottom = glGetUniformLocation(g_gl.move_prog, "bottom");
    g_gl.move_alpha = glGetUniformLocation(g_gl.move_prog, "alpha");
    g_gl.ready = true;
    return true;
}

EGLConfig screen_config(EGLDisplay d) {
    if (g_gl.config) return g_gl.config;
    const EGLint attribs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                              EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_SURFACE_TYPE,
                              EGL_WINDOW_BIT | EGL_PBUFFER_BIT, EGL_NONE};
    EGLint n = 0;
    eglChooseConfig(d, attribs, &g_gl.config, 1, &n);
    return n ? g_gl.config : nullptr;
}

// The surface the display is presented on: the host window's, or a pbuffer headless.
bool ensure_screen(EGLDisplay d, int frame_w, int frame_h) {
    HWND hwnd = g_host && g_host->window ? g_host->window() : nullptr;
    if (g_gl.screen != EGL_NO_SURFACE) {
        const bool same = hwnd ? hwnd == g_gl.screen_hwnd
                               : (!g_gl.screen_hwnd && g_gl.screen_w == frame_w && g_gl.screen_h == frame_h);
        if (same) return true;
        eglDestroySurface(d, g_gl.screen);
        g_gl.screen = EGL_NO_SURFACE;
    }
    EGLConfig config = screen_config(d);
    if (!config) return false;
    if (hwnd) {
        // Upside down (EGL_ANGLE_surface_orientation): ANGLE's Direct3D 11 swap chain then takes
        // the frame in its back buffer itself. Upright, ANGLE keeps an offscreen colour buffer of
        // the window's size and copies it into the back buffer at every present.
        const EGLint orientation[] = {0x33A8 /*EGL_SURFACE_ORIENTATION_ANGLE*/,
                                      0x0002 /*EGL_SURFACE_ORIENTATION_INVERT_Y_ANGLE*/, EGL_NONE};
        g_gl.screen = eglCreateWindowSurface(d, config, hwnd, orientation);
        g_gl.flip_y = g_gl.screen != EGL_NO_SURFACE;
        if (g_gl.screen == EGL_NO_SURFACE) g_gl.screen = eglCreateWindowSurface(d, config, hwnd, nullptr);
    } else {
        g_gl.flip_y = false;
        const EGLint pa[] = {EGL_WIDTH, frame_w, EGL_HEIGHT, frame_h, EGL_NONE};
        g_gl.screen = eglCreatePbufferSurface(d, config, pa);
    }
    if (g_gl.screen == EGL_NO_SURFACE) {
        ALOGE("compositor: no surface to present on (EGL error 0x%x)", eglGetError());
        return false;
    }
    g_gl.interval_set = false;
    g_gl.screen_hwnd = hwnd;
    g_gl.screen_w = frame_w;
    g_gl.screen_h = frame_h;
    return true;
}

// Draws texture `tex` (currently bound) over client pixels [x, x+w) x [y, y+h) (top-left origin)
// of a client area cw x ch. flip: the texture's first row is the top (CPU pixels); a pbuffer's is
// the bottom (GL's). part_w, part_h: how much of the texture is drawn, from its first corner, and
// last_u, last_v the last texel's centre in it, past which the filter reads nothing.
void draw_tex(int x, int y, int w, int h, int cw, int ch, bool top_first, float alpha, float part_w = 1,
              float part_h = 1, float last_u = 1, float last_v = 1) {
    const float x0 = 2.0f * x / cw - 1.0f, x1 = 2.0f * (x + w) / cw - 1.0f;
    float y0 = 1.0f - 2.0f * (y + h) / ch, y1 = 1.0f - 2.0f * y / ch;
    if (g_gl.flip_y) {
        y0 = -y0;
        y1 = -y1;
    }
    glUseProgram(g_gl.tex_prog);
    glUniform4f(g_gl.tex_rect, x0, y0, x1, y1);
    glUniform1f(g_gl.tex_flip, top_first ? 1.0f : 0.0f);
    glUniform1f(g_gl.tex_alpha, alpha);
    glUniform2f(g_gl.tex_part, part_w, part_h);
    glUniform2f(g_gl.tex_last, last_u, last_v);
    glUniform1i(g_gl.tex_sampler, 0);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void draw_color(int x, int y, int w, int h, int cw, int ch, float r, float g, float b, float a) {
    const float x0 = 2.0f * x / cw - 1.0f, x1 = 2.0f * (x + w) / cw - 1.0f;
    float y0 = 1.0f - 2.0f * (y + h) / ch, y1 = 1.0f - 2.0f * y / ch;
    if (g_gl.flip_y) {
        y0 = -y0;
        y1 = -y1;
    }
    glUseProgram(g_gl.color_prog);
    glUniform4f(g_gl.color_rect, x0, y0, x1, y1);
    glUniform4f(g_gl.color_value, r * a, g * a, b * a, a);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

// Draws the bound texture, a layer of w x h, as `p` places it in a display shown in `lay` at sx, sy.
void draw_moved(const Placed& p, float w, float h, const WinApkHwuiLayout& lay, float sx, float sy, bool top_first) {
    float l = std::max(0.0f, p.clip[0]), t = std::max(0.0f, p.clip[1]);
    float r = std::min(w, p.clip[2]), b = std::min(h, p.clip[3]);
    if (l >= r || t >= b || p.alpha <= 0) return;
    l -= p.past[0];
    t -= p.past[1];
    r += p.past[2];
    b += p.past[3];
    const float up = g_gl.flip_y ? 1.0f : -1.0f;
    const float kx = 2.0f * sx / std::max(1, lay.client_w), ky = up * 2.0f * sy / std::max(1, lay.client_h);
    const float x0 = 2.0f * lay.x / std::max(1, lay.client_w) - 1.0f;
    const float y0 = up * (2.0f * lay.y / std::max(1, lay.client_h) - 1.0f);
    glUseProgram(g_gl.move_prog);
    glUniform2f(g_gl.move_at, x0 + kx * (p.m[0] * l + p.m[2] * t + p.m[4]),
                y0 + ky * (p.m[1] * l + p.m[3] * t + p.m[5]));
    glUniform2f(g_gl.move_ax, kx * p.m[0] * (r - l), ky * p.m[1] * (r - l));
    glUniform2f(g_gl.move_ay, kx * p.m[2] * (b - t), ky * p.m[3] * (b - t));
    glUniform4f(g_gl.move_part, l / w, t / h, r / w, b / h);
    glUniform1f(g_gl.move_bottom, top_first ? 0.0f : 1.0f);
    glUniform1f(g_gl.move_alpha, std::min(1.0f, p.alpha));
    glUniform1i(glGetUniformLocation(g_gl.move_prog, "sampler"), 0);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

// A surface under the windows, moving with them: opaque whatever its own alpha says, but for the animation's.
void draw_moved_surface(const Placed& p, float w, float h, const WinApkHwuiLayout& lay, float sx, float sy,
                        bool top_first) {
    glEnable(GL_BLEND);
    glBlendColor(0, 0, 0, std::min(1.0f, p.alpha));
    glBlendFunc(GL_ONE, GL_ONE_MINUS_CONSTANT_ALPHA);
    draw_moved(p, w, h, lay, sx, sy, top_first);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
}

GLuint new_texture() {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

// CPU pixels (0xAARRGGBB words: BGRA bytes) into texture *tex, sized w x h.
void upload(GLuint* tex, const uint32_t* px, int w, int h, bool bgra) {
    if (!*tex) *tex = new_texture();
    glBindTexture(GL_TEXTURE_2D, *tex);
    const GLenum fmt = bgra ? GL_BGRA_EXT : GL_RGBA;
    glTexImage2D(GL_TEXTURE_2D, 0, fmt, w, h, 0, fmt, GL_UNSIGNED_BYTE, px);
}

// A host layer's new frame into its texture: into the storage the texture has when the frame is of its size,
// as every frame of a stream but the first is, in place of new storage per frame. Render thread; g_host_lock held.
void upload_host(HostLayer& l) {
    if (l.tex && l.tex_w == l.w && l.tex_h == l.h) {
        glBindTexture(GL_TEXTURE_2D, l.tex);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, l.w, l.h, GL_BGRA_EXT, GL_UNSIGNED_BYTE, l.px.data());
    } else {
        upload(&l.tex, l.px.data(), l.w, l.h, true);
        l.tex_w = l.w;
        l.tex_h = l.h;
    }
    l.dirty = false;
}

// GL_NV_fence, which ANGLE's Direct3D 11 has in every context (HWUI's is ES 2).
struct Fences {
    PFNGLGENFENCESNVPROC gen = reinterpret_cast<PFNGLGENFENCESNVPROC>(eglGetProcAddress("glGenFencesNV"));
    PFNGLSETFENCENVPROC set = reinterpret_cast<PFNGLSETFENCENVPROC>(eglGetProcAddress("glSetFenceNV"));
    PFNGLFINISHFENCENVPROC finish = reinterpret_cast<PFNGLFINISHFENCENVPROC>(eglGetProcAddress("glFinishFenceNV"));
    PFNGLDELETEFENCESNVPROC del = reinterpret_cast<PFNGLDELETEFENCESNVPROC>(eglGetProcAddress("glDeleteFencesNV"));
};
const Fences& fences() {
    static const Fences f;
    return f;
}

// The newest queued buffer becomes the one on show. Render thread, its context current; g_host_lock held.
void shared_latch(Shared& s) {
    if (s.ready < 0) return;
    if (s.retired >= 0) {  // two frames back: nearly always long done
        if (s.fence) fences().finish(s.fence);
        s.retired = -1;
    }
    if (s.front >= 0) {
        if (!s.fence && fences().gen) fences().gen(1, &s.fence);
        if (s.fence) fences().set(s.fence, 0x84F2 /*GL_ALL_COMPLETED_NV*/);
        else glFinish();
        s.retired = s.front;
    }
    s.front = s.ready;
    s.front_w = s.ready_w;
    s.front_h = s.ready_h;
    s.ready = -1;
}

// Streams whose producer is gone and that no layer shows. Render thread; g_host_lock held.
void shared_sweep(EGLDisplay d) {
    for (auto it = g_shared.begin(); it != g_shared.end();) {
        Shared& s = it->second;
        if (!s.closed || g_host_below.shared == it->first || g_host_above.shared == it->first) {
            ++it;
            continue;
        }
        for (EGLSurface pb : s.pb) {
            if (pb != EGL_NO_SURFACE) eglDestroySurface(d, pb);
        }
        if (s.tex) glDeleteTextures(1, &s.tex);
        if (s.fence && fences().del) fences().del(1, &s.fence);
        it = g_shared.erase(it);
    }
}

void compose_now() {
    g_compose_pending = false;
    RenderThread& rt = RenderThread::getInstance();
    rt.requireGlContext();
    std::vector<Placed> scene;
    int dw, dh, dim_at, surfaces_at;
    float dim;
    Placed surfaces_move;
    bool clear_below;
    {
        std::lock_guard<std::mutex> hold(g_scene_lock);
        scene = g_scene;
        for (Placed& p : scene) p.layer->refs.fetch_add(1);
        dw = g_display_w;
        dh = g_display_h;
        clear_below = g_clear_below;
        dim_at = g_dim_at;
        dim = g_dim;
        surfaces_at = g_surfaces_at;
        surfaces_move = g_surfaces_move;
    }
    struct Unref {
        std::vector<Placed>& s;
        ~Unref() {
            for (Placed& p : s) layer_unref(p.layer);
        }
    } unref{scene};
    if (dw <= 0 || dh <= 0) return;
    // Nothing is shown before something has drawn: WindowManagerService shows a window only once it
    // has drawn its first frame (its draw state HAS_DRAWN), and until then the starting window stays.
    // A splash activity that holds its first draw (the SplashScreen API's keep-on-screen condition,
    // an OnPreDrawListener returning false) or a trampoline that never draws is added but not shown;
    // composing it anyway presented an empty black frame as the app's first, which ended the
    // starting window (and the headless run's wait) before the app drew anything.
    static bool shown_once = false;
    if (!shown_once) {
        bool drawn = false;
        for (const Placed& p : scene) drawn |= p.layer->has_frame.load();
        {
            std::lock_guard<std::mutex> hold(g_host_lock);
            drawn |= (g_host_below.w > 0 && g_host_below.h > 0) || (g_host_above.w > 0 && g_host_above.h > 0) ||
                     surface_shown();
        }
        if (!drawn) return;
        shown_once = true;
    }

    const int64_t compose_start = systemTime(SYSTEM_TIME_MONOTONIC);
    EGLDisplay d = eglGetCurrentDisplay();
    EGLContext ctx = eglGetCurrentContext();
    EGLSurface prev_draw = eglGetCurrentSurface(EGL_DRAW), prev_read = eglGetCurrentSurface(EGL_READ);
    if (!ensure_screen(d, dw, dh)) return;
    if (!eglMakeCurrent(d, g_gl.screen, g_gl.screen, ctx)) {
        ALOGE("compositor: eglMakeCurrent 0x%x", eglGetError());
        return;
    }
    // The present does not wait for the display's vsync: the render thread is the one thread that
    // draws every window, and a swap that blocked it until the next vblank kept the windows' next
    // frames from being drawn in time (on a real GPU, a frame missed in five). Frames are already
    // paced by Choreographer's vsync; DWM composes the window, so nothing tears.
    if (!g_gl.interval_set) {
        eglSwapInterval(d, 0);
        g_gl.interval_set = true;
    }
    gl_ready();

    WinApkHwuiLayout lay{};
    if (g_gl.screen_hwnd) {
        if (!g_host->layout || !g_host->layout(dw, dh, &lay)) {
            eglMakeCurrent(d, prev_draw, prev_read, ctx);
            rt.getGrContext()->resetContext();
            return;
        }
    } else {
        lay = WinApkHwuiLayout{dw, dh, 0, 0, dw, dh, 0};
    }
    const int cw = std::max(1, lay.client_w), ch = std::max(1, lay.client_h);
    const double sx = static_cast<double>(lay.w) / dw, sy = static_cast<double>(lay.h) / dh;

    glViewport(0, 0, cw, ch);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    static const float kCorners[] = {0, 0, 1, 0, 0, 1, 1, 1};
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, kCorners);
    glActiveTexture(GL_TEXTURE0);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_BLEND);
    // The display: the background where no window is, black when nothing is (as SurfaceFlinger's
    // empty display), clear when a surface shows through the windows.
    {
        const float r = ((lay.background >> 16) & 255) / 255.0f, g = ((lay.background >> 8) & 255) / 255.0f,
                    b = (lay.background & 255) / 255.0f;
        if (clear_below) draw_color(lay.x, lay.y, lay.w, lay.h, cw, ch, 0, 0, 0, 0);
        else draw_color(lay.x, lay.y, lay.w, lay.h, cw, ch, scene.empty() ? r : 0, scene.empty() ? g : 0,
                        scene.empty() ? b : 0, 1);
    }
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    // The host's frame under the windows.
    auto draw_host = [&](HostLayer& l, bool opaque) {
        std::lock_guard<std::mutex> hold(g_host_lock);
        if (l.w <= 0 || l.h <= 0) return;
        if (l.shared) {
            auto it = g_shared.find(l.shared);
            if (it == g_shared.end()) return;
            Shared& s = it->second;
            shared_latch(s);
            if (s.front < 0) return;
            if (!s.tex) s.tex = new_texture();
            glBindTexture(GL_TEXTURE_2D, s.tex);
            if (!eglBindTexImage(d, s.pb[s.front], EGL_BACK_BUFFER)) {
                ALOGE("compositor: eglBindTexImage of the app's frame 0x%x", eglGetError());
                return;
            }
            const float sw = static_cast<float>(s.w), sh = static_cast<float>(s.h);
            if (opaque && !surfaces_move.still()) {
                // Of the texture only front_w x front_h is the frame, its first corner (GL's bottom left).
                Placed p = surfaces_move;
                const float fw = static_cast<float>(dw) * sw / s.front_w, fh = static_cast<float>(dh) * sh / s.front_h;
                const float up = fh - dh;  // the texture's top is above the frame's
                p.m[4] -= p.m[2] * up;
                p.m[5] -= p.m[3] * up;
                p.clip[1] = up;
                p.clip[2] = static_cast<float>(dw);
                draw_moved_surface(p, fw, fh, lay, static_cast<float>(sx), static_cast<float>(sy), false);
                eglReleaseTexImage(d, s.pb[s.front], EGL_BACK_BUFFER);
                return;
            }
            glDisable(GL_BLEND);
            draw_tex(lay.x, lay.y, lay.w, lay.h, cw, ch, false, 1.0f, s.front_w / sw, s.front_h / sh,
                     (s.front_w - 0.5f) / sw, (s.front_h - 0.5f) / sh);
            glEnable(GL_BLEND);
            eglReleaseTexImage(d, s.pb[s.front], EGL_BACK_BUFFER);
            return;
        }
        if (l.dirty) upload_host(l);
        glBindTexture(GL_TEXTURE_2D, l.tex);
        if (opaque && !surfaces_move.still()) {
            draw_moved_surface(surfaces_move, static_cast<float>(dw), static_cast<float>(dh), lay,
                               static_cast<float>(sx), static_cast<float>(sy), true);
            return;
        }
        if (opaque) glDisable(GL_BLEND);
        draw_tex(lay.x, lay.y, lay.w, lay.h, cw, ch, true, 1.0f);
        if (opaque) glEnable(GL_BLEND);
    };
    // The SurfaceViews' frames, each stretched over its view by the GPU, as SurfaceFlinger does.
    auto draw_surfaces = [&](bool above) {
        std::lock_guard<std::mutex> hold(g_host_lock);
        glDisable(GL_BLEND);
        for (const WinApkHwuiPlace& p : g_surface_places) {
            auto it = g_surfaces.find(p.key);
            if ((p.above != 0) != above || it == g_surfaces.end() || p.w <= 0 || p.h <= 0) continue;
            HostLayer& l = it->second;
            if (l.dirty) upload_host(l);
            glBindTexture(GL_TEXTURE_2D, l.tex);
            glEnable(GL_SCISSOR_TEST);
            glScissor(lay.x, g_gl.flip_y ? lay.y : ch - lay.y - lay.h, lay.w, lay.h);
            if (!surfaces_move.still()) {
                Placed at = surfaces_move;
                at.m[4] += at.m[0] * p.x + at.m[2] * p.y;
                at.m[5] += at.m[1] * p.x + at.m[3] * p.y;
                draw_moved_surface(at, static_cast<float>(p.w), static_cast<float>(p.h), lay, static_cast<float>(sx),
                                   static_cast<float>(sy), true);
                glDisable(GL_BLEND);
                glDisable(GL_SCISSOR_TEST);
                continue;
            }
            // Both edges rounded, so that neighbours stay neighbours; cut at the display's edge.
            const int x0 = lay.x + static_cast<int>(std::lround(p.x * sx));
            const int y0 = lay.y + static_cast<int>(std::lround(p.y * sy));
            const int x1 = lay.x + static_cast<int>(std::lround((p.x + p.w) * sx));
            const int y1 = lay.y + static_cast<int>(std::lround((p.y + p.h) * sy));
            draw_tex(x0, y0, x1 - x0, y1 - y0, cw, ch, true, 1.0f);
            glDisable(GL_SCISSOR_TEST);
        }
        glEnable(GL_BLEND);
        if (!g_surface_textures.empty()) {
            glDeleteTextures(static_cast<GLsizei>(g_surface_textures.size()), g_surface_textures.data());
            g_surface_textures.clear();
        }
    };
    // What is under layer `i`: the surfaces of its activity, the dim. A window that moves is cut at the
    // display's edge.
    auto draw_under = [&](int i) {
        glDisable(GL_SCISSOR_TEST);
        if (i == surfaces_at) {
            draw_host(g_host_below, true);
            draw_surfaces(false);
        }
        if (i == dim_at && dim > 0) draw_color(lay.x, lay.y, lay.w, lay.h, cw, ch, 0, 0, 0, dim);
        glEnable(GL_SCISSOR_TEST);
        glScissor(lay.x, g_gl.flip_y ? lay.y : ch - lay.y - lay.h, lay.w, lay.h);
    };
    for (size_t i = 0; i < scene.size(); i++) {
        const Placed& p = scene[i];
        Layer* l = p.layer;
        draw_under(static_cast<int>(i));
        if (!l->has_frame || p.alpha <= 0) continue;
        const int px = lay.x + static_cast<int>(p.m[4] * sx + (p.m[4] >= 0 ? 0.5 : -0.5));
        const int py = lay.y + static_cast<int>(p.m[5] * sy + (p.m[5] >= 0 ? 0.5 : -0.5));
        if (l->software) {
            std::lock_guard<std::mutex> hold(l->sw_lock);
            if (l->sw_w <= 0) continue;
            if (l->sw_dirty) {
                upload(&l->sw_tex, l->sw_pixels.data(), l->sw_w, l->sw_h, l->sw_bgra);
                l->sw_dirty = false;
            }
            glBindTexture(GL_TEXTURE_2D, l->sw_tex);
            if (p.still()) {
                draw_tex(px, py, static_cast<int>(l->sw_w * sx + 0.5), static_cast<int>(l->sw_h * sy + 0.5), cw, ch,
                         true, 1.0f);
            } else {
                draw_moved(p, static_cast<float>(l->sw_w), static_cast<float>(l->sw_h), lay, static_cast<float>(sx),
                           static_cast<float>(sy), true);
            }
        } else if (l->pbuffer != EGL_NO_SURFACE) {
            if (!l->tex) l->tex = new_texture();
            glBindTexture(GL_TEXTURE_2D, l->tex);
            if (!eglBindTexImage(d, l->pbuffer, EGL_BACK_BUFFER)) {
                ALOGE("compositor: eglBindTexImage 0x%x", eglGetError());
                continue;
            }
            if (p.still()) {
                draw_tex(px, py, static_cast<int>(l->pb_w * sx + 0.5), static_cast<int>(l->pb_h * sy + 0.5), cw, ch,
                         false, 1.0f);
            } else {
                draw_moved(p, static_cast<float>(l->pb_w), static_cast<float>(l->pb_h), lay, static_cast<float>(sx),
                           static_cast<float>(sy), false);
            }
            eglReleaseTexImage(d, l->pbuffer, EGL_BACK_BUFFER);
        }
    }
    draw_under(static_cast<int>(scene.size()));
    glDisable(GL_SCISSOR_TEST);
    draw_surfaces(true);
    draw_host(g_host_above, false);  // straight alpha 0 or 255: the same premultiplied
    {
        std::lock_guard<std::mutex> hold(g_host_lock);
        shared_sweep(d);
    }
    glDisableVertexAttribArray(0);
    // The frame as pixels for the host: headless, the frame file; in a window, a snapshot (the box,
    // clipped to the client area).
    if (g_host && g_host->wants_pixels && g_host->wants_pixels() && g_host->pixels) {
        const int x0 = std::max(lay.x, 0), y0 = std::max(lay.y, 0);
        const int rw = std::min(lay.x + lay.w, cw) - x0, rh = std::min(lay.y + lay.h, ch) - y0;
        if (rw > 0 && rh > 0) {
            std::vector<uint32_t> rgba(static_cast<size_t>(rw) * rh), argb(rgba.size());
            // GL's rows are bottom first, but an inverted-Y window surface's are the client's.
            const bool top_first = g_gl.screen_hwnd && g_gl.flip_y;
            glReadPixels(x0, top_first ? y0 : ch - y0 - rh, rw, rh, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
            for (int y = 0; y < rh; y++) {
                const uint32_t* s = &rgba[static_cast<size_t>(top_first ? y : rh - 1 - y) * rw];
                uint32_t* o = &argb[static_cast<size_t>(y) * rw];
                for (int x = 0; x < rw; x++) {
                    const uint32_t v = s[x];  // bytes R, G, B, A
                    o[x] = (v & 0xff00ff00u) | ((v & 0xffu) << 16) | ((v >> 16) & 0xffu);
                }
            }
            g_host->pixels(argb.data(), rw, rh);
        }
    }
    if (!g_logged_first) {
        g_logged_first = true;
        log_memory_now("first composed frame");
    }
    const int64_t swap_start = systemTime(SYSTEM_TIME_MONOTONIC);
    eglSwapBuffers(d, g_gl.screen);
    const int64_t end = systemTime(SYSTEM_TIME_MONOTONIC);
    eglMakeCurrent(d, prev_draw, prev_read, ctx);
    if (GrDirectContext* gr = rt.getGrContext()) gr->resetContext();
    int64_t start = g_first_vsync.exchange(0);
    if (start <= 0 || start > compose_start) start = compose_start;
    if (g_host && g_host->presented) g_host->presented(dw, dh, start, compose_start, swap_start, end);
    // Once, a few seconds in: what Skia's GPU caches hold against their limit (HWUI's CacheManager).
    static int composed = 0;
    ++composed;
    // The first frames are drawn: what only they needed goes. The shader compiler (ANGLE's
    // translator, d3dcompiler_47's state) until a new program needs it, Skia's scratch resources,
    // and the heaps' free blocks given back to Windows (the compiles' scratch is freed by then).
    if (composed == 240) {
        log_memory_now("before the trim");
        glReleaseShaderCompiler();
        if (GrDirectContext* gr = rt.getGrContext()) gr->purgeUnlockedResources(/*scratchResourcesOnly=*/true);
        HANDLE heaps[64];
        const DWORD n = GetProcessHeaps(64, heaps);
        for (DWORD i = 0; i < n && i < 64; i++) HeapCompact(heaps[i], 0);
        log_memory_now("after the trim");
    }
    if (composed == 600) {
        log_memory_now("600 frames");
        log_memory_map("600 frames");
        if (GrDirectContext* gr = rt.getGrContext()) {
            int count = 0;
            size_t bytes = 0;
            gr->getResourceCacheUsage(&count, &bytes);
            ALOGW("compositor: %d layers composed 600 frames; Skia's GPU cache holds %d resources, %.1f MB "
                  "(limit %.1f MB, for a %dx%d display)", static_cast<int>(scene.size()), count, bytes / 1048576.0,
                  gr->getResourceCacheLimit() / 1048576.0, android::uirenderer::DeviceInfo::getWidth(),
                  android::uirenderer::DeviceInfo::getHeight());
        }
    }
}

void request_compose() {
    if (!g_compose_pending.exchange(true)) RenderThread::getInstance().queue().post([] { compose_now(); });
}

}  // namespace

// --- HWUI's side (window_surface.h) ---

namespace winapk::hwui {

void log_memory(const char* when) { log_memory_now(when); }

bool readWindow(ANativeWindow* window, std::vector<uint32_t>* rgba, int* width, int* height) {
    Layer* l = from(window);
    if (!l->has_frame.load()) return false;
    if (l->software.load()) {
        std::lock_guard<std::mutex> hold(l->sw_lock);
        if (l->sw_w <= 0 || l->sw_h <= 0) return false;
        rgba->assign(l->sw_pixels.begin(), l->sw_pixels.end());
        if (l->sw_bgra) {
            for (uint32_t& v : *rgba) v = (v & 0xff00ff00u) | ((v & 0xffu) << 16) | ((v >> 16) & 0xffu);
        }
        *width = l->sw_w;
        *height = l->sw_h;
        return true;
    }
    if (l->pbuffer == EGL_NO_SURFACE || l->pb_w <= 0 || l->pb_h <= 0) return false;
    EGLDisplay d = eglGetCurrentDisplay();
    EGLContext ctx = eglGetCurrentContext();
    EGLSurface prev_draw = eglGetCurrentSurface(EGL_DRAW), prev_read = eglGetCurrentSurface(EGL_READ);
    if (!eglMakeCurrent(d, l->pbuffer, l->pbuffer, ctx)) return false;
    const int w = l->pb_w, h = l->pb_h;
    std::vector<uint32_t> up(static_cast<size_t>(w) * h);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, up.data());
    eglMakeCurrent(d, prev_draw, prev_read, ctx);
    if (GrDirectContext* gr = RenderThread::getInstance().getGrContext()) gr->resetContext();
    rgba->resize(up.size());
    for (int y = 0; y < h; y++) {  // GL's rows are bottom first
        std::copy_n(&up[static_cast<size_t>(h - 1 - y) * w], w, &(*rgba)[static_cast<size_t>(y) * w]);
    }
    *width = w;
    *height = h;
    return true;
}

EGLDisplay eglDisplay() {
    if (g_display != EGL_NO_DISPLAY) return g_display;
    auto get_platform = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
    // ANGLE on Direct3D 11: the GPU, else WARP (Windows' software rasterizer).
    const EGLint hw[] = {0x3203 /*EGL_PLATFORM_ANGLE_TYPE_ANGLE*/, 0x3208 /*D3D11*/, EGL_NONE};
    const EGLint warp[] = {0x3203, 0x3208, 0x3209 /*DEVICE_TYPE*/, 0x320B /*WARP*/, EGL_NONE};
    for (const EGLint* attrs : {hw, warp}) {
        EGLDisplay d = get_platform ? get_platform(0x3202 /*EGL_PLATFORM_ANGLE_ANGLE*/, EGL_DEFAULT_DISPLAY, attrs)
                                    : eglGetDisplay(EGL_DEFAULT_DISPLAY);
        EGLint major = 0, minor = 0;
        if (d != EGL_NO_DISPLAY && eglInitialize(d, &major, &minor)) {
            g_display = d;
            attach_blob_cache(d);
            log_memory_now("EGL display up (ANGLE, Direct3D 11)");
            log_memory_map("EGL display up (ANGLE, Direct3D 11)");
            return d;
        }
    }
    g_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    return g_display;
}

EGLSurface createWindowSurface(EGLDisplay display, EGLConfig config, ANativeWindow* window, const EGLint* attribs) {
    Layer* l = from(window);
    const int w = std::max(1, l->width.load()), h = std::max(1, l->height.load());
    std::vector<EGLint> a = {EGL_WIDTH, w, EGL_HEIGHT, h, EGL_TEXTURE_FORMAT, EGL_TEXTURE_RGBA, EGL_TEXTURE_TARGET,
                             EGL_TEXTURE_2D};
    for (const EGLint* p = attribs; p && *p != EGL_NONE; p += 2) {
        a.push_back(p[0]);
        a.push_back(p[1]);
    }
    a.push_back(EGL_NONE);
    EGLSurface s = eglCreatePbufferSurface(display, config, a.data());
    if (s != EGL_NO_SURFACE) {
        if (l->kept) {
            eglDestroySurface(display, l->pbuffer);
            l->kept = false;
            l->has_frame = l->software.load();
        }
        l->pbuffer = s;
        l->pb_w = w;
        l->pb_h = h;
    }
    return s;
}

bool windowResized(ANativeWindow* window, EGLSurface surface) {
    Layer* l = from(window);
    return window && surface == l->pbuffer && (std::max(1, l->width.load()) != l->pb_w ||
                                               std::max(1, l->height.load()) != l->pb_h);
}

void windowPosted(ANativeWindow* window, EGLSurface surface, long long vsyncNs) {
    Layer* l = from(window);
    if (!window || surface != l->pbuffer) return;
    l->software = false;
    l->has_frame = true;
    int64_t zero = 0;
    g_first_vsync.compare_exchange_strong(zero, vsyncNs);
    request_compose();
}

bool windowSurfaceReleased(EGLSurface surface) {
    std::lock_guard<std::mutex> hold(g_layers_lock);
    for (Layer* l : g_layers) {
        if (l->pbuffer == surface) {
            l->kept = true;
            return true;
        }
    }
    return false;
}

}  // namespace winapk::hwui

// --- the NDK's ANativeWindow (what HWUI calls), on a Layer ---

extern "C" {

void ANativeWindow_acquire(ANativeWindow* w) { from(w)->refs.fetch_add(1); }
void ANativeWindow_release(ANativeWindow* w) { layer_unref(from(w)); }
int32_t ANativeWindow_getWidth(ANativeWindow* w) { return from(w)->width; }
int32_t ANativeWindow_getHeight(ANativeWindow* w) { return from(w)->height; }
int32_t ANativeWindow_getFormat(ANativeWindow*) { return AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM; }
int32_t ANativeWindow_setBuffersDataSpace(ANativeWindow* w, int32_t dataSpace) {
    from(w)->dataspace = dataSpace;
    return 0;
}
int32_t ANativeWindow_getBuffersDataSpace(ANativeWindow* w) { return from(w)->dataspace; }
int32_t ANativeWindow_setBuffersTransform(ANativeWindow*, int32_t) { return 0; }
void ANativeWindow_tryAllocateBuffers(ANativeWindow*) {}
int ANativeWindow_cancelBuffer(ANativeWindow*, ANativeWindowBuffer*, int) { return -ENOSYS; }
int ANativeWindow_dequeueBuffer(ANativeWindow*, ANativeWindowBuffer**, int* fence) {
    if (fence) *fence = -1;
    return -ENOSYS;
}
int ANativeWindow_setCancelBufferInterceptor(ANativeWindow*, ANativeWindow_cancelBufferInterceptor, void*) {
    return 0;
}
int ANativeWindow_setDequeueBufferInterceptor(ANativeWindow*, ANativeWindow_dequeueBufferInterceptor, void*) {
    return 0;
}
int ANativeWindow_setPerformInterceptor(ANativeWindow*, ANativeWindow_performInterceptor, void*) { return 0; }
int ANativeWindow_setQueueBufferInterceptor(ANativeWindow*, ANativeWindow_queueBufferInterceptor, void*) {
    return 0;
}
int64_t ANativeWindow_getLastDequeueDuration(ANativeWindow*) { return 0; }
int64_t ANativeWindow_getLastQueueDuration(ANativeWindow*) { return 0; }
int64_t ANativeWindow_getLastDequeueStartTime(ANativeWindow*) { return 0; }
int ANativeWindow_setDequeueTimeout(ANativeWindow*, int64_t) { return 0; }

// --- Java: com.winapk.aospviews.HwuiLayers (the window manager's side) ---

static jclass g_layers_class = nullptr;
static jmethodID g_window_of = nullptr;

// The Layer behind a window's Surface: its layer post (Surface.mLayerPost, which copyFrom takes
// from the window's SurfaceControl) is the key HwuiLayers keeps it under. Acquired, as Android's.
ANativeWindow* ANativeWindow_fromSurface(JNIEnv* env, jobject surface) {
    if (!surface || !g_layers_class) return nullptr;
    jclass sc = env->GetObjectClass(surface);
    jfieldID f = env->GetFieldID(sc, "mLayerPost", "Landroid/view/Surface$MacapkLayerPost;");
    env->DeleteLocalRef(sc);
    if (!f) {
        env->ExceptionClear();
        return nullptr;
    }
    jobject post = env->GetObjectField(surface, f);
    const jlong h = post ? env->CallStaticLongMethod(g_layers_class, g_window_of, post) : 0;
    if (post) env->DeleteLocalRef(post);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return nullptr;
    }
    if (!h) return nullptr;
    Layer* l = reinterpret_cast<Layer*>(h);
    l->refs.fetch_add(1);
    return l;
}

}  // extern "C"

namespace {

jlong JNICALL layers_create(JNIEnv*, jclass, jint w, jint h) { return reinterpret_cast<jlong>(layer_new(w, h)); }

void JNICALL layers_resize(JNIEnv*, jclass, jlong h, jint w, jint ht) {
    Layer* l = reinterpret_cast<Layer*>(h);
    l->width = w;
    l->height = ht;
}

void JNICALL layers_release(JNIEnv*, jclass, jlong h) { layer_unref(reinterpret_cast<Layer*>(h)); }

// A software frame: the Bitmap's pixels (an android::Bitmap, Bitmap.getNativeInstance()).
void JNICALL layers_post_bitmap(JNIEnv*, jclass, jlong h, jlong bitmap) {
    Layer* l = reinterpret_cast<Layer*>(h);
    auto* b = reinterpret_cast<android::Bitmap*>(bitmap);
    const SkImageInfo& info = b->info();
    const int w = info.width(), ht = info.height();
    if (w <= 0 || ht <= 0 || info.bytesPerPixel() != 4) return;
    {
        std::lock_guard<std::mutex> hold(l->sw_lock);
        l->sw_pixels.resize(static_cast<size_t>(w) * ht);
        const auto* src = static_cast<const uint8_t*>(b->pixels());
        for (int y = 0; y < ht; y++) {
            std::memcpy(&l->sw_pixels[static_cast<size_t>(y) * w], src + y * b->rowBytes(), static_cast<size_t>(w) * 4);
        }
        l->sw_w = w;
        l->sw_h = ht;
        l->sw_bgra = info.colorType() == kBGRA_8888_SkColorType;
        l->sw_dirty = true;
    }
    l->software = true;
    l->has_frame = true;
    request_compose();
}

// The scene: layers bottom to top, each 15 floats as Placed has them, the dim and the layer it is under, the
// layer the surfaces are under and how they are moved (m, alpha), the display.
void JNICALL layers_set_scene(JNIEnv* env, jclass, jlongArray handles, jfloatArray at, jint dim_at, jfloat dim,
                              jint surfaces_at, jfloatArray surfaces_move, jint dw, jint dh, jboolean clear_below) {
    const jsize n = env->GetArrayLength(handles);
    std::vector<jlong> hs(n);
    std::vector<jfloat> f(15 * n);
    env->GetLongArrayRegion(handles, 0, n, hs.data());
    env->GetFloatArrayRegion(at, 0, 15 * n, f.data());
    Placed move{nullptr, {}, 1, {0, 0, 1e9f, 1e9f}, {}};
    jfloat mf[7];
    env->GetFloatArrayRegion(surfaces_move, 0, 7, mf);
    std::copy_n(mf, 6, move.m);
    move.alpha = mf[6];
    std::vector<Placed> scene;
    for (jsize i = 0; i < n; i++) {
        Layer* l = reinterpret_cast<Layer*>(hs[i]);
        l->refs.fetch_add(1);
        Placed p{l, {}, 1, {}, {}};
        const jfloat* o = &f[15 * i];
        std::copy_n(o, 6, p.m);
        p.alpha = o[6];
        std::copy_n(o + 7, 4, p.clip);
        std::copy_n(o + 11, 4, p.past);
        scene.push_back(p);
    }
    {
        std::lock_guard<std::mutex> hold(g_scene_lock);
        g_scene.swap(scene);
        g_display_w = dw;
        g_display_h = dh;
        g_clear_below = clear_below;
        g_dim_at = dim_at;
        g_dim = dim;
        g_surfaces_at = surfaces_at;
        g_surfaces_move = move;
    }
    for (Placed& p : scene) layer_unref(p.layer);
    request_compose();
}

const JNINativeMethod kLayersMethods[] = {
    {const_cast<char*>("nCreate"), const_cast<char*>("(II)J"), reinterpret_cast<void*>(layers_create)},
    {const_cast<char*>("nResize"), const_cast<char*>("(JII)V"), reinterpret_cast<void*>(layers_resize)},
    {const_cast<char*>("nRelease"), const_cast<char*>("(J)V"), reinterpret_cast<void*>(layers_release)},
    {const_cast<char*>("nPostBitmap"), const_cast<char*>("(JJ)V"), reinterpret_cast<void*>(layers_post_bitmap)},
    {const_cast<char*>("nSetScene"), const_cast<char*>("([J[FIFI[FIIZ)V"), reinterpret_cast<void*>(layers_set_scene)},
};

}  // namespace

namespace winapk::hwui {

// JNI_OnLoad's: HwuiLayers' natives, when the window manager's class is on the class path (an
// app's run; not --gms or --verify-apk, which have no windows).
void register_layers(JNIEnv* env) {
    jclass c = env->FindClass("com/winapk/aospviews/HwuiLayers");
    if (!c) {
        env->ExceptionClear();
        return;
    }
    g_layers_class = static_cast<jclass>(env->NewGlobalRef(c));
    g_window_of = env->GetStaticMethodID(c, "windowOf", "(Ljava/lang/Object;)J");
    if (!g_window_of || env->RegisterNatives(c, kLayersMethods, sizeof kLayersMethods / sizeof kLayersMethods[0]) != 0) {
        env->ExceptionClear();
        ALOGE("HwuiLayers' natives not bound");
    }
    env->DeleteLocalRef(c);
}

}  // namespace winapk::hwui

// --- the host's side (hwui_host_api.h) ---

extern "C" {

void winapk_hwui_attach(const WinApkHwuiHost* host) {
    g_host = host;
    winapk::hwui::g_host_vsync = host->vsync;
}

void winapk_hwui_recompose(void) {
    if (RenderThread::hasInstance()) request_compose();
}

// A frame is copied with g_host_lock free: the render thread composes under that lock, and a full frame copied
// while holding it kept every window's frame waiting for the copy. The copy goes into the layer's own buffer
// when the texture already has what was in it, else (a frame the compositor has not taken yet, which stays
// its to take) into a new one, and is swapped in under the lock.
static void set_host_layer(HostLayer& l, const uint32_t* argb, int w, int h) {
    if (!argb || w <= 0 || h <= 0) {
        {
            std::lock_guard<std::mutex> hold(g_host_lock);
            l.shared = 0;
            l.w = l.h = 0;
            drop_pixels(l);
        }
        if (RenderThread::hasInstance()) request_compose();
        return;
    }
    std::vector<uint32_t> px;
    {
        std::lock_guard<std::mutex> hold(g_host_lock);
        if (!l.dirty) px.swap(l.px);
    }
    px.assign(argb, argb + static_cast<size_t>(w) * h);
    {
        std::lock_guard<std::mutex> hold(g_host_lock);
        l.shared = 0;
        l.px.swap(px);
        l.w = w;
        l.h = h;
        l.dirty = true;
    }
    if (RenderThread::hasInstance()) request_compose();
}

void winapk_hwui_host_layer(const uint32_t* argb, int w, int h) { set_host_layer(g_host_below, argb, w, h); }
void winapk_hwui_host_layer_above(const uint32_t* argb, int w, int h) { set_host_layer(g_host_above, argb, w, h); }

void winapk_hwui_surface(int key, const uint32_t* argb, int w, int h) {
    if (!argb || w <= 0 || h <= 0) {
        std::lock_guard<std::mutex> hold(g_host_lock);
        auto it = g_surfaces.find(key);
        if (it == g_surfaces.end()) return;
        if (it->second.tex) g_surface_textures.push_back(it->second.tex);
        g_surfaces.erase(it);
        return;
    }
    // As set_host_layer: the copy with the lock free.
    std::vector<uint32_t> px;
    {
        std::lock_guard<std::mutex> hold(g_host_lock);
        auto it = g_surfaces.find(key);
        if (it != g_surfaces.end() && !it->second.dirty) px.swap(it->second.px);
    }
    px.assign(argb, argb + static_cast<size_t>(w) * h);
    {
        std::lock_guard<std::mutex> hold(g_host_lock);
        HostLayer& l = g_surfaces[key];
        l.px.swap(px);
        l.w = w;
        l.h = h;
        l.dirty = true;
    }
    if (RenderThread::hasInstance()) request_compose();
}

void winapk_hwui_surface_places(const WinApkHwuiPlace* places, int count) {
    std::lock_guard<std::mutex> hold(g_host_lock);
    const size_t n = places && count > 0 ? static_cast<size_t>(count) : 0;
    if (n == g_surface_places.size() &&
        (n == 0 || std::memcmp(places, g_surface_places.data(), n * sizeof(WinApkHwuiPlace)) == 0)) {
        return;
    }
    g_surface_places.assign(places, places + n);
    if (RenderThread::hasInstance()) request_compose();
}

int winapk_hwui_shared_open(void* const* handles, int count, int w, int h, int config_id) {
    if (!handles || count <= 0 || count > Shared::kMax || w <= 0 || h <= 0) return 0;
    Shared s;
    s.count = count;
    s.w = w;
    s.h = h;
    const bool ok = RenderThread::getInstance().queue().runSync([&]() -> bool {
        RenderThread::getInstance().requireGlContext();
        EGLDisplay d = eglGetCurrentDisplay();
        const EGLint by_id[] = {EGL_CONFIG_ID, config_id, EGL_NONE};
        EGLConfig config = nullptr;
        EGLint n = 0, rgba = 0;
        if (!eglChooseConfig(d, by_id, &config, 1, &n) || n < 1) return false;
        eglGetConfigAttrib(d, config, EGL_BIND_TO_TEXTURE_RGBA, &rgba);
        if (!rgba) return false;
        const EGLint attribs[] = {EGL_WIDTH, w, EGL_HEIGHT, h, EGL_TEXTURE_FORMAT, EGL_TEXTURE_RGBA,
                                  EGL_TEXTURE_TARGET, EGL_TEXTURE_2D, EGL_NONE};
        for (int i = 0; i < count; i++) {
            s.pb[i] = eglCreatePbufferFromClientBuffer(d, 0x3200 /*EGL_D3D_TEXTURE_2D_SHARE_HANDLE_ANGLE*/,
                                                       handles[i], config, attribs);
            if (s.pb[i] == EGL_NO_SURFACE) {
                ALOGE("compositor: the app's frames are not shared (EGL error 0x%x)", eglGetError());
                for (int k = 0; k < i; k++) eglDestroySurface(d, s.pb[k]);
                return false;
            }
        }
        return true;
    });
    if (!ok) return 0;
    std::lock_guard<std::mutex> hold(g_host_lock);
    const int id = g_shared_next++;
    g_shared[id] = s;
    return id;
}

void winapk_hwui_shared_close(int id) {
    std::lock_guard<std::mutex> hold(g_host_lock);
    auto it = g_shared.find(id);
    if (it != g_shared.end()) it->second.closed = true;  // freed by a compose
}

int winapk_hwui_shared_dequeue(int id) {
    std::lock_guard<std::mutex> hold(g_host_lock);
    auto it = g_shared.find(id);
    if (it == g_shared.end()) return -1;
    Shared& s = it->second;
    for (int i = 0; i < s.count; i++) {
        if (i != s.ready && i != s.front && i != s.retired) return i;
    }
    const int i = s.ready;  // never shown: the next frame takes its place
    s.ready = -1;
    return i;
}

void winapk_hwui_shared_queue(int id, int index, int w, int h, int above) {
    {
        std::lock_guard<std::mutex> hold(g_host_lock);
        auto it = g_shared.find(id);
        if (it == g_shared.end() || index < 0 || index >= it->second.count) return;
        Shared& s = it->second;
        s.ready = index;
        s.ready_w = std::min(w, s.w);
        s.ready_h = std::min(h, s.h);
        HostLayer& l = above ? g_host_above : g_host_below;
        l.shared = id;
        l.w = s.ready_w;
        l.h = s.ready_h;
        drop_pixels(l);
    }
    if (RenderThread::hasInstance()) request_compose();
}

void winapk_hwui_display_size(int* w, int* h) {
    std::lock_guard<std::mutex> hold(g_scene_lock);
    *w = g_display_w;
    *h = g_display_h;
}

}  // extern "C"

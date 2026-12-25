// shared_frames.cpp -- see shared_frames.h.
#include "gl/shared_frames.h"

#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>

#include <GLES3/gl3.h>

#include "gl/gl_loader.h"
#include "hwui_host.h"
#include "native_window.h"

namespace winapk::host {

namespace {

// EGL_NO_CONFIG_KHR (EGL_KHR_no_config_context, ANGLE's on every display): a context whose surfaces may be of any
// config, the app's to read and the shared one to draw.
const EGLConfig kNoConfig = nullptr;
constexpr EGLint kShareHandle = 0x3200;  // EGL_D3D_TEXTURE_2D_SHARE_HANDLE_ANGLE

// What the thread had current, made current again.
struct Current {
    EGLDisplay dpy = eglGetCurrentDisplay();
    EGLContext ctx = eglGetCurrentContext();
    EGLSurface draw = eglGetCurrentSurface(EGL_DRAW), read = eglGetCurrentSurface(EGL_READ);
    ~Current() {
        if (ctx != EGL_NO_CONTEXT && !eglMakeCurrent(dpy, draw, read, ctx)) {
            std::fprintf(stderr, "[win.apk] GL: the app's context is not current again after its frame (0x%x)\n",
                         eglGetError());
        }
    }
};

void* share_handle(EGLDisplay dpy, EGLSurface surface) {
    using Fn = EGLBoolean(EGLAPIENTRY*)(EGLDisplay, EGLSurface, EGLint, void**);
    static const auto query = reinterpret_cast<Fn>(gl_proc("eglQuerySurfacePointerANGLE", GlLib::Egl));
    void* handle = nullptr;
    return query && query(dpy, surface, kShareHandle, &handle) ? handle : nullptr;
}

// The copy is done when this returns: another device must not draw a texture this one still writes.
// Polled, so that the app's other GL threads get their turns (gl_turn.h).
bool wait_for_gpu() {
    const GLsync fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (!fence) return false;
    using clock = std::chrono::steady_clock;
    const auto start = clock::now();
    GLenum r = glClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, 0);
    while (r == GL_TIMEOUT_EXPIRED) {
        const auto waited = clock::now() - start;
        if (waited > std::chrono::seconds(2)) break;  // a GPU that hangs: Windows resets it
        if (waited < std::chrono::milliseconds(1)) std::this_thread::yield();
        else std::this_thread::sleep_for(std::chrono::milliseconds(1));
        r = glClientWaitSync(fence, 0, 0);
    }
    glDeleteSync(fence);
    return r == GL_ALREADY_SIGNALED || r == GL_CONDITION_SATISFIED;
}

}  // namespace

bool SharedFrames::copy(EGLSurface surface, int index, int w, int h) {
    if (!eglMakeCurrent(dpy_, frames_[index], surface, ctx_)) return false;
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    return wait_for_gpu();
}

std::unique_ptr<SharedFrames> SharedFrames::create(EGLDisplay dpy, EGLSurface surface, int w, int h) {
    if (!hwui_active() || w <= 0 || h <= 0) return nullptr;
    if (!share_handle(dpy, surface)) return nullptr;
    const EGLint config_attribs[] = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                                     EGL_BIND_TO_TEXTURE_RGBA, EGL_TRUE, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
                                     EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
    EGLConfig configs[16];
    EGLint n = 0;
    if (!eglChooseConfig(dpy, config_attribs, configs, 16, &n)) return nullptr;
    const EGLint context_attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    // In steps of 256 px, so that dragging the window's edge does not make new ones per pixel.
    const int bw = (w + 255) & ~255, bh = (h + 255) & ~255;
    const EGLint surface_attribs[] = {EGL_WIDTH, bw, EGL_HEIGHT, bh, EGL_NONE};
    Current current;
    // The first config whose pbuffer takes the copy: from a multisampled surface only one of the
    // same format does (RGBA or BGRA, which no attribute tells apart).
    for (EGLint i = 0; i < n; ++i) {
        std::unique_ptr<SharedFrames> f(new SharedFrames);
        f->dpy_ = dpy;
        f->w_ = bw;
        f->h_ = bh;
        f->ctx_ = eglCreateContext(dpy, kNoConfig, EGL_NO_CONTEXT, context_attribs);
        if (f->ctx_ == EGL_NO_CONTEXT) return nullptr;
        void* handles[kCount] = {};
        bool ok = true;
        for (int k = 0; ok && k < kCount; ++k) {
            f->frames_[k] = eglCreatePbufferSurface(dpy, configs[i], surface_attribs);
            handles[k] = f->frames_[k] != EGL_NO_SURFACE ? share_handle(dpy, f->frames_[k]) : nullptr;
            ok = handles[k] != nullptr;
        }
        ok = ok && f->copy(surface, 0, w, h) && glGetError() == GL_NO_ERROR;
        // Its context and surfaces go when nothing has them current.
        eglMakeCurrent(dpy, current.draw, current.read, current.ctx);
        if (!ok) continue;
        EGLint config_id = 0;
        eglGetConfigAttrib(dpy, configs[i], EGL_CONFIG_ID, &config_id);
        f->id_ = hwui_shared_open(handles, kCount, bw, bh, config_id);
        if (f->id_ > 0) return f;
        return nullptr;
    }
    return nullptr;
}

SharedFrames::~SharedFrames() {
    if (id_ > 0) hwui_shared_close(id_);
    for (EGLSurface s : frames_) {
        if (s != EGL_NO_SURFACE) eglDestroySurface(dpy_, s);
    }
    if (ctx_ != EGL_NO_CONTEXT) eglDestroyContext(dpy_, ctx_);
}

bool SharedFrames::present(EGLSurface surface, int w, int h) {
    const int index = hwui_shared_dequeue(id_);
    if (index < 0 || index >= kCount) return false;
    {
        Current current;
        if (!copy(surface, index, w, h)) return false;
    }
    guest_frame_present_shared(id_, index, w, h);
    return true;
}

}  // namespace winapk::host

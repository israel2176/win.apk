// shared_frames.h -- an app's GL frames shown without leaving the GPU.
//
// On Android a window surface is a queue of buffers that SurfaceFlinger draws from. Here the app's
// surface is a pbuffer on the app's own ANGLE display (gl_surface.cpp), and the compositor draws on
// the graphics DLL's: two Direct3D 11 devices. A swap copies the frame, on the GPU, into one of three
// pbuffers whose textures the DLL has opened by their Direct3D share handles
// (hwui_build/glue/hwui_host_api.h), waits for the GPU to have done it, and hands the texture over.
//
// Where it cannot be (no share handles, as under Wine; a surface ANGLE cannot copy from; no
// compositor), create() gives null and the frame goes as pixels (gl_read_current).
#pragma once

#include <memory>

#include <EGL/egl.h>

namespace winapk::host {

class SharedFrames {
public:
    // For frames of up to width() x height() px, no less than w x h, out of `surface`, a pbuffer of
    // `dpy` of at least w x h. On the app's GL thread, whose context and surfaces are current again
    // afterwards.
    static std::unique_ptr<SharedFrames> create(EGLDisplay dpy, EGLSurface surface, int w, int h);
    ~SharedFrames();
    SharedFrames(const SharedFrames&) = delete;
    SharedFrames& operator=(const SharedFrames&) = delete;

    int width() const { return w_; }
    int height() const { return h_; }
    // Shows the bottom left w x h px of `surface`. False: nothing is shown.
    bool present(EGLSurface surface, int w, int h);

private:
    static constexpr int kCount = 3;

    SharedFrames() = default;
    bool copy(EGLSurface surface, int index, int w, int h);

    EGLDisplay dpy_ = EGL_NO_DISPLAY;
    EGLContext ctx_ = EGL_NO_CONTEXT;  // the copy's own, so nothing of the app's GL state is in it
    EGLSurface frames_[kCount] = {};
    int w_ = 0, h_ = 0;
    int id_ = 0;  // the DLL's
};

}  // namespace winapk::host

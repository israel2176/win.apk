// gl_configs.h -- the EGL configs an app is offered: ANGLE's that a phone has.
//
// ANGLE on Direct3D 11 also has RGBA4444 and RGBA5551 configs where the driver has the formats (on
// Windows; not under Wine). No Android window has either (AHardwareBuffer's formats begin at RGB565),
// and eglChooseConfig sorts the smallest buffer first, so an app that names no colour sizes and takes
// the first config, RGB565 on a phone, drew in 16 shades a channel here. The two are left out of
// both lists. Used by the forwarders (gl_stubs.inc), so by native code, EGL14 and EGL10 alike.

#pragma once

#include <EGL/egl.h>

#include <algorithm>
#include <vector>

#include "gl/gl_turn.h"

namespace winapk::host {

// `list(configs, size, count)` is ANGLE's eglGetConfigs or eglChooseConfig on `dpy`.
template <typename List>
EGLBoolean gl_phone_configs(EGLDisplay dpy, EGLConfig* configs, EGLint size, EGLint* count, List list) {
    GlTurn turn(false);
    EGLint n = 0;
    if (!count || !list(nullptr, 0, &n)) return list(configs, size, count);  // ANGLE's error
    std::vector<EGLConfig> all(static_cast<size_t>(n));
    if (n > 0 && !list(all.data(), n, &n)) return EGL_FALSE;
    all.resize(static_cast<size_t>(n));
    all.erase(std::remove_if(all.begin(), all.end(),
                             [dpy](EGLConfig c) {
                                 EGLint bits = 0, alpha = 0;
                                 eglGetConfigAttrib(dpy, c, EGL_BUFFER_SIZE, &bits);
                                 eglGetConfigAttrib(dpy, c, EGL_ALPHA_SIZE, &alpha);
                                 return bits == 16 && alpha > 0;
                             }),
              all.end());
    *count = static_cast<EGLint>(all.size());
    if (configs) {
        *count = std::min(*count, std::max(size, 0));
        std::copy_n(all.begin(), *count, configs);
    }
    return EGL_TRUE;
}

inline EGLBoolean gl_get_configs(EGLBoolean(EGLAPIENTRY* fn)(EGLDisplay, EGLConfig*, EGLint, EGLint*), EGLDisplay dpy,
                                 EGLConfig* configs, EGLint size, EGLint* count) {
    return gl_phone_configs(dpy, configs, size, count,
                            [&](EGLConfig* c, EGLint s, EGLint* n) { return fn(dpy, c, s, n); });
}

inline EGLBoolean gl_choose_config(EGLBoolean(EGLAPIENTRY* fn)(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*),
                                   EGLDisplay dpy, const EGLint* attribs, EGLConfig* configs, EGLint size,
                                   EGLint* count) {
    // A config asked for by its ID is given whatever else it is (EGL 1.5, 3.4.1.1). ANGLE still leaves
    // out a floating-point one unless told not to: EGL_COLOR_COMPONENT_TYPE_EXT's default is fixed.
    std::vector<EGLint> by_id;
    for (const EGLint* p = attribs; p && *p != EGL_NONE; p += 2) {
        if (p[0] == EGL_CONFIG_ID && p[1] != EGL_DONT_CARE) {
            by_id = {EGL_CONFIG_ID, p[1], 0x3339 /*EGL_COLOR_COMPONENT_TYPE_EXT*/, EGL_DONT_CARE, EGL_NONE};
        }
    }
    if (!by_id.empty()) attribs = by_id.data();
    return gl_phone_configs(dpy, configs, size, count,
                            [&](EGLConfig* c, EGLint s, EGLint* n) { return fn(dpy, attribs, c, s, n); });
}

}  // namespace winapk::host

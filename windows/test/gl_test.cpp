// gl_test.cpp -- winapk-gl-test: ANGLE, as the runtime loads and uses it.
//
//   winapk-gl-test     (ANGLE's DLLs next to the executable)
//
// Opens the app's display (gl_surface.h) on whatever backend this machine has,
// makes a context of its own current on a pbuffer, as an app's GL thread does,
// draws a clear and a scissored clear and reads the frame back the way a
// window surface's swap does (gl_read_current). Then checks the extension
// list an app's native code is told (guest_gl_extensions.h) against this
// ANGLE: every extension in it is one ANGLE reports and every one of its
// functions resolves; ANGLE's and Chromium's own extensions pass when they do.
// Last, two threads with a context each on the app's display (gl_turn.h): one
// draws, the other makes its context current, the first draws again without
// making its own current, as Telegram's welcome screen did beside a second GL
// view (issue #195: an access violation in StateManager11::updateState); then
// both draw at once, many times. Each must see its own colour. Between them, textures made from an EGLImage: a
// copy into one (gl/gl_images.h), and an AHardwareBuffer's, whose pixels the CPU and GL both see
// (ndk_hardware_buffer.h).

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <EGL/egl.h>
#include <GLES2/gl2.h>
#define GL_GLEXT_PROTOTYPES
#include <GLES2/gl2ext.h>

#include "gl/gl_loader.h"
#include "gl/gl_surface.h"
#include "gl/gl_turn.h"
#include "gl/guest_gl_extensions.h"
#include "ndk_hardware_buffer.h"
#include "winapk/guest_abi.h"

namespace {

int g_failures = 0;

void check(const char* what, bool ok, unsigned got = 0) {
    std::printf("  [%s] %s", ok ? "PASS" : "FAIL", what);
    if (!ok) std::printf(": got 0x%08x", got);
    std::printf("\n");
    if (!ok) ++g_failures;
}

std::vector<std::string> words(const char* s) {
    std::vector<std::string> out;
    std::istringstream in(s ? s : "");
    for (std::string w; in >> w;) out.push_back(w);
    return out;
}

// Whether a guest could call every function of `extension` (a known one) here.
bool resolves(const std::string& extension) {
    const char* fns = winapk::host::guest_extension_functions(extension);
    if (!fns) return false;
    for (const std::string& fn : words(fns)) {
        const auto lib = fn.compare(0, 3, "egl") == 0 ? winapk::host::GlLib::Egl : winapk::host::GlLib::Gles;
        if (!winapk::host::gl_proc(fn.c_str(), lib)) return false;
    }
    return true;
}

bool has(const std::vector<std::string>& v, const char* s) { return std::find(v.begin(), v.end(), s) != v.end(); }

// The guest's GL_EXTENSIONS: a subset of ANGLE's in its order, exactly the
// known ones whose functions resolve, ANGLE's and Chromium's own among them.
void check_guest_extensions() {
    const char* driver = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    check("ANGLE reports GL_EXTENSIONS", driver != nullptr);
    if (!driver) return;
    const std::vector<std::string> all = words(driver);
    const std::vector<std::string> guest = words(winapk::host::guest_extensions_filtered(driver));
    size_t at = 0, expected = 0, angle_own = 0;
    bool ordered = true, exact = true;
    for (const std::string& e : guest) {
        while (at < all.size() && all[at] != e) ++at;
        if (at == all.size()) ordered = false;
        if (!resolves(e)) exact = false;
        if (e.rfind("GL_ANGLE_", 0) == 0 || e.rfind("GL_CHROMIUM_", 0) == 0) ++angle_own;
    }
    for (const std::string& e : all) {
        if (resolves(e)) {
            ++expected;
        } else if (winapk::host::guest_extension_functions(e)) {
            std::printf("  (held back, a function missing in this ANGLE: %s)\n", e.c_str());
        } else {
            std::printf("  (held back, no header declares it: %s)\n", e.c_str());
        }
    }
    std::printf("  ANGLE reports %zu GL extensions; a guest is told of %zu, %zu of them ANGLE's or Chromium's\n",
                all.size(), guest.size(), angle_own);
    check("the guest's list is a subset of ANGLE's, in its order", ordered);
    check("every extension a guest is told of has all its functions in ANGLE", exact);
    check("every known extension whose functions resolve is passed on", guest.size() == expected,
          static_cast<unsigned>(guest.size()));
    // Skia's (Flutter's) two: told exactly when ANGLE reports them and has their functions.
    for (const char* e : {"GL_CHROMIUM_bind_uniform_location", "GL_ANGLE_base_vertex_base_instance"}) {
        const bool reported = has(all, e);
        const bool told = has(guest, e);
        const std::string what = std::string(e) + (reported ? ", reported by ANGLE, " : ", not reported by ANGLE, ") +
                                 (told ? "is passed on" : "is held back");
        check(what.c_str(), told == (reported && resolves(e)));
    }
    check("an unknown extension is not passed on", !winapk::host::guest_extension_allowed("GL_WINAPK_no_such"));
    // EGL_EXT_device_query's functions are declared in EGL_EXT_device_base's block of eglext.h;
    // the guest has no wrapper for eglQueryDisplayAttribEXT, so it is not told of the extension
    // (Chrome called the null pointer it got for it).
    const char* dq = winapk::host::guest_extension_functions("EGL_EXT_device_query");
    check("EGL_EXT_device_query needs eglQueryDisplayAttribEXT",
          !dq || std::string(dq).find("eglQueryDisplayAttribEXT") != std::string::npos);
    check("EGL_EXT_device_query is not passed on without its functions",
          !winapk::host::guest_extension_allowed("EGL_EXT_device_query"));
}

// One GL thread of an app: its own context on the app's display and a 16x16
// pbuffer, a program that fills the surface with one colour from a buffer
// object's triangle strip (the shape of Telegram's draw_textured_shape).
struct GlThread {
    EGLDisplay dpy = EGL_NO_DISPLAY;
    EGLContext ctx = EGL_NO_CONTEXT;
    EGLSurface pbuffer = EGL_NO_SURFACE;
    GLuint program = 0, vbo = 0;
    GLint color = -1;

    bool setup(EGLDisplay d) {
        dpy = d;
        const EGLint config_attribs[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                                         EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                                         EGL_NONE};
        EGLConfig config = nullptr;
        EGLint n = 0;
        if (!eglChooseConfig(dpy, config_attribs, &config, 1, &n) || n < 1) return false;
        const EGLint ctx_attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
        ctx = eglCreateContext(dpy, config, EGL_NO_CONTEXT, ctx_attribs);
        const EGLint pb_attribs[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
        pbuffer = eglCreatePbufferSurface(dpy, config, pb_attribs);
        if (ctx == EGL_NO_CONTEXT || pbuffer == EGL_NO_SURFACE) return false;
        if (!eglMakeCurrent(dpy, pbuffer, pbuffer, ctx)) return false;
        const char* vs = "attribute vec2 p; void main() { gl_Position = vec4(p, 0.0, 1.0); }";
        const char* fs = "precision mediump float; uniform vec4 c; void main() { gl_FragColor = c; }";
        GLuint v = glCreateShader(GL_VERTEX_SHADER), f = glCreateShader(GL_FRAGMENT_SHADER);
        glShaderSource(v, 1, &vs, nullptr);
        glShaderSource(f, 1, &fs, nullptr);
        glCompileShader(v);
        glCompileShader(f);
        program = glCreateProgram();
        glAttachShader(program, v);
        glAttachShader(program, f);
        glBindAttribLocation(program, 0, "p");
        glLinkProgram(program);
        GLint linked = 0;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        color = glGetUniformLocation(program, "c");
        const float strip[] = {-1, -1, 1, -1, -1, 1, 1, 1};
        glGenBuffers(1, &vbo);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(strip), strip, GL_STATIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glViewport(0, 0, 16, 16);
        return linked == GL_TRUE && vbo != 0;
    }

    // Draws `rgba` and reads the middle pixel back: whether it is that colour.
    bool draw(uint32_t rgba) {
        glUseProgram(program);
        glUniform4f(color, (rgba >> 24 & 0xff) / 255.0f, (rgba >> 16 & 0xff) / 255.0f, (rgba >> 8 & 0xff) / 255.0f,
                    (rgba & 0xff) / 255.0f);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, nullptr);
        glEnableVertexAttribArray(0);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        unsigned char px[4] = {};
        glReadPixels(8, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        const uint32_t got = uint32_t{px[0]} << 24 | uint32_t{px[1]} << 16 | uint32_t{px[2]} << 8 | px[3];
        return got == rgba && glGetError() == GL_NO_ERROR;
    }

    void end() {
        eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (pbuffer != EGL_NO_SURFACE) eglDestroySurface(dpy, pbuffer);
        if (ctx != EGL_NO_CONTEXT) eglDestroyContext(dpy, ctx);
    }
};

void check_two_gl_threads() {
    EGLDisplay dpy = winapk::host::gl_shared_display();
    check("the app's display is up", dpy != nullptr);
    if (!dpy) return;
    constexpr uint32_t kRed = 0xff0000ffu, kGreen = 0x00ff00ffu;
    std::atomic<int> step{0};
    bool a_setup = false, a_first = false, a_after = false, b_setup = false, b_first = false, b_after = false;
    bool a_again = false;
    std::atomic<int> a_wrong{0}, b_wrong{0};
    auto wait_for = [&](int s) {
        while (step.load() < s) std::this_thread::yield();
    };
    const unsigned long rebinds_before = winapk::host::gl_turn_rebinds();
    std::thread a([&] {
        GlThread t;
        a_setup = t.setup(dpy);
        std::printf("  (A set up: %d)\n", a_setup);
        a_first = a_setup && t.draw(kRed);
        std::printf("  (A drew)\n");
        step = 1;
        wait_for(2);  // B made its context current: the renderer holds B's state
        a_after = a_setup && t.draw(kRed);
        std::printf("  (A drew after B)\n");
        step = 3;
        wait_for(4);  // B drew: its state is in the renderer again
        // A asks for the context it has current, as many renderers do before a frame, and only draws, in blue.
        if (a_setup) {
            eglMakeCurrent(dpy, t.pbuffer, t.pbuffer, t.ctx);
            glUniform4f(t.color, 0, 0, 1, 1);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            unsigned char px[4] = {};
            glReadPixels(8, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
            a_again = px[0] == 0 && px[1] == 0 && px[2] == 0xff && glGetError() == GL_NO_ERROR;
        }
        step = 5;
        for (int i = 0; i < 300 && a_setup; ++i) {
            if (!t.draw(kRed)) a_wrong.fetch_add(1);
        }
        t.end();
    });
    std::thread b([&] {
        wait_for(1);
        GlThread t;
        b_setup = t.setup(dpy);
        std::printf("  (B set up: %d)\n", b_setup);
        b_first = b_setup && t.draw(kGreen);
        std::printf("  (B drew)\n");
        step = 2;
        wait_for(3);
        b_after = b_setup && t.draw(kGreen);
        step = 4;
        wait_for(5);
        for (int i = 0; i < 300 && b_setup; ++i) {
            if (!t.draw(kGreen)) b_wrong.fetch_add(1);
        }
        t.end();
    });
    a.join();
    b.join();
    check("thread A: a context, a pbuffer, a program and a buffer object", a_setup);
    check("thread A draws red", a_first);
    check("thread B: its own context on the same display", b_setup);
    check("thread B draws green", b_first);
    check("thread A draws red again after B made its context current (issue #195)", a_after);
    check("thread B draws green again after A", b_after);
    check("thread A draws after eglMakeCurrent of the context it had current all along", a_again);
    check("A's context was made current again for it", winapk::host::gl_turn_rebinds() > rebinds_before);
    check("both drawing at once, 300 frames each: every frame A's red", a_wrong == 0, a_wrong.load());
    check("  ... and every frame B's green", b_wrong == 0, b_wrong.load());
}

// A context on the app's display, current on a w x h pbuffer of it on this thread.
bool make_current(int w, int h) {
    const EGLDisplay d = static_cast<EGLDisplay>(winapk::host::gl_shared_display());
    if (!d) return false;
    const EGLint config_attribs[] = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                                     EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
                                     EGL_NONE};
    EGLConfig config = nullptr;
    EGLint n = 0;
    if (!eglChooseConfig(d, config_attribs, &config, 1, &n) || n < 1) return false;
    const EGLint ctx_attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    const EGLContext ctx = eglCreateContext(d, config, EGL_NO_CONTEXT, ctx_attribs);
    const EGLint pb_attribs[] = {EGL_WIDTH, w, EGL_HEIGHT, h, EGL_NONE};
    const EGLSurface s = ctx == EGL_NO_CONTEXT ? EGL_NO_SURFACE : eglCreatePbufferSurface(d, config, pb_attribs);
    return s != EGL_NO_SURFACE && eglMakeCurrent(d, s, s, ctx);
}

}  // namespace

// The configs an app is offered (gl_configs.h): no 16-bit one with alpha, which no phone's window has.
void check_configs() {
    const EGLDisplay dpy = winapk::host::gl_shared_display();
    EGLint total = 0, n = 0;
    eglGetConfigs(dpy, nullptr, 0, &total);
    std::vector<EGLConfig> all(static_cast<size_t>(total));
    check("eglGetConfigs gives as many as it counts", eglGetConfigs(dpy, all.data(), total, &n) && n == total && n > 0);
    bool phone = true, by_id = true;
    for (EGLConfig c : all) {
        EGLint bits = 0, alpha = 0, id = 0;
        eglGetConfigAttrib(dpy, c, EGL_CONFIG_ID, &id);
        const EGLint one[] = {EGL_CONFIG_ID, id, EGL_NONE};
        EGLConfig got = nullptr;
        if (!eglChooseConfig(dpy, one, &got, 1, &n) || n != 1 || got != c) by_id = false;
        eglGetConfigAttrib(dpy, c, EGL_BUFFER_SIZE, &bits);
        eglGetConfigAttrib(dpy, c, EGL_ALPHA_SIZE, &alpha);
        if (bits == 16 && alpha > 0) phone = false;
    }
    check("no RGBA4444 or RGBA5551 config", phone);
    check("each is given for its ID, a floating-point one too", by_id);
    const EGLint any[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE};
    EGLConfig first = nullptr;
    EGLint green = 0;
    check("eglChooseConfig with no sizes gives one", eglChooseConfig(dpy, any, &first, 1, &n) && n == 1);
    eglGetConfigAttrib(dpy, first, EGL_GREEN_SIZE, &green);
    check("the first has at least RGB565's green", green >= 6, static_cast<unsigned>(green));
}

// The color of one of the texture's pixels, through a framebuffer of the calling context.
uint32_t texture_pixel(GLuint texture, int x, int y, bool floats = false) {
    GLuint fbo = 0;
    unsigned char p[4] = {};
    float f[4] = {};
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    glReadPixels(x, y, 1, 1, GL_RGBA, floats ? GL_FLOAT : GL_UNSIGNED_BYTE, floats ? static_cast<void*>(f) : p);
    for (int i = 0; floats && i < 4; ++i) p[i] = static_cast<unsigned char>(f[i] * 255);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 |
           p[3];
}

// glCopyTexSubImage2D into a texture made from an EGLImage (gl/gl_images.h), an access violation in ANGLE.
void check_copy_into_image() {
    const EGLDisplay dpy = winapk::host::gl_shared_display();
    GLuint t[2] = {};
    glGenTextures(2, t);
    glBindTexture(GL_TEXTURE_2D, t[0]);
    const std::vector<uint32_t> white(16 * 16, 0xffffffffu);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, white.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    const EGLImage image = eglCreateImage(dpy, eglGetCurrentContext(), EGL_GL_TEXTURE_2D,
                                          reinterpret_cast<EGLClientBuffer>(static_cast<uintptr_t>(t[0])), nullptr);
    check("an EGLImage of a texture", image != EGL_NO_IMAGE);
    glBindTexture(GL_TEXTURE_2D, t[1]);
    glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, image);
    glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);  // no part of a copy
    glScissor(0, 0, 1, 1);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 4, 4, 0, 0, 8, 8);
    check("glCopyTexSubImage2D into the texture made from it", glGetError() == GL_NO_ERROR);
    check("  ... leaves the scissor test on", glIsEnabled(GL_SCISSOR_TEST) == GL_TRUE);
    glDisable(GL_SCISSOR_TEST);
    const uint32_t in = texture_pixel(t[1], 8, 8), out = texture_pixel(t[1], 2, 2), source = texture_pixel(t[0], 8, 8);
    check("  ... red inside", in == 0xff0000ffu, in);
    check("  ... white outside", out == 0xffffffffu, out);
    check("  ... red in the image's first texture", source == 0xff0000ffu, source);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, -1, 1);
    check("a size below zero is an error still", glGetError() == GL_INVALID_VALUE);
    glDeleteTextures(2, t);
    eglDestroyImage(dpy, image);
}

// An AHardwareBuffer (ndk_hardware_buffer.h): the CPU's pixels in GL, and GL's in the CPU's memory.
template <typename R, typename... A> auto guest_function(const char* name) {
    using Fn = R(WINAPK_GUEST_ABI*)(A...);
    return reinterpret_cast<Fn>(winapk::host::ndk_hardware_buffer_resolve(name));
}
void check_hardware_buffer() {
    using winapk::host::HardwareBufferDesc;
    const auto allocate = guest_function<int, const HardwareBufferDesc*, void**>("AHardwareBuffer_allocate");
    const auto supported = guest_function<int, const HardwareBufferDesc*>("AHardwareBuffer_isSupported");
    const auto describe = guest_function<void, void*, HardwareBufferDesc*>("AHardwareBuffer_describe");
    const auto lock = guest_function<int, void*, uint64_t, int32_t, void*, void**>("AHardwareBuffer_lock");
    const auto unlock = guest_function<int, void*, int32_t*>("AHardwareBuffer_unlock");
    const auto release = guest_function<void, void*>("AHardwareBuffer_release");
    const EGLDisplay dpy = winapk::host::gl_shared_display();
    constexpr uint64_t kCpu = 0x33, kGpu = 0x300;
    const HardwareBufferDesc wrong[] = {
        {0, 16, 1, 1, kCpu, 0, 0, 0}, {16, 16, 1, 0x99, kCpu, 0, 0, 0}, {16, 16, 1, 1, kCpu, 0, 1, 0},
        {16, 2, 1, 0x21, kCpu, 0, 0, 0}, {16, 16, 2, 1, kGpu, 0, 0, 0}, {16, 16, 1, 0x30, kCpu | kGpu, 0, 0, 0},
    };
    bool refused = true;
    void* b = nullptr;
    for (const HardwareBufferDesc& d : wrong) refused = refused && !supported(&d) && allocate(&d, &b) == -22;
    check("AHardwareBuffer_allocate refuses what it says is not supported", refused && !b);

    const EGLContext context = eglGetCurrentContext();
    // RGBA8888, RGBX, RGB888, RGB565, half floats, 10-10-10-2, R8
    for (uint32_t format : {1u, 2u, 3u, 4u, 0x16u, 0x2bu, 0x38u}) {
        const std::string name = "AHardwareBuffer of format " + std::to_string(format);
        HardwareBufferDesc d{16, 8, 1, format, kCpu | kGpu, 0, 0, 0}, got{};
        void* bits = nullptr;
        const bool made = supported(&d) && allocate(&d, &b) == 0 && b;
        check(name.c_str(), made);
        if (!made) continue;
        describe(b, &got);
        const size_t bytes = format == 0x16 ? 8 : format == 3 ? 3 : format == 4 ? 2 : format == 0x38 ? 1 : 4;
        const unsigned char red[8] = {static_cast<unsigned char>(format == 4 ? 0x00 : 0xff), 0xf8, 0, 0xff};
        const uint16_t half_red[4] = {0x3c00, 0, 0, 0x3c00};
        const uint32_t red_10 = 0xc00003ffu;
        unsigned char one[8] = {};
        std::memcpy(one, format == 0x16 ? static_cast<const void*>(half_red)
                         : format == 0x2b ? static_cast<const void*>(&red_10) : red, bytes);
        if (format != 4 && format != 0x16 && format != 0x2b && format != 0x38) one[1] = 0;
        check("  ... locks", lock(b, 0x30, -1, nullptr, &bits) == 0 && bits && got.stride >= 16);
        for (size_t i = 0; i < got.stride * d.height; ++i) std::memcpy(static_cast<char*>(bits) + i * bytes, one, bytes);
        check("  ... unlocks", unlock(b, nullptr) == 0);
        const EGLImage image = winapk::host::hardware_buffer_image(dpy, b);
        check("  ... an EGLImage of it, this thread's context as it was",
              image != EGL_NO_IMAGE && eglGetCurrentContext() == context);
        GLuint t = 0;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, image);
        const uint32_t p = texture_pixel(t, 3, 3, format == 0x16);
        check("  ... the CPU's red in GL", p == 0xff0000ffu, p);
        // Drawn into: black, and the CPU sees it.
        GLuint fbo = 0;
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &fbo);
        const bool relocked = lock(b, 0x3, -1, nullptr, &bits) == 0;
        check("  ... GL's black in the CPU's memory", relocked && *static_cast<unsigned char*>(bits) == 0);
        unlock(b, nullptr);
        // Written again: the same texture has it. The image keeps the buffer once the app has let go of it.
        lock(b, 0x30, -1, nullptr, &bits);
        for (size_t i = 0; i < got.stride * d.height; ++i) std::memcpy(static_cast<char*>(bits) + i * bytes, one, bytes);
        unlock(b, nullptr);
        release(b);
        const uint32_t again = texture_pixel(t, 3, 3, format == 0x16);
        check("  ... and red again in GL", again == 0xff0000ffu, again);
        glDeleteTextures(1, &t);
        eglDestroyImage(dpy, image);
        winapk::host::hardware_buffer_image_destroyed(image);
        check("  ... with no GL error", glGetError() == GL_NO_ERROR);
    }
}

// A window's frame in a floating-point config, with another framebuffer bound to read from.
void check_float_frame() {
    const EGLDisplay dpy = winapk::host::gl_shared_display();
    const EGLint attribs[] = {EGL_RED_SIZE, 16, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
                              EGL_OPENGL_ES3_BIT, 0x3339 /*EGL_COLOR_COMPONENT_TYPE_EXT*/,
                              0x333B /*EGL_COLOR_COMPONENT_TYPE_FLOAT_EXT*/, EGL_NONE};
    EGLConfig config = nullptr;
    EGLint n = 0;
    if (!eglChooseConfig(dpy, attribs, &config, 1, &n) || n < 1) {
        std::printf("  (no floating-point config here)\n");
        return;
    }
    const EGLContext was = eglGetCurrentContext();
    const EGLSurface surface = eglGetCurrentSurface(EGL_DRAW);
    const EGLint ctx_attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    const EGLint pb_attribs[] = {EGL_WIDTH, 8, EGL_HEIGHT, 8, EGL_NONE};
    const EGLContext ctx = eglCreateContext(dpy, config, EGL_NO_CONTEXT, ctx_attribs);
    const EGLSurface s = eglCreatePbufferSurface(dpy, config, pb_attribs);
    check("a floating-point surface", eglMakeCurrent(dpy, s, s, ctx) == EGL_TRUE);
    glClearColor(2.0f, 0.0f, -1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    GLuint fbo = 0;
    GLint read = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(0x8CA8 /*GL_READ_FRAMEBUFFER*/, fbo);
    std::vector<uint32_t> px;
    winapk::host::gl_read_current(&px, 8, 8);
    check("  ... its frame is read, clamped to the screen's range", px[0] == 0xffff0000u, px[0]);
    glGetIntegerv(0x8CAA /*GL_READ_FRAMEBUFFER_BINDING*/, &read);
    check("  ... with no GL error, the framebuffer to read from as it was",
          glGetError() == GL_NO_ERROR && read == static_cast<GLint>(fbo));
    eglMakeCurrent(dpy, surface, surface, was);
    eglDestroySurface(dpy, s);
    eglDestroyContext(dpy, ctx);
}

int main() {
    // Unbuffered: a crash in ANGLE must not take the lines before it along.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("ANGLE through the runtime's GL\n");
    const bool ready = make_current(64, 32);
    check("context current on a 64x32 pbuffer of the app's display", ready);
    if (!ready) {
        std::printf("\nFAILED: 1 failure(s)\n");
        return 1;
    }
    glClearColor(1.0f, 0.0f, 0.0f, 1.0f);  // red
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 64, 8);  // GL's bottom rows
    glClearColor(0.0f, 0.0f, 1.0f, 1.0f);  // blue
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    std::vector<uint32_t> px;
    winapk::host::gl_read_current(&px, 64, 32);
    check("frame read back at the pbuffer's size", px.size() == static_cast<size_t>(64) * 32);
    if (px.size() == static_cast<size_t>(64) * 32) {
        check("top row is red (0xFFFF0000), rows flipped to top-down", px[0] == 0xffff0000u, px[0]);
        check("bottom row is blue (0xFF0000FF)", px[static_cast<size_t>(31) * 64] == 0xff0000ffu, px[31 * 64]);
    }
    check("no GL error", glGetError() == GL_NO_ERROR);

    std::printf("\nThe extensions an app's native code is told of\n");
    check_guest_extensions();

    std::printf("\nThe configs an app is offered\n");
    check_configs();

    std::printf("\nTextures made from an EGLImage\n");
    check_copy_into_image();

    std::printf("\nAHardwareBuffer\n");
    check_hardware_buffer();

    std::printf("\nA floating-point window's frame\n");
    check_float_frame();

    std::printf("\nTwo GL threads on the app's display\n");
    check_two_gl_threads();

    std::printf("\n%s: %d failure(s)\n", g_failures ? "FAILED" : "OK", g_failures);
    return g_failures;
}

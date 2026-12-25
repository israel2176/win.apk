// ndk_hardware_buffer.cpp -- see ndk_hardware_buffer.h. The checks and their answers are AOSP 14's
// (frameworks/native/libs/nativewindow/AHardwareBuffer.cpp).

#include "ndk_hardware_buffer.h"

#include <GLES3/gl32.h>

#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>

#include "gl/gl_loader.h"
#include "gl/gl_turn.h"
#include "winapk/guest_abi.h"

namespace winapk::host {

namespace {

// utils/Errors.h
constexpr int kNoMemory = -12, kBadValue = -22, kInvalidOperation = -38;

// AHardwareBuffer_UsageFlags
constexpr uint64_t kCpuRead = 0xf, kCpuWrite = 0xf0, kSampled = 1 << 8, kFramebuffer = 1 << 9, kProtected = 1 << 14,
                   kVideoEncode = 1 << 16, kSensor = 1 << 23, kCubeMap = 1 << 25, kMipmaps = 1 << 26;

constexpr uint32_t kBlob = 0x21, kYuv420 = 0x23, kP010 = 0x36;
constexpr uint32_t kRgbx = 2, kRgb = 3, kRgb565 = 4, kFp16 = 0x16, k1010102 = 0x2b, kR8 = 0x38;

// A format the GPU takes: its memory, and the texture (or, for depth and stencil, the renderbuffer) of it. The type
// is that of glTexImage2D and glReadPixels; RGBX, RGB and R8 are read as RGBA and packed (read_back).
struct Format {
    uint32_t id, bytes;
    GLenum internal, format, type;
    bool depth;
};
constexpr Format kFormats[] = {
    {1, 4, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, false},
    {kRgbx, 4, GL_RGB8, GL_RGB, GL_UNSIGNED_BYTE, false},
    {kRgb, 3, GL_RGB8, GL_RGB, GL_UNSIGNED_BYTE, false},
    {kRgb565, 2, GL_RGB565, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, false},
    {kFp16, 8, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, false},
    {k1010102, 4, GL_RGB10_A2, GL_RGBA, GL_UNSIGNED_INT_2_10_10_10_REV, false},
    {kR8, 1, GL_R8, GL_RED, GL_UNSIGNED_BYTE, false},
    {0x30, 2, GL_DEPTH_COMPONENT16, 0, 0, true},
    {0x31, 4, GL_DEPTH_COMPONENT24, 0, 0, true},
    {0x32, 4, GL_DEPTH24_STENCIL8, 0, 0, true},
    {0x33, 4, GL_DEPTH_COMPONENT32F, 0, 0, true},
    {0x34, 8, GL_DEPTH32F_STENCIL8, 0, 0, true},
    {0x35, 1, GL_STENCIL_INDEX8, 0, 0, true},
};
const Format* format_of(uint32_t id) {
    for (const Format& f : kFormats) {
        if (f.id == id) return &f;
    }
    return nullptr;
}

struct HardwareBuffer {
    uint32_t magic = 0x46554248;  // 'HBUF'
    int refs = 1;                 // under g_lock, as the rest
    uint64_t id = 0;
    HardwareBufferDesc desc{};
    std::vector<uint8_t> bits;
    int locks = 0;
    bool written = false;  // locked for writing
    // Once EGL has made an image of it: its texture or renderbuffer, in the display's context below.
    EGLDisplay dpy = EGL_NO_DISPLAY;
    GLuint object = 0;
};

// Taken before the display's turn (gl_turn.h), never inside it.
std::recursive_mutex g_lock;
uint64_t g_next_id = 1ull << 32;  // above the ids android.hardware.HardwareBuffer counts from 1
std::unordered_map<EGLImage, HardwareBuffer*> g_images;
std::unordered_map<EGLDisplay, EGLContext> g_contexts;  // the buffers' own, one a display

HardwareBuffer* buffer_of(const void* p) {
    auto* b = static_cast<HardwareBuffer*>(const_cast<void*>(p));
    return b && b->magic == HardwareBuffer().magic ? b : nullptr;
}

EGLContext context_on(EGLDisplay dpy) {
    EGLContext& ctx = g_contexts[dpy];
    if (ctx) return ctx;
    const EGLint config_attribs[] = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                                     EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
                                     EGL_NONE};
    const EGLint ctx_attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    EGLConfig config = nullptr;
    EGLint n = 0;
    if (eglChooseConfig(dpy, config_attribs, &config, 1, &n) && n > 0) {
        ctx = eglCreateContext(dpy, config, EGL_NO_CONTEXT, ctx_attribs);
    }
    if (!ctx) std::fprintf(stderr, "[win.apk] AHardwareBuffer: no context for its textures (0x%x)\n", eglGetError());
    return ctx;
}

// The buffers' context current on this thread, in the display's turn; the thread's own again at the end.
class InBufferContext {
public:
    explicit InBufferContext(EGLDisplay dpy)
        : turn_(false), dpy_(dpy), was_dpy_(eglGetCurrentDisplay()), draw_(eglGetCurrentSurface(EGL_DRAW)),
          read_(eglGetCurrentSurface(EGL_READ)), ctx_(eglGetCurrentContext()) {
        const EGLContext own = context_on(dpy);
        ok_ = own && eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, own);
    }
    ~InBufferContext() {
        if (!ok_) return;
        if (ctx_ != EGL_NO_CONTEXT) {
            eglMakeCurrent(was_dpy_, draw_, read_, ctx_);
        } else {
            eglMakeCurrent(dpy_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        }
    }
    InBufferContext(const InBufferContext&) = delete;
    InBufferContext& operator=(const InBufferContext&) = delete;
    bool ok() const { return ok_; }

private:
    GlTurn turn_;
    EGLDisplay dpy_, was_dpy_;
    EGLSurface draw_, read_;
    EGLContext ctx_;
    bool ok_ = false;
};

// The memory into the texture: all of it, by glTexImage2D the first time.
void upload(HardwareBuffer& b, const Format& f, bool first) {
    const int w = static_cast<int>(b.desc.width), h = static_cast<int>(b.desc.height);
    const uint8_t* from = b.bits.data();
    std::vector<uint8_t> packed;
    if (f.id == kRgbx) {
        packed.resize(static_cast<size_t>(w) * h * 3);
        for (size_t i = 0; i < static_cast<size_t>(w) * h; ++i) std::memcpy(&packed[i * 3], from + i * 4, 3);
        from = packed.data();
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glBindTexture(GL_TEXTURE_2D, b.object);
    if (first) {
        glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(f.internal), w, h, 0, f.format, f.type, from);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, f.format, f.type, from);
    }
}

uint16_t half_of(float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    const uint32_t sign = bits >> 16 & 0x8000, mantissa = bits & 0x7fffff;
    const int exponent = static_cast<int>(bits >> 23 & 0xff) - 112;
    if (exponent >= 31) return static_cast<uint16_t>(sign | 0x7c00 | (exponent == 143 && mantissa ? 0x200 : 0));
    if (exponent <= 0) {
        if (exponent < -10) return static_cast<uint16_t>(sign);
        const uint32_t m = mantissa | 0x800000, shift = static_cast<uint32_t>(14 - exponent);
        return static_cast<uint16_t>(sign | ((m >> shift) + (m >> (shift - 1) & 1)));
    }
    return static_cast<uint16_t>((sign | static_cast<uint32_t>(exponent) << 10 | mantissa >> 13) + (mantissa >> 12 & 1));
}

// The texture into the memory. glReadPixels reads a framebuffer as RGBA in 8 bits, 10-10-10-2 or floats, by what the
// framebuffer holds (OpenGL ES 3.0, 4.3.2); the rest is packed here.
bool read_back(HardwareBuffer& b, const Format& f) {
    const int w = static_cast<int>(b.desc.width), h = static_cast<int>(b.desc.height);
    const size_t n = static_cast<size_t>(w) * h;
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, b.object, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    while (glGetError() != GL_NO_ERROR) {}
    uint8_t* to = b.bits.data();
    if (f.id == 1 || f.id == k1010102) {
        glReadPixels(0, 0, w, h, GL_RGBA, f.type, to);
    } else if (f.id == kFp16) {
        std::vector<float> px(n * 4);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_FLOAT, px.data());
        for (size_t i = 0; i < n * 4; ++i) {
            const uint16_t v = half_of(px[i]);
            std::memcpy(to + i * 2, &v, 2);
        }
    } else {
        std::vector<uint8_t> px(n * 4);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        for (size_t i = 0; i < n; ++i) {
            const uint8_t* p = &px[i * 4];
            if (f.id == kRgb565) {
                const uint16_t v = static_cast<uint16_t>((p[0] * 31 + 127) / 255 << 11 | (p[1] * 63 + 127) / 255 << 5 |
                                                         (p[2] * 31 + 127) / 255);
                std::memcpy(to + i * 2, &v, 2);
            } else {
                std::memcpy(to + i * f.bytes, p, f.bytes);
            }
        }
    }
    const GLenum error = glGetError();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &fbo);
    if (error != GL_NO_ERROR) {
        std::fprintf(stderr, "[win.apk] AHardwareBuffer: reading a buffer of format 0x%x back failed (0x%x)\n", f.id,
                     error);
    }
    return error == GL_NO_ERROR;
}

bool is_yuv(uint32_t format) { return format == kYuv420 || format == kP010; }

// Whether AOSP takes the description (AHardwareBuffer_isValidDescription), and then whether a buffer of it is made
// here (ndk_hardware_buffer.h).
bool valid(const HardwareBufferDesc& d) {
    if (!d.width || !d.height || !d.layers || d.rfu0 || d.rfu1) return false;
    const bool cpu = d.usage & (kCpuRead | kCpuWrite);
    if (d.format == kBlob) {
        if (d.height != 1 || d.layers != 1) return false;
        if (d.usage & (kSampled | kFramebuffer | kMipmaps | kCubeMap | kVideoEncode)) return false;
    } else if (is_yuv(d.format)) {
        if (d.layers != 1 || (d.usage & (kMipmaps | kCubeMap))) return false;
    } else if (!format_of(d.format) || (d.usage & kSensor)) {
        return false;
    }
    if (cpu && (d.usage & kProtected)) return false;
    return !(d.usage & kCubeMap) || (d.width == d.height && d.layers % 6 == 0);
}
bool made_here(const HardwareBufferDesc& d) {
    if (d.layers != 1 || (d.usage & (kCubeMap | kMipmaps | kProtected))) return false;
    if (d.format == kBlob) return true;
    if (d.width > 16384 || d.height > 16384) return false;  // Direct3D 11's
    if (d.format == kYuv420) return !(d.usage & (kSampled | kFramebuffer));
    const Format* f = format_of(d.format);
    return f && !(f->depth && (d.usage & (kCpuRead | kCpuWrite)));
}

uint32_t stride_of(const HardwareBufferDesc& d) { return d.format == kYuv420 ? (d.width + 1) & ~1u : d.width; }

size_t size_of(const HardwareBufferDesc& d) {
    const size_t stride = stride_of(d);
    if (d.format == kBlob) return d.width;
    if (d.format == kYuv420) return stride * d.height + stride * ((d.height + 1) / 2);
    const Format* f = format_of(d.format);
    return f->depth ? 0 : stride * d.height * f->bytes;
}

int allocate(const HardwareBufferDesc& d, uint64_t id, HardwareBuffer** out) {
    if (!valid(d) || !made_here(d)) return kBadValue;
    auto* b = new (std::nothrow) HardwareBuffer;
    if (!b) return kNoMemory;
    b->desc = d;
    b->desc.stride = stride_of(d);
    try {
        b->bits.resize(size_of(d));
    } catch (const std::bad_alloc&) {
        delete b;
        return kNoMemory;
    }
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    b->id = id ? id : g_next_id++;
    *out = b;
    return 0;
}

int lock(HardwareBuffer* b, uint64_t usage, void** address) {
    if (!b || !address || (usage & ~(kCpuRead | kCpuWrite))) return kBadValue;
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    if (!(b->desc.usage & (kCpuRead | kCpuWrite))) return kBadValue;  // gralloc's: it was not allocated for the CPU
    if (b->object && b->locks == 0) {
        InBufferContext current(b->dpy);
        if (!current.ok() || !read_back(*b, *format_of(b->desc.format))) return kInvalidOperation;
    }
    ++b->locks;
    if (usage & kCpuWrite) b->written = true;
    *address = b->bits.data();
    return 0;
}

WINAPK_GUEST_ABI int AHardwareBuffer_allocate(const HardwareBufferDesc* desc, HardwareBuffer** out) {
    if (!desc || !out) return kBadValue;
    return allocate(*desc, 0, out);
}
WINAPK_GUEST_ABI void AHardwareBuffer_acquire(HardwareBuffer* b) { hardware_buffer_acquire(b); }
WINAPK_GUEST_ABI void AHardwareBuffer_release(HardwareBuffer* b) { hardware_buffer_release(b); }
WINAPK_GUEST_ABI void AHardwareBuffer_describe(const HardwareBuffer* b, HardwareBufferDesc* out) {
    if (out) hardware_buffer_describe(b, out, nullptr);
}
// The fence is a sync file's descriptor, which nothing here makes (eglDupNativeFenceFDANDROID gives none): there is
// nothing to wait for, and unlock gives -1, already signaled.
WINAPK_GUEST_ABI int AHardwareBuffer_lock(HardwareBuffer* b, uint64_t usage, int32_t, const void*, void** address) {
    return lock(buffer_of(b), usage, address);
}
WINAPK_GUEST_ABI int AHardwareBuffer_lockAndGetInfo(HardwareBuffer* p, uint64_t usage, int32_t, const void*,
                                                    void** address, int32_t* pixel, int32_t* stride) {
    if (pixel) *pixel = -1;
    if (stride) *stride = -1;
    HardwareBuffer* b = buffer_of(p);
    const Format* f = b ? format_of(b->desc.format) : nullptr;
    const int r = b && !f ? kInvalidOperation : lock(b, usage, address);  // gralloc knows no pixel size for the rest
    if (r != 0) return r;
    if (pixel) *pixel = static_cast<int32_t>(f->bytes);
    if (stride) *stride = static_cast<int32_t>(f->bytes * b->desc.stride);
    return 0;
}
WINAPK_GUEST_ABI int AHardwareBuffer_lockPlanes(HardwareBuffer* p, uint64_t usage, int32_t, const void*, void* out) {
    struct Planes {
        uint32_t count;
        struct {
            void* data;
            uint32_t pixel, row;
        } planes[4];
    };
    HardwareBuffer* b = buffer_of(p);
    if (!b || !out) return kBadValue;
    auto* planes = static_cast<Planes*>(out);
    std::memset(planes->planes, 0, sizeof planes->planes);
    planes->count = 0;
    void* address = nullptr;
    const int r = lock(b, usage, &address);
    if (r != 0) return r;
    const uint32_t stride = b->desc.stride;
    if (b->desc.format == kYuv420) {  // NV12
        auto* y = static_cast<uint8_t*>(address);
        uint8_t* chroma = y + static_cast<size_t>(stride) * b->desc.height;
        planes->count = 3;
        planes->planes[0] = {y, 1, stride};
        planes->planes[1] = {chroma, 2, stride};
        planes->planes[2] = {chroma + 1, 2, stride};
        return 0;
    }
    const Format* f = format_of(b->desc.format);
    const uint32_t bytes = f ? f->bytes : 1;
    planes->count = 1;
    planes->planes[0] = {address, bytes, stride * bytes};
    return 0;
}
WINAPK_GUEST_ABI int AHardwareBuffer_unlock(HardwareBuffer* p, int32_t* fence) {
    HardwareBuffer* b = buffer_of(p);
    if (!b) return kBadValue;
    if (fence) *fence = -1;
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    if (b->locks == 0) return kBadValue;
    if (--b->locks > 0) return 0;
    if (b->object && b->written) {
        InBufferContext current(b->dpy);
        if (current.ok()) upload(*b, *format_of(b->desc.format), false);
    }
    b->written = false;
    return 0;
}
WINAPK_GUEST_ABI int AHardwareBuffer_isSupported(const HardwareBufferDesc* desc) {
    return desc && valid(*desc) && made_here(*desc);
}
WINAPK_GUEST_ABI int AHardwareBuffer_getId(const HardwareBuffer* b, uint64_t* id) {
    return id && hardware_buffer_describe(b, nullptr, id) ? 0 : kBadValue;
}
// A buffer lives in the memory of the process that made it.
WINAPK_GUEST_ABI int AHardwareBuffer_sendHandleToUnixSocket(const HardwareBuffer* b, int) {
    return b ? kInvalidOperation : kBadValue;
}
WINAPK_GUEST_ABI int AHardwareBuffer_recvHandleFromUnixSocket(int, HardwareBuffer** out) {
    return out ? kInvalidOperation : kBadValue;
}

}  // namespace

void* hardware_buffer_create(const HardwareBufferDesc& desc, uint64_t id) {
    HardwareBuffer* b = nullptr;
    return allocate(desc, id, &b) == 0 ? b : nullptr;
}

void hardware_buffer_acquire(void* p) {
    HardwareBuffer* b = buffer_of(p);
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    if (b) ++b->refs;
}

void hardware_buffer_release(void* p) {
    HardwareBuffer* b = buffer_of(p);
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    if (!b || --b->refs > 0) return;
    if (b->object) {
        InBufferContext current(b->dpy);
        if (current.ok()) {
            if (format_of(b->desc.format)->depth) glDeleteRenderbuffers(1, &b->object);
            else glDeleteTextures(1, &b->object);
        }
    }
    b->magic = 0;
    delete b;
}

bool hardware_buffer_describe(const void* p, HardwareBufferDesc* desc, uint64_t* id) {
    const HardwareBuffer* b = buffer_of(p);
    if (!b) return false;
    if (desc) *desc = b->desc;
    if (id) *id = b->id;
    return true;
}

EGLImage hardware_buffer_image(EGLDisplay dpy, void* p) {
    using CreateImage = EGLImage(EGLAPIENTRY*)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint*);
    static const auto create = reinterpret_cast<CreateImage>(gl_proc("eglCreateImageKHR", GlLib::Egl));
    HardwareBuffer* b = buffer_of(p);
    const Format* f = b ? format_of(b->desc.format) : nullptr;
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    if (!create || !f || (b->object && b->dpy != dpy)) return EGL_NO_IMAGE;
    InBufferContext current(dpy);
    if (!current.ok()) return EGL_NO_IMAGE;
    if (!b->object) {
        b->dpy = dpy;
        if (f->depth) {
            glGenRenderbuffers(1, &b->object);
            glBindRenderbuffer(GL_RENDERBUFFER, b->object);
            glRenderbufferStorage(GL_RENDERBUFFER, f->internal, static_cast<int>(b->desc.width),
                                  static_cast<int>(b->desc.height));
        } else {
            glGenTextures(1, &b->object);
            upload(*b, *f, true);
        }
    }
    const EGLint attribs[] = {EGL_IMAGE_PRESERVED, EGL_TRUE, EGL_NONE};
    const EGLImage image = create(dpy, eglGetCurrentContext(), f->depth ? EGL_GL_RENDERBUFFER : EGL_GL_TEXTURE_2D,
                                  reinterpret_cast<EGLClientBuffer>(static_cast<uintptr_t>(b->object)), attribs);
    if (image == EGL_NO_IMAGE) {
        std::fprintf(stderr, "[win.apk] AHardwareBuffer: no EGLImage of a %ux%u buffer of format 0x%x (0x%x)\n",
                     b->desc.width, b->desc.height, b->desc.format, eglGetError());
        return image;
    }
    ++b->refs;
    g_images[image] = b;
    return image;
}

void hardware_buffer_image_destroyed(EGLImage image) {
    std::lock_guard<std::recursive_mutex> hold(g_lock);
    const auto it = g_images.find(image);
    if (it == g_images.end()) return;
    HardwareBuffer* b = it->second;
    g_images.erase(it);
    hardware_buffer_release(b);
}

void* ndk_hardware_buffer_resolve(const char* name) {
    if (std::strncmp(name, "AHardwareBuffer_", 16) != 0) return nullptr;
#define WINAPK_AHB(fn) {#fn, reinterpret_cast<void*>(&fn)}
    static const std::unordered_map<std::string, void*> kSymbols = {
        WINAPK_AHB(AHardwareBuffer_allocate), WINAPK_AHB(AHardwareBuffer_acquire),
        WINAPK_AHB(AHardwareBuffer_release), WINAPK_AHB(AHardwareBuffer_describe),
        WINAPK_AHB(AHardwareBuffer_lock), WINAPK_AHB(AHardwareBuffer_lockAndGetInfo),
        WINAPK_AHB(AHardwareBuffer_lockPlanes), WINAPK_AHB(AHardwareBuffer_unlock),
        WINAPK_AHB(AHardwareBuffer_isSupported), WINAPK_AHB(AHardwareBuffer_getId),
        WINAPK_AHB(AHardwareBuffer_sendHandleToUnixSocket), WINAPK_AHB(AHardwareBuffer_recvHandleFromUnixSocket),
    };
#undef WINAPK_AHB
    const auto it = kSymbols.find(name);
    return it == kSymbols.end() ? nullptr : it->second;
}

}  // namespace winapk::host

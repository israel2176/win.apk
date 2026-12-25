// ndk_graphics.cpp -- the NDK's libjnigraphics on AOSP's own code: AImageDecoder (frameworks/base's
// native/graphics/jni/imagedecoder.cpp, over HWUI's ImageDecoder and Skia's codecs), AndroidBitmap_compress and
// AndroidBitmap_getDataSpace (HWUI's apex/android_bitmap.cpp). hwui_host_api.h is what the host calls.
//
// An app's native code calls System V, this DLL is Microsoft x64: the entries below are the boundary. The two
// functions that read an app's descriptor or asset are the host's (host/ndk_image_decoder.cpp), which has both.

// AOSP's, so that createFromStream is in reach; by its directory, as Windows takes HWUI's ImageDecoder.cpp for the
// same name.
#include "../graphics_jni/imagedecoder.cpp"

#include <android/graphics/bitmap.h>
#include <SkData.h>

#include <cstring>

#include "hwui_host_api.h"

namespace {

template <auto F>
struct SysV;
template <class R, class... A, R (*F)(A...)>
struct SysV<F> {
    __attribute__((sysv_abi)) static R call(A... a) { return F(a...); }
};

struct Entry {
    const char* name;
    void* fn;
};

#define ENTRY(name) {#name, reinterpret_cast<void*>(&SysV<&name>::call)}
const Entry kEntries[] = {
    ENTRY(AImageDecoder_resultToString),
    ENTRY(AImageDecoder_createFromBuffer),
    ENTRY(AImageDecoder_delete),
    ENTRY(AImageDecoder_setAndroidBitmapFormat),
    ENTRY(AImageDecoder_setUnpremultipliedRequired),
    ENTRY(AImageDecoder_setDataSpace),
    ENTRY(AImageDecoder_setTargetSize),
    ENTRY(AImageDecoder_computeSampledSize),
    ENTRY(AImageDecoder_setCrop),
    ENTRY(AImageDecoder_getHeaderInfo),
    ENTRY(AImageDecoderHeaderInfo_getWidth),
    ENTRY(AImageDecoderHeaderInfo_getHeight),
    ENTRY(AImageDecoderHeaderInfo_getMimeType),
    ENTRY(AImageDecoderHeaderInfo_getAndroidBitmapFormat),
    ENTRY(AImageDecoderHeaderInfo_getAlphaFlags),
    ENTRY(AImageDecoderHeaderInfo_getDataSpace),
    ENTRY(AImageDecoder_getMinimumStride),
    ENTRY(AImageDecoder_decodeImage),
    ENTRY(AImageDecoder_isAnimated),
    ENTRY(AImageDecoder_getRepeatCount),
    ENTRY(AImageDecoder_advanceFrame),
    ENTRY(AImageDecoder_rewind),
    ENTRY(AImageDecoderFrameInfo_create),
    ENTRY(AImageDecoderFrameInfo_delete),
    ENTRY(AImageDecoder_getFrameInfo),
    ENTRY(AImageDecoderFrameInfo_getDuration),
    ENTRY(AImageDecoderFrameInfo_getFrameRect),
    ENTRY(AImageDecoderFrameInfo_hasAlphaWithinBounds),
    ENTRY(AImageDecoderFrameInfo_getDisposeOp),
    ENTRY(AImageDecoderFrameInfo_getBlendOp),
    ENTRY(AImageDecoder_setInternallyHandleDisposePrevious),
};
#undef ENTRY

struct Writer {
    void* context;
    int (*write)(void*, const void*, size_t);
};

bool write_bytes(void* context, const void* bytes, size_t size) {
    const Writer* w = static_cast<const Writer*>(context);
    return w->write(w->context, bytes, size) != 0;
}

}  // namespace

extern "C" {

void* winapk_hwui_image_decoder(const char* name) {
    for (const Entry& e : kEntries) {
        if (std::strcmp(e.name, name) == 0) return e.fn;
    }
    return nullptr;
}

int winapk_hwui_image_decoder_from_copy(const void* bytes, size_t size, void** decoder) {
    *decoder = nullptr;
    return createFromStream(std::unique_ptr<SkStreamRewindable>(new SkMemoryStream(bytes, size, true /* copyData */)),
                            reinterpret_cast<AImageDecoder**>(decoder));
}

int winapk_hwui_bitmap_compress(const void* info, int32_t data_space, const void* pixels, int32_t format,
                                int32_t quality, void* context, int (*write)(void*, const void*, size_t)) {
    Writer w{context, write};
    return ABitmap_compress(static_cast<const AndroidBitmapInfo*>(info), static_cast<ADataSpace>(data_space), pixels,
                            static_cast<AndroidBitmapCompressFormat>(format), quality, &w, write_bytes);
}

int32_t winapk_hwui_bitmap_data_space(void* env, void* bitmap) {
    ABitmap* b = ABitmap_acquireBitmapFromJava(static_cast<JNIEnv*>(env), static_cast<jobject>(bitmap));
    if (!b) return ADATASPACE_UNKNOWN;
    const int32_t space = ABitmap_getDataSpace(b);
    ABitmap_releaseRef(b);
    return space;
}

}  // extern "C"

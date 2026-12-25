// ndk_image_decoder.cpp -- see ndk_image_decoder.h.

#include "ndk_image_decoder.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

#include <jni.h>
#include <windows.h>

#include "../hwui_build/glue/hwui_host_api.h"
#include "native_asset.h"
#include "winapk/arm64_guest.h"
#include "winapk/guest_abi.h"
#include "winapk/guest_jni.h"
#include "winapk/mini_bionic.h"

namespace winapk::host {

namespace {

// android/imagedecoder.h, android/bitmap.h.
constexpr int kDecoderBadParameter = -5, kDecoderInternalError = -8;
constexpr int kBitmapBadParameter = -1;
constexpr int kSeekCur = 1;

decltype(&winapk_hwui_image_decoder) g_entry;
decltype(&winapk_hwui_image_decoder_from_copy) g_from_copy;
decltype(&winapk_hwui_bitmap_compress) g_compress;
decltype(&winapk_hwui_bitmap_data_space) g_data_space;

// The graphics DLL is loaded before any app code (aosp_gfx.cpp).
bool load() {
    static const bool loaded = [] {
        HMODULE dll = GetModuleHandleW(L"aosp-hwui.dll");
        if (!dll) return false;
        const auto get = [dll](auto& fn, const char* name) {
            fn = reinterpret_cast<std::decay_t<decltype(fn)>>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
            return fn != nullptr;
        };
        return get(g_entry, "winapk_hwui_image_decoder") &&
               get(g_from_copy, "winapk_hwui_image_decoder_from_copy") &&
               get(g_compress, "winapk_hwui_bitmap_compress") &&
               get(g_data_space, "winapk_hwui_bitmap_data_space");
    }();
    return loaded;
}

template <class Sig>
struct Guest;
template <class R, class... A>
struct Guest<R(A...)> {
    using Fn = R(WINAPK_GUEST_ABI*)(A...);
};

// The rest of the file from where its descriptor is. A pipe or a socket is refused, as on a device.
WINAPK_GUEST_ABI int AImageDecoder_createFromFd(int fd, void** decoder) {
    if (fd <= 0 || !decoder) return kDecoderBadParameter;
    static const auto seek = reinterpret_cast<Guest<int64_t(int, int64_t, int)>::Fn>(mini_bionic_resolve("lseek64"));
    static const auto pread =
        reinterpret_cast<Guest<int64_t(int, void*, size_t, int64_t)>::Fn>(mini_bionic_resolve("pread64"));
    int64_t at = seek(fd, 0, kSeekCur);
    if (at < 0) return kDecoderBadParameter;
    std::vector<uint8_t> bytes;
    for (constexpr size_t kChunk = 1 << 18;;) {
        const size_t have = bytes.size();
        bytes.resize(have + kChunk);
        const int64_t got = pread(fd, bytes.data() + have, kChunk, at);
        bytes.resize(have + static_cast<size_t>(std::max<int64_t>(got, 0)));
        if (got <= 0) break;
        at += got;
    }
    return g_from_copy(bytes.data(), bytes.size(), decoder);
}

// AOSP's stream reads the asset from where it is. Here the decoder has its own copy of the rest of it.
WINAPK_GUEST_ABI int AImageDecoder_createFromAAsset(void* asset, void** decoder) {
    if (!asset || !decoder) return kDecoderBadParameter;
    *decoder = nullptr;
    static const auto buffer =
        reinterpret_cast<Guest<const uint8_t*(void*)>::Fn>(native_asset_resolve("AAsset_getBuffer"));
    static const auto length = reinterpret_cast<Guest<int64_t(void*)>::Fn>(native_asset_resolve("AAsset_getLength64"));
    static const auto left =
        reinterpret_cast<Guest<int64_t(void*)>::Fn>(native_asset_resolve("AAsset_getRemainingLength64"));
    if (!buffer || !length || !left) return kDecoderInternalError;
    const int64_t rest = left(asset);
    return g_from_copy(buffer(asset) + (length(asset) - rest), static_cast<size_t>(rest), decoder);
}

using CompressWrite = bool(WINAPK_GUEST_ABI*)(void* context, const void* bytes, size_t size);

struct Writer {
    void* context;
    CompressWrite write;
};

int write_bytes(void* context, const void* bytes, size_t size) {
    const Writer* w = static_cast<const Writer*>(context);
    return w->write(w->context, bytes, size) ? 1 : 0;
}

WINAPK_GUEST_ABI int AndroidBitmap_compress(const void* info, int32_t data_space, const void* pixels, int32_t format,
                                            int32_t quality, void* context, void* write) {
    if (!info || !pixels || !write || quality < 0 || quality > 100) return kBitmapBadParameter;
    Writer w{context, reinterpret_cast<CompressWrite>(arm64::host_callable(write))};
    return g_compress(info, data_space, pixels, format, quality, &w, write_bytes);
}

WINAPK_GUEST_ABI int32_t AndroidBitmap_getDataSpace(JNIEnv* env, jobject bitmap) {
    if (!env || !bitmap) return 0;  // ADATASPACE_UNKNOWN
    return g_data_space(host_env_of(env), bitmap);
}

// A bitmap's hardware buffer. Bitmap.copy(HARDWARE) and a decode to it give a bitmap in memory
// (hwui_build/patch_src.py), which has none: AOSP's answer for such a bitmap.
WINAPK_GUEST_ABI int AndroidBitmap_getHardwareBuffer(JNIEnv* env, jobject bitmap, void** buffer) {
    if (!env || !bitmap || !buffer) return kBitmapBadParameter;
    *buffer = nullptr;
    return kBitmapBadParameter;
}

}  // namespace

void* ndk_image_decoder_resolve(const char* name) {
    if (std::strncmp(name, "AImageDecoder", 13) != 0 && std::strncmp(name, "AndroidBitmap_", 14) != 0) return nullptr;
    if (!load()) return nullptr;
    const struct {
        const char* name;
        void* fn;
    } own[] = {
#define OWN(name) {#name, reinterpret_cast<void*>(&name)}
        OWN(AImageDecoder_createFromFd), OWN(AImageDecoder_createFromAAsset), OWN(AndroidBitmap_compress),
        OWN(AndroidBitmap_getDataSpace), OWN(AndroidBitmap_getHardwareBuffer),
#undef OWN
    };
    for (const auto& f : own) {
        if (std::strcmp(f.name, name) == 0) return f.fn;
    }
    return g_entry(name);
}

}  // namespace winapk::host

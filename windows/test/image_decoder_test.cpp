// image_decoder_test.cpp -- winapk-image-decoder-test <aosp-hwui.dll> <a scratch folder>: the NDK's AImageDecoder and
// AndroidBitmap_compress (host/ndk_image_decoder.cpp on the graphics DLL's AOSP code) as an app's native code calls
// them, System V, through their exported names. No JVM or window is needed.
//
// Checks: a 4x2 picture compressed to PNG, WebP and JPEG by AndroidBitmap_compress and decoded from a buffer, a
// descriptor and an asset; the header, the alpha flags, a target size, a crop, a sampled size, RGB_565 and
// unpremultiplied output; the errors for what is no image and for wrong arguments; an animated GIF's frames.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <windows.h>

#include "../host/ndk_image_decoder.h"
#include "winapk/guest_abi.h"
#include "winapk/mini_bionic.h"

// ---- the stand-ins ---------------------------------------------------------------------------

namespace {
std::vector<uint8_t> g_asset;
WINAPK_GUEST_ABI const void* asset_buffer(void*) { return g_asset.data(); }
WINAPK_GUEST_ABI int64_t asset_length(void*) { return static_cast<int64_t>(g_asset.size()); }
}  // namespace

struct JNIEnv_;
namespace winapk {
JNIEnv_* host_env_of(JNIEnv_* env) { return env; }
namespace host {
void* native_asset_resolve(const char* name) {
    if (std::strcmp(name, "AAsset_getBuffer") == 0) return reinterpret_cast<void*>(&asset_buffer);
    return reinterpret_cast<void*>(&asset_length);  // the whole of it is left
}
}  // namespace host
}  // namespace winapk

namespace {

int g_failures = 0;

void check(const char* what, bool ok) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    std::fflush(stdout);
    if (!ok) ++g_failures;
}

template <class Sig>
struct Guest;
template <class R, class... A>
struct Guest<R(A...)> {
    using Fn = R(WINAPK_GUEST_ABI*)(A...);
};

template <class Sig>
typename Guest<Sig>::Fn ndk(const char* name) {
    void* fn = winapk::host::ndk_image_decoder_resolve(name);
    if (!fn) {
        std::printf("FAIL %s not found\n", name);
        std::exit(1);
    }
    return reinterpret_cast<typename Guest<Sig>::Fn>(fn);
}

template <class Sig>
typename Guest<Sig>::Fn shim(const char* name) {
    return reinterpret_cast<typename Guest<Sig>::Fn>(winapk::mini_bionic_resolve(name));
}

struct ARect {
    int32_t left, top, right, bottom;
};

struct BitmapInfo {
    uint32_t width, height, stride;
    int32_t format;
    uint32_t flags;
};

constexpr int kSrgb = 142671872;  // ADATASPACE_SRGB
constexpr int kRgba8888 = 1, kRgb565 = 4;
constexpr int kJpeg = 0, kPng = 1, kWebpLossless = 4;

WINAPK_GUEST_ABI bool append(void* context, const void* bytes, size_t size) {
    auto* out = static_cast<std::vector<uint8_t>*>(context);
    out->insert(out->end(), static_cast<const uint8_t*>(bytes), static_cast<const uint8_t*>(bytes) + size);
    return true;
}
WINAPK_GUEST_ABI bool refuse(void*, const void*, size_t) { return false; }

// The left half red, the right half blue at half alpha (premultiplied): R, G, B, A in memory.
const std::vector<uint32_t> kPicture = {0xff0000ff, 0xff0000ff, 0x80800000, 0x80800000,
                                        0xff0000ff, 0xff0000ff, 0x80800000, 0x80800000};

std::vector<uint32_t> decode(void* d, size_t pixels, int* rc) {
    std::vector<uint32_t> out(pixels);
    const size_t stride = ndk<size_t(void*)>("AImageDecoder_getMinimumStride")(d);
    *rc = ndk<int(void*, void*, size_t, size_t)>("AImageDecoder_decodeImage")(d, out.data(), stride, pixels * 4);
    return out;
}

// Two 4x2 frames, red for 100 ms and blue for 250 ms, played three times.
const uint8_t kGif[] = {
    0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x04, 0x00, 0x02, 0x00, 0x81, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x21, 0xff, 0x0b, 0x4e, 0x45, 0x54, 0x53, 0x43, 0x41, 0x50, 0x45, 0x32, 0x2e,
    0x30, 0x03, 0x01, 0x02, 0x00, 0x00, 0x21, 0xf9, 0x04, 0x04, 0x0a, 0x00, 0x00, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x00,
    0x04, 0x00, 0x02, 0x00, 0x00, 0x08, 0x07, 0x00, 0x01, 0x08, 0x1c, 0x28, 0x30, 0x20, 0x00, 0x21, 0xf9, 0x04, 0x05,
    0x19, 0x00, 0x01, 0x00, 0x2c, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x02, 0x00, 0x81, 0x00, 0x00, 0xff, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x07, 0x00, 0x01, 0x08, 0x1c, 0x28, 0x30, 0x20, 0x00, 0x3b};

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3 || !LoadLibraryExA(argv[1], nullptr, LOAD_WITH_ALTERED_SEARCH_PATH)) {
        std::printf("cannot load the graphics DLL (%lu)\n", GetLastError());
        return 2;
    }
    const auto compress =
        ndk<int(const BitmapInfo*, int32_t, const void*, int32_t, int32_t, void*, void*)>("AndroidBitmap_compress");
    const auto from_buffer = ndk<int(const void*, size_t, void**)>("AImageDecoder_createFromBuffer");
    const auto from_fd = ndk<int(int, void**)>("AImageDecoder_createFromFd");
    const auto close_decoder = ndk<void(void*)>("AImageDecoder_delete");
    const auto header = ndk<void*(void*)>("AImageDecoder_getHeaderInfo");
    const auto mime = ndk<const char*(void*)>("AImageDecoderHeaderInfo_getMimeType");
    int rc = 0;

    const BitmapInfo info{4, 2, 16, kRgba8888, 0};
    std::vector<uint8_t> png, webp, jpeg;
    check("compress: PNG",
          compress(&info, kSrgb, kPicture.data(), kPng, 100, &png, reinterpret_cast<void*>(&append)) == 0 &&
                               png.size() > 8 && std::memcmp(png.data(), "\x89PNG", 4) == 0);
    check("compress: lossless WebP",
          compress(&info, kSrgb, kPicture.data(), kWebpLossless, 100, &webp, reinterpret_cast<void*>(&append)) == 0 &&
              webp.size() > 12 && std::memcmp(webp.data() + 8, "WEBP", 4) == 0);
    check("compress: JPEG",
          compress(&info, kSrgb, kPicture.data(), kJpeg, 90, &jpeg, reinterpret_cast<void*>(&append)) == 0 &&
                                jpeg.size() > 2 && jpeg[0] == 0xff && jpeg[1] == 0xd8);
    check("compress: a writer that refuses, no data space, a wrong quality",
          compress(&info, kSrgb, kPicture.data(), kPng, 100, nullptr, reinterpret_cast<void*>(&refuse)) == -2 &&
              compress(&info, 0, kPicture.data(), kPng, 100, &png, reinterpret_cast<void*>(&append)) == -1 &&
              compress(&info, kSrgb, kPicture.data(), kPng, 101, &png, reinterpret_cast<void*>(&append)) == -1);

    void* d = nullptr;
    check("createFromBuffer: the PNG", from_buffer(png.data(), png.size(), &d) == 0 && d);
    if (!d) return 1;
    void* h = header(d);
    check("the header: 4 x 2, image/png, RGBA_8888, premultiplied, sRGB",
          ndk<int32_t(void*)>("AImageDecoderHeaderInfo_getWidth")(h) == 4 &&
              ndk<int32_t(void*)>("AImageDecoderHeaderInfo_getHeight")(h) == 2 && !std::strcmp(mime(h), "image/png") &&
              ndk<int32_t(void*)>("AImageDecoderHeaderInfo_getAndroidBitmapFormat")(h) == kRgba8888 &&
              ndk<int(void*)>("AImageDecoderHeaderInfo_getAlphaFlags")(h) == 0 &&
              ndk<int32_t(void*)>("AImageDecoderHeaderInfo_getDataSpace")(h) == kSrgb);
    check("decodeImage: the pixels back", decode(d, 8, &rc) == kPicture && rc == 0);
    check("decodeImage: too small a buffer", (decode(d, 7, &rc), rc == -5));
    check("setCrop: an ARect by value",
          ndk<int(void*, ARect)>("AImageDecoder_setCrop")(d, ARect{1, 0, 3, 1}) == 0 &&
              decode(d, 2, &rc) == std::vector<uint32_t>{0xff0000ff, 0x80800000} && rc == 0 &&
              ndk<int(void*, ARect)>("AImageDecoder_setCrop")(d, ARect{0, 0, 9, 1}) == -5 &&
              ndk<int(void*, ARect)>("AImageDecoder_setCrop")(d, ARect{0, 0, 0, 0}) == 0);
    const auto set_size = ndk<int(void*, int32_t, int32_t)>("AImageDecoder_setTargetSize");
    std::vector<uint32_t> big = set_size(d, 8, 4) == 0 ? decode(d, 32, &rc) : std::vector<uint32_t>(32);
    check("setTargetSize: twice the size", rc == 0 && big[0] == 0xff0000ff && big[31] == 0x80800000);
    check("setTargetSize: 0 is refused", set_size(d, 0, 4) == -4 && set_size(d, 4, 2) == 0);
    check("setUnpremultipliedRequired",
          ndk<int(void*, bool)>("AImageDecoder_setUnpremultipliedRequired")(d, true) == 0 &&
              (decode(d, 8, &rc)[2] & 0x00ff0000) >= 0x00fe0000 && rc == 0);
    int32_t w = 0, ht = 0;
    check("computeSampledSize", ndk<int(void*, int, int32_t*, int32_t*)>("AImageDecoder_computeSampledSize")(
                                    d, 2, &w, &ht) == 0 && w == 2 && ht == 1);
    check("not animated", !ndk<bool(void*)>("AImageDecoder_isAnimated")(d));
    close_decoder(d);

    check("createFromBuffer: the JPEG to RGB_565", from_buffer(jpeg.data(), jpeg.size(), &d) == 0 && d &&
              !std::strcmp(mime(header(d)), "image/jpeg") &&
              ndk<int(void*)>("AImageDecoderHeaderInfo_getAlphaFlags")(header(d)) == 1 &&
              ndk<int(void*, int32_t)>("AImageDecoder_setAndroidBitmapFormat")(d, kRgb565) == 0 &&
              ndk<size_t(void*)>("AImageDecoder_getMinimumStride")(d) == 8);
    if (d) close_decoder(d);

    const std::string path = std::string(argv[2]) + "\\decode.webp";
    if (FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fwrite("skip", 1, 4, f);
        std::fwrite(webp.data(), 1, webp.size(), f);
        std::fclose(f);
    }
    const int fd = shim<int(const char*, int, int)>("open")(path.c_str(), 0, 0);
    shim<int64_t(int, int64_t, int)>("lseek64")(fd, 4, 0);
    d = nullptr;
    check("createFromFd: from where the descriptor is",
          from_fd(fd, &d) == 0 && d && decode(d, 8, &rc) == kPicture && rc == 0);
    if (d) close_decoder(d);
    shim<int(int)>("close")(fd);
    int ends[2] = {-1, -1};
    shim<int(int*)>("pipe")(ends);
    check("createFromFd: a pipe is refused", from_fd(ends[0], &d) == -5);
    for (int e : ends) shim<int(int)>("close")(e);

    g_asset = png;
    d = nullptr;
    check("createFromAAsset", ndk<int(void*, void**)>("AImageDecoder_createFromAAsset")(&g_asset, &d) == 0 && d &&
                                  decode(d, 8, &rc) == kPicture && rc == 0);
    if (d) close_decoder(d);

    const char text[] = "this is no picture, and long enough to be read as one";
    d = &rc;
    rc = from_buffer(text, sizeof text, &d);
    check("what is no image: UNSUPPORTED_FORMAT, no decoder", rc == -9 && !d);
    check("resultToString", !std::strcmp(ndk<const char*(int)>("AImageDecoder_resultToString")(-9),
                                         "ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT"));
    check("a null argument: BAD_PARAMETER", from_buffer(nullptr, 1, &d) == -5 && from_buffer(text, 1, nullptr) == -5);

    d = nullptr;
    check("an animated GIF", from_buffer(kGif, sizeof kGif, &d) == 0 && d &&
                                 ndk<bool(void*)>("AImageDecoder_isAnimated")(d) &&
                                 ndk<int32_t(void*)>("AImageDecoder_getRepeatCount")(d) == 2);
    if (d) {
        const auto advance = ndk<int(void*)>("AImageDecoder_advanceFrame");
        const auto frame_info = ndk<int(void*, void*)>("AImageDecoder_getFrameInfo");
        const auto duration = ndk<int64_t(void*)>("AImageDecoderFrameInfo_getDuration");
        void* fi = ndk<void*()>("AImageDecoderFrameInfo_create")();
        check("frame 0: red, 100 ms", decode(d, 8, &rc)[0] == 0xff0000ff && rc == 0 && frame_info(d, fi) == 0 &&
                                          duration(fi) == 100000000);
        const ARect r = ndk<ARect(void*)>("AImageDecoderFrameInfo_getFrameRect")(fi);
        check("its rectangle, an ARect returned", r.left == 0 && r.top == 0 && r.right == 4 && r.bottom == 2);
        check("frame 1: blue, 250 ms", advance(d) == 0 && decode(d, 8, &rc)[0] == 0xffff0000 && rc == 0 &&
                                           frame_info(d, fi) == 0 && duration(fi) == 250000000);
        check("then FINISHED, and rewind", advance(d) == -10 && (decode(d, 8, &rc), rc == -10) &&
                                               ndk<int(void*)>("AImageDecoder_rewind")(d) == 0 &&
                                               decode(d, 8, &rc)[0] == 0xff0000ff && rc == 0);
        ndk<void(void*)>("AImageDecoderFrameInfo_delete")(fi);
        close_decoder(d);
    }

    std::printf(g_failures ? "%d FAILED\n" : "ALL PASSED\n", g_failures);
    return g_failures ? 1 : 0;
}

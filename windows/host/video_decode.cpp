// video_decode.cpp -- see video_decode.h.

#include "video_decode.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>

#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mftransform.h>
#include <propvarutil.h>
#include <shlwapi.h>

#include "gpu_video.h"
#include "soft_audio.h"
#include "soft_codecs.h"
#include "webm_demux.h"

// In mfplat since Windows 7; older MinGW headers do not declare it.
STDAPI MFCreateMFByteStreamOnStream(IStream* stream, IMFByteStream** out);

namespace winapk::video {

namespace {

template <typename T>
struct Com {
    T* p = nullptr;
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { reset(); }
    void reset() {
        if (p) p->Release();
        p = nullptr;
    }
    T** operator&() { return &p; }
    T* operator->() { return p; }
    explicit operator bool() const { return p != nullptr; }
};

// Media Foundation is started once for the process; every thread that uses it
// gets COM (a HotSpot thread has none; a second init on a thread that has one
// is harmless).
bool mf_ready() {
    static const bool started = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    return started;
}

// ---- pictures ------------------------------------------------------------------------

// How an uncompressed video media type lays its pictures out.
struct Layout {
    int width = 0, height = 0;    // the coded picture
    int crop_x = 0, crop_y = 0;   // the display aperture inside it
    int crop_w = 0, crop_h = 0;
    int stride = 0;               // bytes per row, 0 = tightly packed
    bool p010 = false;
    int standard = 0;             // a ColorAspects::Standard, never unsaid (effective_standard)
    bool full_range = false;
    int rotation = 0;
};

bool read_layout(IMFMediaType* type, Layout* out) {
    UINT32 w = 0, h = 0;
    if (FAILED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &w, &h)) || w == 0 || h == 0) return false;
    GUID sub = GUID_NULL;
    type->GetGUID(MF_MT_SUBTYPE, &sub);
    out->p010 = sub == MFVideoFormat_P010;
    out->width = static_cast<int>(w);
    out->height = static_cast<int>(h);
    out->crop_x = out->crop_y = 0;
    out->crop_w = out->width;
    out->crop_h = out->height;
    // A decoder codes whole macroblocks (1088 lines for a 1080p stream) and
    // names the visible part in the aperture.
    MFVideoArea area{};
    if (SUCCEEDED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, reinterpret_cast<UINT8*>(&area), sizeof(area),
                                nullptr)) &&
        area.Area.cx > 0 && area.Area.cy > 0 && area.OffsetX.value >= 0 && area.OffsetY.value >= 0 &&
        area.OffsetX.value + area.Area.cx <= out->width && area.OffsetY.value + area.Area.cy <= out->height) {
        out->crop_x = area.OffsetX.value;
        out->crop_y = area.OffsetY.value;
        out->crop_w = area.Area.cx;
        out->crop_h = area.Area.cy;
    }
    UINT32 v = 0;
    out->stride = SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &v)) ? static_cast<int>(static_cast<INT32>(v)) : 0;
    if (out->stride < 0) out->stride = 0;  // NV12 is never bottom-up; a negative value is a type's confusion
    // Unsaid (no matrix, or Media Foundation's "unknown"), the standard follows the picture's size
    // as Android's codecs choose it, the same as for the built-in decoders' pictures. SMPTE 240M,
    // which the conversion has no matrix for, is converted as BT.601.
    int named = 0;
    if (SUCCEEDED(type->GetUINT32(MF_MT_YUV_MATRIX, &v))) {
        switch (v) {
            case MFVideoTransferMatrix_Unknown: break;
            case MFVideoTransferMatrix_BT709: named = ColorAspects::kBt709; break;
            case MFVideoTransferMatrix_BT2020_10:
            case MFVideoTransferMatrix_BT2020_12: named = ColorAspects::kBt2020; break;
            default: named = ColorAspects::kBt601Ntsc; break;
        }
    }
    out->standard = effective_standard(named, out->crop_w, out->crop_h);
    out->full_range = SUCCEEDED(type->GetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, &v)) && v == MFNominalRange_0_255;
    out->rotation = SUCCEEDED(type->GetUINT32(MF_MT_VIDEO_ROTATION, &v)) ? static_cast<int>(v) % 360 : 0;
    if (out->rotation % 90 != 0) out->rotation = 0;
    return true;
}

// The picture of `lay` whose planes are at `luma` and `chroma`, `pitch` bytes a row, converted.
std::shared_ptr<Frame> frame_from_planes(const uint8_t* luma, const uint8_t* chroma, LONG pitch, const Layout& lay) {
    auto f = std::make_shared<Frame>();
    const bool turned = lay.rotation == 90 || lay.rotation == 270;
    f->width = turned ? lay.crop_h : lay.crop_w;
    f->height = turned ? lay.crop_w : lay.crop_h;
    f->argb.resize(static_cast<size_t>(f->width) * f->height);
    const int bpp = lay.p010 ? 2 : 1;
    const uint8_t* y = luma + static_cast<size_t>(lay.crop_y) * pitch + static_cast<size_t>(lay.crop_x) * bpp;
    const uint8_t* uv = chroma + static_cast<size_t>(lay.crop_y / 2) * pitch +
                        static_cast<size_t>(lay.crop_x & ~1) * bpp;
    yuv420_to_argb(y, pitch, uv, pitch, lay.crop_w, lay.crop_h, lay.p010, lay.standard, lay.full_range, lay.rotation,
                   f->argb.data());
    return f;
}

int64_t sample_pts_us(IMFSample* sample) {
    LONGLONG t = 0;
    return SUCCEEDED(sample->GetSampleTime(&t)) ? t / 10 : 0;
}

// A sample's picture, converted; read through `card` when the graphics card decoded it (`*on_gpu`).
std::shared_ptr<Frame> frame_from_sample(IMFSample* sample, const Layout& lay, gpu::Reader* card, bool* on_gpu) {
    {
        Com<IMFMediaBuffer> first;
        Com<IMFDXGIBuffer> dxgi;
        Com<ID3D11Texture2D> texture;
        UINT index = 0;
        if (SUCCEEDED(sample->GetBufferByIndex(0, &first)) && SUCCEEDED(first->QueryInterface(IID_PPV_ARGS(&dxgi))) &&
            SUCCEEDED(dxgi->GetResource(IID_PPV_ARGS(&texture))) && SUCCEEDED(dxgi->GetSubresourceIndex(&index))) {
            std::shared_ptr<Frame> f;
            card->read(texture.p, index, [&](const uint8_t* luma, const uint8_t* chroma, int pitch) {
                f = frame_from_planes(luma, chroma, pitch, lay);
            });
            if (f) f->pts_us = sample_pts_us(sample);
            *on_gpu = true;
            return f;
        }
    }
    Com<IMFMediaBuffer> buf;
    if (FAILED(sample->ConvertToContiguousBuffer(&buf))) return nullptr;
    BYTE* base = nullptr;
    LONG pitch = 0;
    DWORD len = 0;
    Com<IMF2DBuffer> b2;
    const bool two_d = SUCCEEDED(buf->QueryInterface(IID_PPV_ARGS(&b2))) && SUCCEEDED(b2->Lock2D(&base, &pitch));
    if (!two_d) {
        if (FAILED(buf->Lock(&base, nullptr, &len))) return nullptr;
        pitch = lay.stride > 0 ? lay.stride : lay.width * (lay.p010 ? 2 : 1);
        if (len < static_cast<DWORD>(pitch) * lay.height * 3 / 2) {
            buf->Unlock();
            return nullptr;
        }
    } else if (pitch <= 0) {
        b2->Unlock2D();
        return nullptr;
    }
    auto f = frame_from_planes(base, base + static_cast<size_t>(lay.height) * pitch, pitch, lay);
    if (two_d) b2->Unlock2D();
    else buf->Unlock();
    f->pts_us = sample_pts_us(sample);
    return f;
}

// ---- the mime table ---------------------------------------------------------------------

struct Mime {
    const char* mime;
    const GUID& subtype;
};

const Mime kMimes[] = {
    {"video/avc", MFVideoFormat_H264},
    {"video/hevc", MFVideoFormat_HEVC_ES},
    {"video/x-vnd.on2.vp9", MFVideoFormat_VP90},
    {"video/x-vnd.on2.vp8", MFVideoFormat_VP80},
    {"video/av01", MFVideoFormat_AV1},
    {"video/mp4v-es", MFVideoFormat_MP4V},
    {"video/3gpp", MFVideoFormat_H263},
    {"video/mpeg2", MFVideoFormat_MPEG2},
};

const Mime* mime_entry(const std::string& mime) {
    for (const Mime& m : kMimes) {
        if (mime == m.mime) return &m;
    }
    return nullptr;
}

// A synchronous decoder MFT for the subtype: Windows' own, which decodes on
// the graphics card when it is given one (use_gpu). The card makers' own
// MFTs are asynchronous, with an event-driven protocol, and not used.
bool create_decoder(const GUID& category, const GUID& subtype, IMFTransform** out) {
    MFT_REGISTER_TYPE_INFO in{category == MFT_CATEGORY_AUDIO_DECODER ? MFMediaType_Audio : MFMediaType_Video, subtype};
    IMFActivate** acts = nullptr;
    UINT32 n = 0;
    if (FAILED(MFTEnumEx(category, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER, &in, nullptr, &acts, &n)) ||
        !acts) {
        return false;
    }
    bool ok = false;
    for (UINT32 i = 0; i < n; ++i) {
        if (!ok && SUCCEEDED(acts[i]->ActivateObject(IID_PPV_ARGS(out)))) ok = true;
        acts[i]->Release();
    }
    CoTaskMemFree(acts);
    return ok;
}

// Gives the decoder the graphics card. It then decodes there what the card
// can and in software the rest, stream by stream.
bool use_gpu(IMFTransform* mft) {
    Com<IMFAttributes> attrs;
    UINT32 aware = 0;
    if (FAILED(mft->GetAttributes(&attrs)) || !attrs || FAILED(attrs->GetUINT32(MF_SA_D3D11_AWARE, &aware)) || !aware)
        return false;
    IMFDXGIDeviceManager* manager = gpu::device().manager;
    return manager && SUCCEEDED(mft->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(manager)));
}

}  // namespace

// ---- supported_mimes ---------------------------------------------------------------------

namespace {

// The video mimes Media Foundation has a decoder for, probed once.
const std::vector<std::string>& mf_mimes() {
    static const std::vector<std::string> mimes = [] {
        std::vector<std::string> found;
        if (!mf_ready()) return found;
        for (const Mime& m : kMimes) {
            Com<IMFTransform> mft;
            if (create_decoder(MFT_CATEGORY_VIDEO_DECODER, m.subtype, &mft)) found.push_back(m.mime);
        }
        return found;
    }();
    return mimes;
}

}  // namespace

bool media_foundation_decodes(const std::string& mime) {
    const std::vector<std::string>& mf = mf_mimes();
    return std::find(mf.begin(), mf.end(), mime) != mf.end();
}

bool decodes_on_gpu(const std::string& mime) { return media_foundation_decodes(mime) && gpu::decodes(mime); }

const std::vector<std::string>& supported_mimes() {
    static const std::vector<std::string> mimes = [] {
        std::vector<std::string> found = mf_mimes();
        // The built-in software decoders take what Media Foundation lacks.
        std::string soft_only;
        for (const std::string& m : soft::video_mimes()) {
            if (std::find(found.begin(), found.end(), m) != found.end()) continue;
            found.push_back(m);
            soft_only += " " + m;
        }
        if (!soft_only.empty()) {
            std::fprintf(stderr, "[media] built-in video decoders, Media Foundation has none:%s\n", soft_only.c_str());
        }
        return found;
    }();
    return mimes;
}

// ---- Decoder -----------------------------------------------------------------------------

struct Decoder::Impl {
    // A software decoder (soft_codecs.h) where Media Foundation has none for
    // the mime or refused the stream; `mft` is null then.
    std::unique_ptr<soft::VideoDecoder> soft;
    Com<IMFTransform> mft;
    Layout layout;
    std::vector<uint8_t> csd;  // sent ahead of the next access unit
    bool csd_pending = true;
    bool provides_samples = false;
    DWORD out_size = 0, out_align = 0;
    std::vector<std::shared_ptr<Frame>> ready;  // oldest first
    bool eos_marker = false;
    std::string mime;
    bool any_picture = false;  // Media Foundation's decoder has given one
    int width = 0, height = 0;  // as opened
    ID3D11Device* card = nullptr;  // the graphics card the decoder was given, or null
    gpu::Reader reader;

    // The decoder's output type: NV12 first, P010 (10-bit) when that is all
    // it offers.
    bool choose_output() {
        for (int pass = 0; pass < 2; ++pass) {
            const GUID& want = pass == 0 ? MFVideoFormat_NV12 : MFVideoFormat_P010;
            for (DWORD i = 0;; ++i) {
                Com<IMFMediaType> t;
                if (FAILED(mft->GetOutputAvailableType(0, i, &t))) break;
                GUID sub = GUID_NULL;
                if (FAILED(t->GetGUID(MF_MT_SUBTYPE, &sub)) || sub != want) continue;
                if (FAILED(mft->SetOutputType(0, t.p, 0))) continue;
                Com<IMFMediaType> cur;
                if (FAILED(mft->GetOutputCurrentType(0, &cur)) || !read_layout(cur.p, &layout)) return false;
                MFT_OUTPUT_STREAM_INFO info{};
                if (FAILED(mft->GetOutputStreamInfo(0, &info))) return false;
                provides_samples =
                    (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
                out_size = info.cbSize;
                out_align = info.cbAlignment;
                return true;
            }
        }
        return false;
    }

    // Everything the decoder has ready.
    void drain() {
        for (;;) {
            MFT_OUTPUT_DATA_BUFFER ob{};
            Com<IMFSample> own;
            if (!provides_samples) {
                Com<IMFMediaBuffer> mb;
                if (FAILED(MFCreateSample(&own)) ||
                    FAILED(MFCreateAlignedMemoryBuffer(out_size, out_align ? out_align : MF_16_BYTE_ALIGNMENT, &mb)) ||
                    FAILED(own->AddBuffer(mb.p))) {
                    return;
                }
                ob.pSample = own.p;
            }
            DWORD status = 0;
            const HRESULT hr = mft->ProcessOutput(0, 1, &ob, &status);
            if (ob.pEvents) ob.pEvents->Release();
            if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
                // A new resolution (or the first real one): renegotiate and go on.
                if (ob.pSample && !own) ob.pSample->Release();
                if (!choose_output()) return;
                continue;
            }
            if (FAILED(hr)) {  // MF_E_TRANSFORM_NEED_MORE_INPUT, or a real error
                if (ob.pSample && !own) ob.pSample->Release();
                return;
            }
            if (ob.pSample) {
                bool on_gpu = false;
                if (auto f = frame_from_sample(ob.pSample, layout, &reader, &on_gpu)) {
                    if (!any_picture) {
                        std::fprintf(stderr, "[media] %s: decoding %s\n", mime.c_str(),
                                     on_gpu ? "on the graphics card" : "in software (Media Foundation)");
                    }
                    ready.push_back(std::move(f));
                    any_picture = true;
                }
                if (!own) ob.pSample->Release();
            }
        }
    }
};

Decoder::Decoder(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Decoder::~Decoder() = default;

std::unique_ptr<Decoder> Decoder::open(const std::string& mime, int width, int height, const std::vector<uint8_t>& csd0,
                                       const std::vector<uint8_t>& csd1) {
    if (auto impl = open_mf(mime, width, height, csd0, csd1)) return std::unique_ptr<Decoder>(new Decoder(std::move(impl)));
    // No Media Foundation decoder, or one that refused the stream: a built-in
    // one, as Android falls back from a hardware codec to c2.android's.
    auto soft = soft::open_video(mime);
    if (!soft) return nullptr;
    std::fprintf(stderr, "[media] %s: decoding with %s\n", mime.c_str(), soft->name());
    auto impl = std::make_unique<Impl>();
    impl->soft = std::move(soft);
    impl->layout.crop_w = width;
    impl->layout.crop_h = height;
    return std::unique_ptr<Decoder>(new Decoder(std::move(impl)));
}

// Media Foundation's decoder for the stream, or null.
std::unique_ptr<Decoder::Impl> Decoder::open_mf(const std::string& mime, int width, int height,
                                                const std::vector<uint8_t>& csd0, const std::vector<uint8_t>& csd1) {
    const Mime* m = mime_entry(mime);
    if (!m || !mf_ready()) return nullptr;
    auto impl = std::make_unique<Impl>();
    impl->mime = mime;
    if (!create_decoder(MFT_CATEGORY_VIDEO_DECODER, m->subtype, &impl->mft)) return nullptr;
    impl->width = width;
    impl->height = height;
    if (use_gpu(impl->mft.p)) impl->card = gpu::device().device;
    Com<IMFMediaType> in;
    if (FAILED(MFCreateMediaType(&in)) || FAILED(in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) ||
        FAILED(in->SetGUID(MF_MT_SUBTYPE, m->subtype))) {
        return nullptr;
    }
    if (width > 0 && height > 0) MFSetAttributeSize(in.p, MF_MT_FRAME_SIZE, width, height);
    impl->csd = csd0;
    impl->csd.insert(impl->csd.end(), csd1.begin(), csd1.end());
    if (!impl->csd.empty()) in->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, impl->csd.data(), static_cast<UINT32>(impl->csd.size()));
    if (FAILED(impl->mft->SetInputType(0, in.p, 0)) || !impl->choose_output()) return nullptr;
    impl->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    impl->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    return impl;
}

bool Decoder::decode(const uint8_t* au, size_t size, int64_t pts_us, bool eos) {
    if (impl_->card && FAILED(impl_->card->GetDeviceRemovedReason())) {
        // Windows took the card away (a driver update, a reset), and with it what the decoder held: a new
        // decoder, whose pictures begin at the stream's next key frame.
        if (auto fresh = open_mf(impl_->mime, impl_->width, impl_->height, impl_->csd, {})) impl_ = std::move(fresh);
    }
    Impl& d = *impl_;
    if (d.soft) {
        const size_t before = d.ready.size();
        const bool ok = d.soft->decode(au, au ? size : 0, pts_us, &d.ready);
        if (eos) {
            d.soft->drain(&d.ready);
            d.eos_marker = true;
        }
        if (d.ready.size() > before) {  // width() and height(): the newest picture's
            d.layout.crop_w = d.ready.back()->width;
            d.layout.crop_h = d.ready.back()->height;
        }
        return ok;
    }
    if (au && size) {
        // The parameter sets go in-band ahead of the first access unit (and
        // again after a flush), which every Annex-B decoder takes; for the
        // codecs without any, csd is empty.
        const size_t head = d.csd_pending ? d.csd.size() : 0;
        Com<IMFSample> sample;
        Com<IMFMediaBuffer> mb;
        BYTE* p = nullptr;
        if (FAILED(MFCreateSample(&sample)) || FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(head + size), &mb)) ||
            FAILED(mb->Lock(&p, nullptr, nullptr))) {
            return false;
        }
        if (head) std::memcpy(p, d.csd.data(), head);
        std::memcpy(p + head, au, size);
        mb->Unlock();
        mb->SetCurrentLength(static_cast<DWORD>(head + size));
        sample->AddBuffer(mb.p);
        sample->SetSampleTime(pts_us * 10);
        d.csd_pending = false;
        HRESULT hr = d.mft->ProcessInput(0, sample.p, 0);
        for (int tries = 0; hr == MF_E_NOTACCEPTING && tries < 8; ++tries) {
            d.drain();  // full: make room, then offer it again
            hr = d.mft->ProcessInput(0, sample.p, 0);
        }
        if (FAILED(hr)) {
            // A decoder that refuses the stream before its first picture (a
            // codec pack's decoder that wants hardware this PC lacks): the
            // built-in one takes over from this access unit, a key frame.
            if (d.any_picture) return false;
            auto soft = soft::open_video(d.mime);
            if (!soft) return false;
            std::fprintf(stderr, "[media] %s: Media Foundation refused the stream, decoding with %s\n", d.mime.c_str(),
                         soft->name());
            d.mft.reset();
            d.soft = std::move(soft);
            return decode(au, size, pts_us, eos);
        }
        d.drain();
    }
    if (eos) {
        d.mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        d.mft->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        d.drain();
        d.eos_marker = true;
    }
    return true;
}

std::shared_ptr<Frame> Decoder::poll(bool* eos) {
    Impl& d = *impl_;
    *eos = false;
    if (!d.ready.empty()) {
        std::shared_ptr<Frame> f = std::move(d.ready.front());
        d.ready.erase(d.ready.begin());
        return f;
    }
    if (d.eos_marker) {
        d.eos_marker = false;
        *eos = true;
    }
    return nullptr;
}

void Decoder::flush() {
    Impl& d = *impl_;
    if (d.soft) {
        d.soft->flush();
        d.ready.clear();
        d.eos_marker = false;
        return;
    }
    d.mft->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
    d.ready.clear();
    d.eos_marker = false;
    d.csd_pending = true;
    d.mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
}

int Decoder::width() const {
    const Layout& l = impl_->layout;
    return (l.rotation == 90 || l.rotation == 270) ? l.crop_h : l.crop_w;
}
int Decoder::height() const {
    const Layout& l = impl_->layout;
    return (l.rotation == 90 || l.rotation == 270) ? l.crop_w : l.crop_h;
}

// ---- AudioDecoder ------------------------------------------------------------------------

struct AudioDecoder::Impl {
    // Opus has no Media Foundation decoder: libopus decodes it (soft_codecs.h).
    std::unique_ptr<soft::OpusDecoder> opus;
    // The decoders that need no library of their own (soft_audio.h): G.711 (10 A-law, 11
    // mu-law), raw PCM (12) and Vorbis (13).
    int soft_format = 0;
    soft::RawPcm raw;
    std::unique_ptr<soft::VorbisDecoder> vorbis;
    Com<IMFTransform> mft;
    int rate = 0, channels = 0;
    bool provides_samples = false;
    DWORD out_size = 0, out_align = 0;

    bool choose_output() {
        for (DWORD i = 0;; ++i) {
            Com<IMFMediaType> t;
            if (FAILED(mft->GetOutputAvailableType(0, i, &t))) return false;
            GUID sub = GUID_NULL;
            UINT32 bits = 0;
            if (FAILED(t->GetGUID(MF_MT_SUBTYPE, &sub)) || sub != MFAudioFormat_PCM ||
                FAILED(t->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits)) || bits != 16 ||
                FAILED(mft->SetOutputType(0, t.p, 0))) {
                continue;
            }
            UINT32 r = 0, c = 0;
            t->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &r);
            t->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &c);
            rate = static_cast<int>(r);
            channels = static_cast<int>(c);
            MFT_OUTPUT_STREAM_INFO info{};
            if (FAILED(mft->GetOutputStreamInfo(0, &info))) return false;
            provides_samples =
                (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
            out_size = info.cbSize ? info.cbSize : 65536;
            out_align = info.cbAlignment;
            return rate > 0 && channels > 0;
        }
    }

    void drain(std::vector<int16_t>* out) {
        for (;;) {
            MFT_OUTPUT_DATA_BUFFER ob{};
            Com<IMFSample> own;
            if (!provides_samples) {
                Com<IMFMediaBuffer> mb;
                if (FAILED(MFCreateSample(&own)) ||
                    FAILED(MFCreateAlignedMemoryBuffer(out_size, out_align ? out_align : MF_16_BYTE_ALIGNMENT, &mb)) ||
                    FAILED(own->AddBuffer(mb.p))) {
                    return;
                }
                ob.pSample = own.p;
            }
            DWORD status = 0;
            const HRESULT hr = mft->ProcessOutput(0, 1, &ob, &status);
            if (ob.pEvents) ob.pEvents->Release();
            if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
                if (ob.pSample && !own) ob.pSample->Release();
                if (!choose_output()) return;
                continue;
            }
            if (FAILED(hr)) {
                if (ob.pSample && !own) ob.pSample->Release();
                return;
            }
            if (ob.pSample) {
                Com<IMFMediaBuffer> buf;
                BYTE* p = nullptr;
                DWORD len = 0;
                if (SUCCEEDED(ob.pSample->ConvertToContiguousBuffer(&buf)) && SUCCEEDED(buf->Lock(&p, nullptr, &len))) {
                    const size_t n = len / 2;
                    const size_t at = out->size();
                    out->resize(at + n);
                    std::memcpy(out->data() + at, p, n * 2);
                    buf->Unlock();
                }
                if (!own) ob.pSample->Release();
            }
        }
    }
};

AudioDecoder::AudioDecoder(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
AudioDecoder::~AudioDecoder() = default;

namespace {

// The audio decoders by MediaCodec.java's format numbers. subtype: Media
// Foundation's decoder, which a Windows edition may lack; null: built in.
struct AudioMime {
    int id;
    const char* mime;
    const GUID* subtype;
};
const AudioMime kAudioMimes[] = {
    {1, "audio/mp4a-latm", &MFAudioFormat_AAC},
    {2, "audio/mpeg", &MFAudioFormat_MP3},
    {3, "audio/opus", nullptr},
    {10, "audio/g711-alaw", nullptr},
    {11, "audio/g711-mlaw", nullptr},
    {12, "audio/raw", nullptr},
    {13, "audio/vorbis", nullptr},
};

}  // namespace

const std::vector<std::string>& supported_audio_mimes() {
    static const std::vector<std::string> mimes = [] {
        std::vector<std::string> found;
        for (const AudioMime& m : kAudioMimes) {
            Com<IMFTransform> mft;
            if (!m.subtype || (mf_ready() && create_decoder(MFT_CATEGORY_AUDIO_DECODER, *m.subtype, &mft)))
                found.push_back(m.mime);
        }
        return found;
    }();
    return mimes;
}

int audio_format_of(const std::string& mime) {
    const std::vector<std::string>& mimes = supported_audio_mimes();
    if (std::find(mimes.begin(), mimes.end(), mime) == mimes.end()) return 0;
    for (const AudioMime& m : kAudioMimes) {
        if (mime == m.mime) return m.id;
    }
    return 0;
}

std::unique_ptr<AudioDecoder> AudioDecoder::open(int format_id, int sample_rate, int channels,
                                                 const std::vector<uint8_t>& csd0) {
    if (format_id == 3) {  // Opus: always 48 kHz out, the channels its OpusHead (csd-0) names
        auto opus = soft::OpusDecoder::open(csd0, channels);
        if (!opus) return nullptr;
        auto impl = std::make_unique<Impl>();
        impl->rate = soft::OpusDecoder::kSampleRate;
        impl->channels = opus->channels();
        impl->opus = std::move(opus);
        return std::unique_ptr<AudioDecoder>(new AudioDecoder(std::move(impl)));
    }
    if (format_id == 13) {  // Vorbis: the rate and channels its identification header (csd-0) names
        auto vorbis = soft::VorbisDecoder::open(csd0);
        if (!vorbis) return nullptr;
        auto impl = std::make_unique<Impl>();
        impl->soft_format = format_id;
        impl->rate = vorbis->sample_rate();
        impl->channels = vorbis->channels();
        impl->vorbis = std::move(vorbis);
        return std::unique_ptr<AudioDecoder>(new AudioDecoder(std::move(impl)));
    }
    if (format_id >= 10 && format_id <= 12) {  // G.711 and raw PCM: the sound the format says
        if (sample_rate <= 0 || channels <= 0) return nullptr;
        auto impl = std::make_unique<Impl>();
        impl->soft_format = format_id;
        impl->rate = sample_rate;
        impl->channels = channels;
        return std::unique_ptr<AudioDecoder>(new AudioDecoder(std::move(impl)));
    }
    if ((format_id != 1 && format_id != 2) || sample_rate <= 0 || channels <= 0 || !mf_ready()) return nullptr;
    const GUID& subtype = format_id == 1 ? MFAudioFormat_AAC : MFAudioFormat_MP3;
    auto impl = std::make_unique<Impl>();
    if (!create_decoder(MFT_CATEGORY_AUDIO_DECODER, subtype, &impl->mft)) return nullptr;
    Com<IMFMediaType> in;
    if (FAILED(MFCreateMediaType(&in)) || FAILED(in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)) ||
        FAILED(in->SetGUID(MF_MT_SUBTYPE, subtype)) ||
        FAILED(in->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, static_cast<UINT32>(sample_rate))) ||
        FAILED(in->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, static_cast<UINT32>(channels)))) {
        return nullptr;
    }
    if (format_id == 1) {
        // Raw AAC access units (no ADTS). The AAC decoder reads the stream's
        // AudioSpecificConfig from MF_MT_USER_DATA after the 12 bytes of
        // HEAACWAVEINFO that follow its WAVEFORMATEX: payload type, profile
        // level indication, structure type, two reserved fields.
        std::vector<uint8_t> user(12, 0);
        user[2] = 0xfe;  // wAudioProfileLevelIndication: unknown
        user.insert(user.end(), csd0.begin(), csd0.end());
        in->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);
        in->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0xfe);
        in->SetBlob(MF_MT_USER_DATA, user.data(), static_cast<UINT32>(user.size()));
    }
    if (FAILED(impl->mft->SetInputType(0, in.p, 0)) || !impl->choose_output()) return nullptr;
    impl->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    impl->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    return std::unique_ptr<AudioDecoder>(new AudioDecoder(std::move(impl)));
}

std::vector<int16_t> AudioDecoder::decode(const uint8_t* au, size_t size, bool eos) {
    Impl& d = *impl_;
    if (d.opus) return d.opus->decode(au, size);  // one packet in, its PCM out: nothing is held back
    if (d.soft_format) {  // likewise
        if (!au || !size) return {};
        if (d.vorbis) return d.vorbis->decode(au, size);
        if (d.soft_format == 12) return d.raw.decode(au, size);
        return soft::g711_decode(au, size, d.soft_format == 10);
    }
    std::vector<int16_t> pcm;
    if (au && size) {
        Com<IMFSample> sample;
        Com<IMFMediaBuffer> mb;
        BYTE* p = nullptr;
        if (FAILED(MFCreateSample(&sample)) || FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(size), &mb)) ||
            FAILED(mb->Lock(&p, nullptr, nullptr))) {
            return pcm;
        }
        std::memcpy(p, au, size);
        mb->Unlock();
        mb->SetCurrentLength(static_cast<DWORD>(size));
        sample->AddBuffer(mb.p);
        HRESULT hr = d.mft->ProcessInput(0, sample.p, 0);
        for (int tries = 0; hr == MF_E_NOTACCEPTING && tries < 8; ++tries) {
            d.drain(&pcm);
            hr = d.mft->ProcessInput(0, sample.p, 0);
        }
        d.drain(&pcm);
    }
    if (eos) {
        d.mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        d.mft->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        d.drain(&pcm);
    }
    return pcm;
}

void AudioDecoder::flush() {
    Impl& d = *impl_;
    if (d.opus) {
        d.opus->flush();
        return;
    }
    if (d.soft_format) {
        if (d.vorbis) d.vorbis->flush();
        d.raw.flush();
        return;
    }
    d.mft->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
    d.mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
}

int AudioDecoder::sample_rate() const { return impl_->rate; }
int AudioDecoder::channels() const { return impl_->channels; }

// ---- Source ------------------------------------------------------------------------------

struct Source::Impl {
    Com<IMFSourceReader> reader;
    Com<IStream> memory;  // keeps a memory source's bytes alive
    bool decode_video = true;
    bool video = false, audio = false;
    bool no_video_stream = false;  // the source has none: no other reader would find one
    bool video_done = false, audio_done = false;
    Layout layout;
    std::string mime;
    std::vector<uint8_t> csd;
    int rate = 0, channels = 0;
    int64_t duration_us = 0;
    gpu::Reader card;

    static constexpr DWORD kVideo = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    static constexpr DWORD kAudio = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);

    bool setup() {
        reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        Com<IMFMediaType> native;
        if (SUCCEEDED(reader->GetNativeMediaType(kVideo, 0, &native))) {
            if (decode_video) {
                // NV12, the decoders' own output; P010 for 10-bit streams
                // whose decoder offers nothing else.
                for (int pass = 0; pass < 2 && !video; ++pass) {
                    Com<IMFMediaType> want;
                    if (FAILED(MFCreateMediaType(&want)) || FAILED(want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) ||
                        FAILED(want->SetGUID(MF_MT_SUBTYPE, pass == 0 ? MFVideoFormat_NV12 : MFVideoFormat_P010))) {
                        break;
                    }
                    video = SUCCEEDED(reader->SetCurrentMediaType(kVideo, nullptr, want.p)) && read_video_type();
                }
            } else {
                GUID sub = GUID_NULL;
                native->GetGUID(MF_MT_SUBTYPE, &sub);
                for (const Mime& m : kMimes) {
                    if (m.subtype == sub) mime = m.mime;
                }
                UINT32 n = 0;
                if (!mime.empty() && SUCCEEDED(native->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &n)) && n) {
                    csd.resize(n);
                    native->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, csd.data(), n, nullptr);
                }
                video = !mime.empty() && read_layout(native.p, &layout);
            }
            if (video) reader->SetStreamSelection(kVideo, TRUE);
        } else {
            no_video_stream = true;
        }
        Com<IMFMediaType> want, got;
        if (SUCCEEDED(MFCreateMediaType(&want)) && SUCCEEDED(want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)) &&
            SUCCEEDED(want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float)) &&
            SUCCEEDED(reader->SetCurrentMediaType(kAudio, nullptr, want.p)) &&
            SUCCEEDED(reader->GetCurrentMediaType(kAudio, &got))) {
            UINT32 r = 0, c = 0;
            got->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &r);
            got->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &c);
            rate = static_cast<int>(r);
            channels = static_cast<int>(c);
            audio = rate > 0 && channels > 0 && SUCCEEDED(reader->SetStreamSelection(kAudio, TRUE));
        }
        PROPVARIANT var;
        PropVariantInit(&var);
        if (SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION,
                                                       &var)) &&
            var.vt == VT_UI8) {
            duration_us = static_cast<int64_t>(var.uhVal.QuadPart / 10);
        }
        PropVariantClear(&var);
        video_done = !video;
        audio_done = !audio;
        find_indices();
        return video || audio;
    }

    bool read_video_type() {
        Com<IMFMediaType> cur;
        return SUCCEEDED(reader->GetCurrentMediaType(kVideo, &cur)) && read_layout(cur.p, &layout);
    }

    // One sample of `stream` (ANY for whichever comes first) into `out`.
    bool read(DWORD stream, Packet* out) {
        for (;;) {
            if (video_done && audio_done) {
                out->kind = Packet::kEnd;
                return true;
            }
            if (stream == kVideo && video_done) {
                out->kind = Packet::kEnd;
                return true;
            }
            if (stream == kAudio && audio_done) {
                out->kind = Packet::kEnd;
                return true;
            }
            DWORD index = 0, flags = 0;
            LONGLONG ts = 0;
            Com<IMFSample> sample;
            if (FAILED(reader->ReadSample(stream, 0, &index, &flags, &ts, &sample))) return false;
            if (flags & MF_SOURCE_READERF_ERROR) return false;
            const bool is_video = video && index == video_index;
            if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
                if (is_video && decode_video) read_video_type();
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                if (is_video) video_done = true;
                else audio_done = true;
            }
            if (!sample) continue;
            out->pts_us = ts / 10;
            if (is_video) {
                out->kind = Packet::kVideo;
                if (decode_video) {
                    bool on_gpu = false;
                    out->frame = frame_from_sample(sample.p, layout, &card, &on_gpu);
                    if (!out->frame) continue;
                    out->frame->pts_us = out->pts_us;
                } else {
                    Com<IMFMediaBuffer> buf;
                    BYTE* p = nullptr;
                    DWORD len = 0;
                    if (FAILED(sample->ConvertToContiguousBuffer(&buf)) || FAILED(buf->Lock(&p, nullptr, &len))) continue;
                    out->data.assign(p, p + len);
                    buf->Unlock();
                }
                return true;
            }
            out->kind = Packet::kAudio;
            Com<IMFMediaBuffer> buf;
            BYTE* p = nullptr;
            DWORD len = 0;
            if (FAILED(sample->ConvertToContiguousBuffer(&buf)) || FAILED(buf->Lock(&p, nullptr, &len))) continue;
            out->pcm.assign(reinterpret_cast<const float*>(p), reinterpret_cast<const float*>(p) + len / 4);
            buf->Unlock();
            return true;
        }
    }

    // The reader numbers streams as the file does; ReadSample reports that
    // number, not the FIRST_* alias it was asked for.
    DWORD video_index = 0xffffffffu, audio_index = 0xffffffffu;
    void find_indices() {
        for (DWORD i = 0;; ++i) {
            Com<IMFMediaType> t;
            if (FAILED(reader->GetNativeMediaType(i, 0, &t))) break;
            GUID major = GUID_NULL;
            t->GetGUID(MF_MT_MAJOR_TYPE, &major);
            if (major == MFMediaType_Video && video_index == 0xffffffffu) video_index = i;
            if (major == MFMediaType_Audio && audio_index == 0xffffffffu) audio_index = i;
        }
    }
};

Source::Source(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Source::~Source() = default;

// Gives the reader's decoder the graphics card; false without one. Its processing on the card is the advanced
// one: the reader refuses ENABLE_VIDEO_PROCESSING beside a device.
static bool read_on_gpu(IMFAttributes* attrs) {
    IMFDXGIDeviceManager* manager = gpu::device().manager;
    return manager && SUCCEEDED(attrs->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, manager)) &&
           SUCCEEDED(attrs->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE));
}

std::unique_ptr<Source> Source::open(const std::wstring& path_or_url, bool decode_video) {
    if (!mf_ready()) return nullptr;
    // On the graphics card, then without it for a stream the reader cannot set up there. A source with no
    // video stream (a song, a radio URL) is the first reader's: a second would only open and parse it again.
    for (bool on_gpu : {true, false}) {
        auto impl = std::make_unique<Impl>();
        impl->decode_video = decode_video;
        Com<IMFAttributes> attrs;
        if (FAILED(MFCreateAttributes(&attrs, 2))) return nullptr;
        if (on_gpu && !(decode_video && read_on_gpu(attrs.p))) continue;
        // The colour converter and deinterlacer the reader inserts when a stream's
        // decoder cannot give NV12 itself.
        if (!on_gpu) attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        if (SUCCEEDED(MFCreateSourceReaderFromURL(path_or_url.c_str(), attrs.p, &impl->reader)) && impl->setup() &&
            (impl->video || !on_gpu || impl->no_video_stream))
            return std::unique_ptr<Source>(new Source(std::move(impl)));
    }
    return nullptr;
}

std::unique_ptr<Source> Source::open(std::vector<uint8_t> bytes, bool decode_video) {
    if (bytes.empty() || !mf_ready()) return nullptr;
    for (bool on_gpu : {true, false}) {
        auto impl = std::make_unique<Impl>();
        impl->decode_video = decode_video;
        Com<IMFAttributes> attrs;
        if (FAILED(MFCreateAttributes(&attrs, 2))) return nullptr;
        if (on_gpu && !(decode_video && read_on_gpu(attrs.p))) continue;
        if (!on_gpu) attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
        // SHCreateMemStream copies the bytes.
        impl->memory.p = SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size()));
        Com<IMFByteStream> stream;
        if (!impl->memory || FAILED(MFCreateMFByteStreamOnStream(impl->memory.p, &stream))) return nullptr;
        if (SUCCEEDED(MFCreateSourceReaderFromByteStream(stream.p, attrs.p, &impl->reader)) && impl->setup() &&
            (impl->video || !on_gpu || impl->no_video_stream))
            return std::unique_ptr<Source>(new Source(std::move(impl)));
    }
    return nullptr;
}

bool Source::has_video() const { return impl_->video; }
bool Source::has_audio() const { return impl_->audio; }
int Source::width() const {
    const Layout& l = impl_->layout;
    return (l.rotation == 90 || l.rotation == 270) ? l.crop_h : l.crop_w;
}
int Source::height() const {
    const Layout& l = impl_->layout;
    return (l.rotation == 90 || l.rotation == 270) ? l.crop_w : l.crop_h;
}
int Source::rotation() const { return impl_->layout.rotation; }
int64_t Source::duration_us() const { return impl_->duration_us; }
int Source::audio_rate() const { return impl_->rate; }
int Source::audio_channels() const { return impl_->channels; }
const std::string& Source::video_mime() const { return impl_->mime; }
const std::vector<uint8_t>& Source::video_csd() const { return impl_->csd; }

bool Source::read(Packet* out) { return impl_->read(static_cast<DWORD>(MF_SOURCE_READER_ANY_STREAM), out); }
bool Source::read_video(Packet* out) { return impl_->read(Impl::kVideo, out); }
bool Source::read_audio(Packet* out) { return impl_->read(Impl::kAudio, out); }

bool Source::seek(int64_t us) {
    PROPVARIANT var;
    PropVariantInit(&var);
    var.vt = VT_I8;
    var.hVal.QuadPart = us < 0 ? 0 : us * 10;
    const bool ok = SUCCEEDED(impl_->reader->SetCurrentPosition(GUID_NULL, var));
    PropVariantClear(&var);
    if (ok) {
        impl_->video_done = !impl_->video;
        impl_->audio_done = !impl_->audio;
    }
    return ok;
}

// ---- Demuxer -----------------------------------------------------------------------------

namespace {

bool starts_with_start_code(const std::vector<uint8_t>& d) {
    return d.size() >= 4 && d[0] == 0 && d[1] == 0 && (d[2] == 1 || (d[2] == 0 && d[3] == 1));
}

// Four-byte NAL lengths to start codes, in place, when that is what the data
// is. Media Foundation's MPEG-4 source already delivers start codes; this is
// for a source that passes the container's own form through.
void to_annexb(std::vector<uint8_t>* d) {
    if (d->size() < 5 || starts_with_start_code(*d)) return;
    size_t i = 0;
    while (i + 4 <= d->size()) {
        const size_t n = (static_cast<size_t>((*d)[i]) << 24) | ((*d)[i + 1] << 16) | ((*d)[i + 2] << 8) | (*d)[i + 3];
        if (n == 0 || n > d->size() - i - 4) return;  // not length-prefixed after all
        i += 4 + n;
    }
    if (i != d->size()) return;
    for (i = 0; i < d->size();) {
        const size_t n = (static_cast<size_t>((*d)[i]) << 24) | ((*d)[i + 1] << 16) | ((*d)[i + 2] << 8) | (*d)[i + 3];
        (*d)[i] = (*d)[i + 1] = (*d)[i + 2] = 0;
        (*d)[i + 3] = 1;
        i += 4 + n;
    }
}

// An H.264 sequence header (Annex-B) split as Android does: the SPS in csd0,
// the PPS in csd1, each with a four-byte start code.
void split_avc_header(const std::vector<uint8_t>& h, std::vector<uint8_t>* csd0, std::vector<uint8_t>* csd1) {
    auto code_at = [&](size_t i) { return i + 3 <= h.size() && h[i] == 0 && h[i + 1] == 0 && h[i + 2] == 1; };
    size_t i = 0;
    while (i < h.size() && !code_at(i)) ++i;
    while (i < h.size()) {
        const size_t begin = i + 3;
        size_t end = begin;
        while (end < h.size() && !code_at(end)) ++end;
        size_t stop = end;
        if (end < h.size()) {
            while (stop > begin && h[stop - 1] == 0) --stop;  // the next code's leading zero
        }
        if (stop > begin) {
            const int type = h[begin] & 0x1f;
            std::vector<uint8_t>* into = type == 7 ? csd0 : type == 8 ? csd1 : nullptr;
            if (into) {
                static const uint8_t kCode[4] = {0, 0, 0, 1};
                into->insert(into->end(), kCode, kCode + 4);
                into->insert(into->end(), h.begin() + static_cast<ptrdiff_t>(begin), h.begin() + static_cast<ptrdiff_t>(stop));
            }
        }
        i = end;
    }
}

int aac_rate_index(int rate) {
    static const int kRates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
    for (int i = 0; i < 13; ++i) {
        if (kRates[i] == rate) return i;
    }
    return -1;
}

}  // namespace

struct Demuxer::Impl {
    // A WebM or Matroska file is read by mkvparser (webm_demux.h), as Android
    // reads it by its own MatroskaExtractor, not by Media Foundation; `reader`
    // is null then. The rest (selection, the sync-sample seeks) is shared.
    std::unique_ptr<WebmReader> webm;
    Com<IMFSourceReader> reader;
    std::vector<Track> tracks;
    std::vector<DWORD> streams;   // each track's stream in the reader
    std::vector<bool> selected, done;
    std::vector<bool> adts;       // AAC samples carry ADTS headers to drop
    std::vector<Sample> pending;  // read ahead by seek(), oldest first
    int64_t duration_us = 0;

    int track_of(DWORD stream) const {
        for (size_t i = 0; i < streams.size(); ++i) {
            if (streams[i] == stream) return static_cast<int>(i);
        }
        return -1;
    }

    bool describe(DWORD stream, IMFMediaType* type) {
        GUID major = GUID_NULL, sub = GUID_NULL;
        type->GetGUID(MF_MT_MAJOR_TYPE, &major);
        type->GetGUID(MF_MT_SUBTYPE, &sub);
        Track t;
        bool is_adts = false;
        UINT32 v = 0;
        if (major == MFMediaType_Video) {
            t.video = true;
            t.mime = "video/x-unknown";
            for (const Mime& m : kMimes) {
                if (m.subtype == sub) t.mime = m.mime;
            }
            if (sub == MFVideoFormat_HEVC) t.mime = "video/hevc";  // kMimes names the elementary-stream subtype
            Layout lay;
            if (read_layout(type, &lay)) {
                t.width = lay.crop_w;
                t.height = lay.crop_h;
                t.rotation = lay.rotation;
            }
            UINT32 num = 0, den = 0;
            if (SUCCEEDED(MFGetAttributeRatio(type, MF_MT_FRAME_RATE, &num, &den)) && den) {
                t.frame_rate = static_cast<double>(num) / den;
            }
            if (SUCCEEDED(type->GetUINT32(MF_MT_AVG_BITRATE, &v))) t.bitrate = static_cast<int>(v);
            UINT32 n = 0;
            std::vector<uint8_t> header;
            if (SUCCEEDED(type->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &n)) && n) {
                header.resize(n);
                type->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, header.data(), n, nullptr);
            }
            if (t.mime == "video/avc") split_avc_header(header, &t.csd0, &t.csd1);
            else t.csd0 = std::move(header);
        } else if (major == MFMediaType_Audio) {
            t.mime = sub == MFAudioFormat_AAC ? "audio/mp4a-latm"
                     : sub == MFAudioFormat_MP3 ? "audio/mpeg"
                     : (sub == MFAudioFormat_PCM || sub == MFAudioFormat_Float) ? "audio/raw" : "audio/x-unknown";
            if (SUCCEEDED(type->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &v))) t.sample_rate = static_cast<int>(v);
            if (SUCCEEDED(type->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &v))) t.channels = static_cast<int>(v);
            if (SUCCEEDED(type->GetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, &v))) t.bitrate = static_cast<int>(v) * 8;
            if (sub == MFAudioFormat_AAC) {
                is_adts = SUCCEEDED(type->GetUINT32(MF_MT_AAC_PAYLOAD_TYPE, &v)) && v == 1;
                // The AudioSpecificConfig follows the 12 bytes of HEAACWAVEINFO
                // that MF_MT_USER_DATA starts with (see AudioDecoder::open).
                UINT32 n = 0;
                if (SUCCEEDED(type->GetBlobSize(MF_MT_USER_DATA, &n)) && n > 12) {
                    std::vector<uint8_t> user(n);
                    type->GetBlob(MF_MT_USER_DATA, user.data(), n, nullptr);
                    t.csd0.assign(user.begin() + 12, user.end());
                }
                const int idx = aac_rate_index(t.sample_rate);
                if (t.csd0.empty() && idx >= 0) {  // AAC-LC, as nearly every file is
                    t.csd0 = {static_cast<uint8_t>((2 << 3) | (idx >> 1)),
                              static_cast<uint8_t>(((idx & 1) << 7) | (t.channels << 3))};
                }
            }
        } else {
            return false;
        }
        PROPVARIANT var;
        PropVariantInit(&var);
        if (SUCCEEDED(reader->GetPresentationAttribute(stream, MF_SD_LANGUAGE, &var)) && var.vt == VT_LPWSTR &&
            var.pwszVal) {
            for (const wchar_t* p = var.pwszVal; *p; ++p) t.language.push_back(static_cast<char>(*p & 0x7f));
        }
        PropVariantClear(&var);
        tracks.push_back(std::move(t));
        streams.push_back(stream);
        selected.push_back(false);
        done.push_back(false);
        adts.push_back(is_adts);
        return true;
    }

    bool setup() {
        reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE);
        for (DWORD i = 0;; ++i) {
            Com<IMFMediaType> t;
            if (FAILED(reader->GetNativeMediaType(i, 0, &t))) break;
            describe(i, t.p);
        }
        PROPVARIANT var;
        PropVariantInit(&var);
        if (SUCCEEDED(reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION,
                                                       &var)) &&
            var.vt == VT_UI8) {
            duration_us = static_cast<int64_t>(var.uhVal.QuadPart / 10);
        }
        PropVariantClear(&var);
        return !tracks.empty();
    }

    // The next sample from the reader itself. False at the end and on errors.
    bool fetch(Sample* out) {
        if (webm) {
            if (!webm->next(out)) return false;
            // A Vorbis sample is its packet and a 32-bit count of the frames to play of its Ogg
            // page, which Android's extractor adds to every one and its decoder takes off again
            // (soft_audio.h): -1, no limit, for a file that has no Ogg pages.
            const bool vorbis = tracks[static_cast<size_t>(out->track)].mime == "audio/vorbis";
            if (vorbis) out->data.insert(out->data.end(), 4, 0xff);
            return true;
        }
        for (;;) {
            bool any = false;
            for (size_t i = 0; i < tracks.size(); ++i) any = any || (selected[i] && !done[i]);
            if (!any) return false;
            DWORD index = 0, flags = 0;
            LONGLONG ts = 0;
            Com<IMFSample> sample;
            if (FAILED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_ANY_STREAM), 0, &index, &flags, &ts,
                                          &sample)) ||
                (flags & MF_SOURCE_READERF_ERROR)) {
                return false;
            }
            const int track = track_of(index);
            if (track < 0) {
                if (flags & MF_SOURCE_READERF_ENDOFSTREAM) return false;  // a stream this never selected: nothing more
                continue;
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) done[static_cast<size_t>(track)] = true;
            if (!sample) continue;
            Com<IMFMediaBuffer> buf;
            BYTE* p = nullptr;
            DWORD len = 0;
            if (FAILED(sample->ConvertToContiguousBuffer(&buf)) || FAILED(buf->Lock(&p, nullptr, &len))) continue;
            out->data.assign(p, p + len);
            buf->Unlock();
            const Track& t = tracks[static_cast<size_t>(track)];
            out->track = track;
            out->pts_us = ts / 10;
            UINT32 clean = 0;
            out->key = !t.video || (SUCCEEDED(sample->GetUINT32(MFSampleExtension_CleanPoint, &clean)) && clean != 0);
            if (t.mime == "video/avc" || t.mime == "video/hevc") to_annexb(&out->data);
            if (adts[static_cast<size_t>(track)] && out->data.size() > 7 && out->data[0] == 0xff &&
                (out->data[1] & 0xf0) == 0xf0) {
                const size_t head = (out->data[1] & 1) ? 7 : 9;  // 9 with a CRC
                out->data.erase(out->data.begin(), out->data.begin() + static_cast<ptrdiff_t>(head));
            }
            return true;
        }
    }

    bool position(int64_t us) {
        if (webm) {
            pending.clear();
            return webm->seek(us);
        }
        PROPVARIANT var;
        PropVariantInit(&var);
        var.vt = VT_I8;
        var.hVal.QuadPart = us < 0 ? 0 : us * 10;
        const bool ok = SUCCEEDED(reader->SetCurrentPosition(GUID_NULL, var));
        PropVariantClear(&var);
        pending.clear();
        if (ok) std::fill(done.begin(), done.end(), false);
        return ok;
    }
};

Demuxer::Demuxer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Demuxer::~Demuxer() = default;

std::unique_ptr<Demuxer> Demuxer::open(const std::wstring& path_or_url) {
    if (WebmReader::is_ebml(path_or_url)) {
        auto impl = std::make_unique<Impl>();
        impl->webm = WebmReader::open(path_or_url);
        if (!impl->webm) return nullptr;
        impl->tracks = impl->webm->tracks();
        impl->selected.assign(impl->tracks.size(), false);
        impl->duration_us = impl->webm->duration_us();
        return std::unique_ptr<Demuxer>(new Demuxer(std::move(impl)));
    }
    if (!mf_ready()) return nullptr;
    auto impl = std::make_unique<Impl>();
    // No attributes: no decoder and no converter is wanted, the streams are
    // read as the container holds them.
    if (FAILED(MFCreateSourceReaderFromURL(path_or_url.c_str(), nullptr, &impl->reader)) || !impl->setup()) {
        return nullptr;
    }
    return std::unique_ptr<Demuxer>(new Demuxer(std::move(impl)));
}

int Demuxer::track_count() const { return static_cast<int>(impl_->tracks.size()); }
const Demuxer::Track& Demuxer::track(int index) const { return impl_->tracks[static_cast<size_t>(index)]; }
int64_t Demuxer::duration_us() const { return impl_->duration_us; }

void Demuxer::select(int index, bool on) {
    Impl& d = *impl_;
    if (index < 0 || index >= track_count()) return;
    const size_t i = static_cast<size_t>(index);
    if (d.selected[i] == on) return;
    d.selected[i] = on;
    if (d.webm) d.webm->select(index, on);
    else d.reader->SetStreamSelection(d.streams[i], on ? TRUE : FALSE);
    if (!on) {
        d.pending.erase(std::remove_if(d.pending.begin(), d.pending.end(), [&](const Sample& s) { return s.track == index; }),
                        d.pending.end());
    }
}

bool Demuxer::read(Sample* out) {
    Impl& d = *impl_;
    if (!d.pending.empty()) {
        *out = std::move(d.pending.front());
        d.pending.erase(d.pending.begin());
        return true;
    }
    return d.fetch(out);
}

bool Demuxer::seek(int64_t us, SeekMode mode) {
    Impl& d = *impl_;
    // The reader itself lands on the sync sample at or before the time.
    if (!d.position(us)) return false;
    bool video = false;
    for (size_t i = 0; i < d.tracks.size(); ++i) video = video || (d.selected[i] && d.tracks[i].video);
    if (mode == kPreviousSync || !video) return true;
    // The other two modes need the sync sample after the time: read on to it.
    Sample s;
    int64_t previous = -1;
    while (d.fetch(&s)) {
        if (!d.tracks[static_cast<size_t>(s.track)].video) {
            if (previous < 0) d.pending.push_back(std::move(s));
            continue;
        }
        if (previous < 0) {
            previous = s.pts_us;
            if (s.pts_us >= us) {  // the time is a sync sample itself
                d.pending.push_back(std::move(s));
                return true;
            }
            continue;
        }
        if (!s.key || s.pts_us < us) continue;
        if (mode == kNextSync || s.pts_us - us < us - previous) {
            d.pending.clear();
            d.pending.push_back(std::move(s));
            return true;
        }
        break;
    }
    // No later sync sample, or the earlier one is closer.
    return d.position(us);
}

}  // namespace winapk::video

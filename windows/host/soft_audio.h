// Win.apk host: the audio decoders MediaCodec has that need no codec library of their own, as
// Android 14's software decoders (frameworks/av/media/codec2/components) decode the same
// streams: G.711 A-law and mu-law (C2SoftG711Dec's arithmetic), raw PCM (C2SoftRawDec passes
// its input through) and Vorbis (C2SoftVorbisDec's input: one Vorbis packet per buffer, the
// packet followed by a 32-bit count; csd-0 and csd-1 the identification and setup headers).
// Vorbis is decoded by stb_vorbis, which the runtime links for SoundPool's Ogg clips
// (audio_decode.cpp). It reads Ogg only, so each packet is given to it as an Ogg page made here.
//
// No Windows call: video_decode.cpp's AudioDecoder opens these, and
// test/soft_audio_test.cpp runs them on Linux.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

// stb_vorbis.c is its own header; these are the few declarations of its push API used here.
extern "C" {
struct stb_vorbis;
stb_vorbis* stb_vorbis_open_pushdata(const unsigned char* data, int len, int* used, int* error, const void* alloc);
int stb_vorbis_decode_frame_pushdata(stb_vorbis* f, const unsigned char* data, int len, int* channels,
                                     float*** output, int* samples);
int stb_vorbis_get_error(stb_vorbis* f);
void stb_vorbis_close(stb_vorbis* f);
}

namespace winapk::video::soft {

// ---- G.711 -------------------------------------------------------------------------------

// One companded byte to its 16-bit sample, as C2SoftG711Dec::DecodeALaw and DecodeMLaw.
inline int16_t g711_alaw(uint8_t x) {
    int32_t ix = (x ^ 0x55) & 0x7f;
    const int32_t exponent = ix >> 4;
    int32_t mantissa = ix & 0x0f;
    if (exponent > 0) mantissa += 16;
    mantissa = (mantissa << 4) + 8;
    if (exponent > 1) mantissa <<= exponent - 1;
    return static_cast<int16_t>(x > 127 ? mantissa : -mantissa);
}
inline int16_t g711_mulaw(uint8_t x) {
    int32_t mantissa = ~x;
    const int32_t exponent = (mantissa >> 4) & 7;
    const int32_t segment = exponent + 1;
    mantissa &= 0x0f;
    const int32_t step = 4 << segment;
    const int32_t abs = (0x80 << exponent) + step * mantissa + step / 2 - 4 * 33;
    return static_cast<int16_t>(x < 0x80 ? -abs : abs);
}
// Every byte of the access unit is one sample (of one channel: the samples come interleaved).
inline std::vector<int16_t> g711_decode(const uint8_t* au, size_t size, bool alaw) {
    std::vector<int16_t> pcm(size);
    for (size_t i = 0; i < size; ++i) pcm[i] = alaw ? g711_alaw(au[i]) : g711_mulaw(au[i]);
    return pcm;
}

// ---- raw PCM -----------------------------------------------------------------------------

// audio/raw: the input's bytes are the output's, whatever its PCM encoding. AudioDecoder hands
// PCM out in 16-bit units, so a buffer of an odd length leaves its last byte for the next.
class RawPcm {
public:
    std::vector<int16_t> decode(const uint8_t* au, size_t size) {
        if (!au || !size) return {};
        std::vector<uint8_t> bytes;
        if (odd_) bytes.push_back(byte_);
        bytes.insert(bytes.end(), au, au + size);
        odd_ = (bytes.size() & 1) != 0;
        if (odd_) byte_ = bytes.back();
        std::vector<int16_t> pcm(bytes.size() / 2);
        if (!pcm.empty()) std::memcpy(pcm.data(), bytes.data(), pcm.size() * 2);
        return pcm;
    }
    void flush() { odd_ = false; }

private:
    bool odd_ = false;
    uint8_t byte_ = 0;
};

// ---- Vorbis ------------------------------------------------------------------------------

namespace vorbis_detail {

inline uint32_t le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
           static_cast<uint32_t>(p[3]) << 24;
}

// Ogg's checksum: CRC-32 with the polynomial 0x04c11db7, not reflected, from 0.
inline uint32_t ogg_crc(const uint8_t* p, size_t n) {
    static const std::vector<uint32_t> table = [] {
        std::vector<uint32_t> t(256);
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t r = i << 24;
            for (int k = 0; k < 8; ++k) r = (r << 1) ^ ((r & 0x80000000u) ? 0x04c11db7u : 0);
            t[i] = r;
        }
        return t;
    }();
    uint32_t crc = 0;
    for (size_t i = 0; i < n; ++i) crc = (crc << 8) ^ table[((crc >> 24) ^ p[i]) & 0xff];
    return crc;
}

// Appends one packet as Ogg pages of its own: one page, or more for a packet over a page's
// 255 segments. `first`: the stream's first page. `granule`: -1 says the page gives no sample
// position, so stb_vorbis cuts nothing by it; the count that follows each packet does that.
inline void append_packet(std::vector<uint8_t>* out, const uint8_t* packet, size_t size, bool first, int64_t granule,
                          uint32_t* sequence) {
    // The packet's lacing: 255 for each whole segment, then the rest (0 after an exact multiple).
    size_t lacing = size / 255 + 1;
    size_t done = 0;  // bytes of the packet written
    bool continued = false;
    while (lacing) {
        const size_t segments = lacing < 255 ? lacing : 255;
        const size_t at = out->size();
        out->insert(out->end(), {'O', 'g', 'g', 'S', 0});
        out->push_back(static_cast<uint8_t>((continued ? 0x01 : 0) | (first && !continued ? 0x02 : 0)));
        for (int i = 0; i < 8; ++i) out->push_back(static_cast<uint8_t>(static_cast<uint64_t>(granule) >> (8 * i)));
        out->insert(out->end(), {'W', 'a', 'p', 'k'});  // the stream's serial number: any
        for (int i = 0; i < 4; ++i) out->push_back(static_cast<uint8_t>(*sequence >> (8 * i)));
        ++*sequence;
        out->insert(out->end(), 4, 0);  // the checksum, below
        out->push_back(static_cast<uint8_t>(segments));
        size_t body = 0;
        for (size_t i = 0; i < segments; ++i) {
            const size_t left = size - done - body;
            const size_t seg = left >= 255 ? 255 : left;
            out->push_back(static_cast<uint8_t>(seg));
            body += seg;
        }
        out->insert(out->end(), packet + done, packet + done + body);
        done += body;
        lacing -= segments;
        continued = true;
        const uint32_t crc = ogg_crc(out->data() + at, out->size() - at);
        for (int i = 0; i < 4; ++i) (*out)[at + 22 + i] = static_cast<uint8_t>(crc >> (8 * i));
    }
}

}  // namespace vorbis_detail

// csd-0 and csd-1 in the one buffer AudioDecoder::open takes, as MediaCodec.java's
// packVorbisCsd packs them: [u32 LE length][csd-0][u32 LE length][csd-1].
inline std::vector<uint8_t> pack_vorbis_csd(const std::vector<uint8_t>& csd0, const std::vector<uint8_t>& csd1) {
    std::vector<uint8_t> out;
    for (const std::vector<uint8_t>* c : {&csd0, &csd1}) {
        for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(c->size() >> (8 * i)));
        out.insert(out.end(), c->begin(), c->end());
    }
    return out;
}

class VorbisDecoder {
public:
    // Null when the headers are not a Vorbis stream's.
    static std::unique_ptr<VorbisDecoder> open(const std::vector<uint8_t>& packed_csd) {
        using vorbis_detail::le32;
        const uint8_t* p = packed_csd.data();
        const size_t n = packed_csd.size();
        if (n < 8) return nullptr;
        const size_t n0 = le32(p);
        if (n0 > n - 8) return nullptr;
        const size_t n1 = le32(p + 4 + n0);
        if (n1 > n - 8 - n0) return nullptr;
        const uint8_t* id = p + 4;
        // The identification header: type 1, "vorbis", the version, the channels, the rate.
        if (n0 < 30 || id[0] != 1 || std::memcmp(id + 1, "vorbis", 6) != 0 || !n1) return nullptr;
        std::unique_ptr<VorbisDecoder> d(new VorbisDecoder);
        d->channels_ = id[11];
        d->rate_ = static_cast<int>(le32(id + 12));
        // The stream stb_vorbis starts from: the identification header, a comment header (the
        // format has none: an empty one) and the setup header.
        static const uint8_t kComment[] = {3, 'v', 'o', 'r', 'b', 'i', 's', 0, 0, 0, 0, 0, 0, 0, 0, 1};
        uint32_t sequence = 0;
        vorbis_detail::append_packet(&d->headers_, id, n0, true, 0, &sequence);
        vorbis_detail::append_packet(&d->headers_, kComment, sizeof(kComment), false, 0, &sequence);
        vorbis_detail::append_packet(&d->headers_, p + 8 + n0, n1, false, 0, &sequence);
        d->sequence_ = sequence;
        if (d->channels_ <= 0 || d->rate_ <= 0 || !d->start()) return nullptr;
        return d;
    }
    ~VorbisDecoder() {
        if (v_) stb_vorbis_close(v_);
    }
    VorbisDecoder(const VorbisDecoder&) = delete;
    VorbisDecoder& operator=(const VorbisDecoder&) = delete;

    // One input buffer as Android's decoder takes it: a Vorbis packet, then a 32-bit count of
    // the frames left to play on the packet's Ogg page, or -1 for no limit (what MediaExtractor
    // and ExoPlayer append to every packet). The first packet after the start or a flush yields
    // nothing: a Vorbis block plays overlapped with the one before it.
    std::vector<int16_t> decode(const uint8_t* au, size_t size) {
        std::vector<int16_t> pcm;
        if (!au || size < 4) return pcm;
        const int32_t page_frames = static_cast<int32_t>(vorbis_detail::le32(au + size - 4));
        size -= 4;
        if (page_frames >= 0) frames_left_ = page_frames;
        if (!size || !v_) return pcm;
        page_.clear();
        vorbis_detail::append_packet(&page_, au, size, false, -1, &sequence_);
        size_t at = 0;
        while (at < page_.size()) {
            int channels = 0, frames = 0;
            float** out = nullptr;
            const int left = static_cast<int>(page_.size() - at);
            const int used = stb_vorbis_decode_frame_pushdata(v_, page_.data() + at, left, &channels, &out, &frames);
            if (used <= 0 || stb_vorbis_get_error(v_) != 0) {
                // A packet that is no Vorbis block. stb_vorbis would now search for its place in
                // the stream; there is none to find, so the decoder starts over at the next.
                start();
                break;
            }
            at += static_cast<size_t>(used);
            if (frames <= 0 || !out || channels != channels_) continue;
            if (frames_left_ >= 0) {
                if (frames > frames_left_) frames = frames_left_;
                frames_left_ -= frames;
            }
            const size_t base = pcm.size();
            pcm.resize(base + static_cast<size_t>(frames) * static_cast<size_t>(channels_));
            for (int c = 0; c < channels_; ++c) {
                for (int i = 0; i < frames; ++i) {
                    const long s = std::lrintf(out[c][i] * 32768.0f);
                    pcm[base + static_cast<size_t>(i) * channels_ + c] =
                        static_cast<int16_t>(s < -32768 ? -32768 : s > 32767 ? 32767 : s);
                }
            }
        }
        return pcm;
    }
    // MediaCodec.flush: the next packet starts a stream again, with no page's count pending.
    void flush() {
        start();
        frames_left_ = -1;
    }
    int sample_rate() const { return rate_; }
    int channels() const { return channels_; }

private:
    VorbisDecoder() = default;
    // (Re)opens stb_vorbis on the headers: its state after them is a stream's start.
    bool start() {
        if (v_) stb_vorbis_close(v_);
        int used = 0, error = 0;
        v_ = stb_vorbis_open_pushdata(headers_.data(), static_cast<int>(headers_.size()), &used, &error, nullptr);
        return v_ != nullptr;
    }

    stb_vorbis* v_ = nullptr;
    std::vector<uint8_t> headers_;  // the three header packets as Ogg pages
    std::vector<uint8_t> page_;     // the packet being decoded, as a page
    uint32_t sequence_ = 0;
    int32_t frames_left_ = -1;  // C2SoftVorbisDec's mNumFramesLeftOnPage
    int rate_ = 0, channels_ = 0;
};

}  // namespace winapk::video::soft

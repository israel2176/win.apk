// soft_audio_test.cpp -- winapk-soft-audio-test: the audio decoders of host/soft_audio.h, which
// MediaCodec's audio/g711-alaw, audio/g711-mlaw, audio/raw and audio/vorbis decoders are. No
// Windows call: it runs on Linux too, with stb_vorbis.c beside it.
//
//   winapk-soft-audio-test <dir with the test/audio files>
//
// Checks:
//  - G.711: the two tables' ends and zeros, their symmetry, every value against the ITU's
//    expansion written the long way;
//  - raw PCM: the bytes out are the bytes in, across buffers of odd lengths;
//  - Vorbis: tone.ogg's packets taken out of their Ogg pages and given one by one, as
//    MediaCodec gets them (each followed by its 32-bit count: the frames of its page on the
//    page's first packet, -1 on the rest), decode to the samples stb_vorbis reads from the whole
//    file, the same number of them; with -1 everywhere the last block is not cut short; a
//    flush starts the stream again; headers that are not Vorbis' open nothing; a packet that is
//    no Vorbis block yields nothing and the next ones decode.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "../host/soft_audio.h"

extern "C" int stb_vorbis_decode_memory(const unsigned char* mem, int len, int* channels, int* sample_rate,
                                        short** output);

namespace soft = winapk::video::soft;

namespace {

int g_failures = 0;

void check(const char* what, bool ok, const std::string& detail = {}) {
    std::printf("%s %s%s%s\n", ok ? "ok  " : "FAIL", what, detail.empty() ? "" : ": ", detail.c_str());
    if (!ok) ++g_failures;
}

std::vector<uint8_t> read_file(const std::string& path) {
    std::vector<uint8_t> bytes;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        uint8_t buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) bytes.insert(bytes.end(), buf, buf + n);
        std::fclose(f);
    }
    return bytes;
}

// G.711's expansion as the recommendation's tables define it: sign, segment and step.
int alaw_reference(uint8_t x) {
    x ^= 0x55;
    const int segment = (x >> 4) & 7, step = x & 0x0f;
    int magnitude = segment == 0 ? (step << 4) + 8 : ((step << 4) + 0x108) << (segment - 1);
    return (x & 0x80) ? magnitude : -magnitude;
}
int mulaw_reference(uint8_t x) {
    x = static_cast<uint8_t>(~x);
    const int segment = (x >> 4) & 7, step = x & 0x0f;
    const int magnitude = (((step << 3) + 0x84) << segment) - 0x84;
    return (x & 0x80) ? -magnitude : magnitude;
}

void test_g711() {
    bool alaw = true, mulaw = true;
    for (int i = 0; i < 256; ++i) {
        const uint8_t x = static_cast<uint8_t>(i);
        if (soft::g711_alaw(x) != alaw_reference(x)) alaw = false;
        if (soft::g711_mulaw(x) != mulaw_reference(x)) mulaw = false;
        if (soft::g711_alaw(x) != -soft::g711_alaw(x ^ 0x80)) alaw = false;
    }
    check("G.711 A-law: every value", alaw);
    check("G.711 mu-law: every value", mulaw);
    check("G.711 A-law: the ends", soft::g711_alaw(0xd5) == 8 && soft::g711_alaw(0x55) == -8 &&
                                       soft::g711_alaw(0xaa) == 32256 && soft::g711_alaw(0x2a) == -32256);
    check("G.711 mu-law: the ends", soft::g711_mulaw(0xff) == 0 && soft::g711_mulaw(0x7f) == 0 &&
                                        soft::g711_mulaw(0x80) == 32124 && soft::g711_mulaw(0x00) == -32124);
    const uint8_t au[] = {0xd5, 0x55, 0xaa};
    const std::vector<int16_t> pcm = soft::g711_decode(au, sizeof(au), true);
    check("G.711: a sample per byte", pcm.size() == 3 && pcm[0] == 8 && pcm[1] == -8 && pcm[2] == 32256);
}

void test_raw() {
    std::vector<uint8_t> in(1001);
    for (size_t i = 0; i < in.size(); ++i) in[i] = static_cast<uint8_t>(i * 7 + 3);
    soft::RawPcm raw;
    std::vector<uint8_t> out;
    const size_t cuts[] = {0, 1, 4, 7, 7, 300, 301, 1000, 1001};
    for (size_t i = 0; i + 1 < sizeof(cuts) / sizeof(cuts[0]); ++i) {
        const std::vector<int16_t> pcm = raw.decode(in.data() + cuts[i], cuts[i + 1] - cuts[i]);
        const uint8_t* p = reinterpret_cast<const uint8_t*>(pcm.data());
        out.insert(out.end(), p, p + pcm.size() * 2);
    }
    // 1001 bytes: the last one waits for a second byte that never comes.
    check("raw PCM: the bytes pass through", out.size() == 1000 && std::memcmp(out.data(), in.data(), 1000) == 0,
          std::to_string(out.size()));
}

// An Ogg file's packets, and for each the count Android's extractor gives the decoder with it:
// the frames of its page (the page's position less the page before's) on the first packet that
// ends on a page, -1 on the others.
struct Packet {
    std::vector<uint8_t> data;
    int32_t page_frames = -1;
};
std::vector<Packet> ogg_packets(const std::vector<uint8_t>& file) {
    std::vector<Packet> packets;
    std::vector<uint8_t> partial;
    int64_t last_granule = 0;
    size_t at = 0;
    while (at + 27 <= file.size() && std::memcmp(file.data() + at, "OggS", 4) == 0) {
        const uint8_t* h = file.data() + at;
        int64_t granule = 0;
        for (int i = 0; i < 8; ++i) granule |= static_cast<int64_t>(h[6 + i]) << (8 * i);
        const size_t segments = h[26];
        const uint8_t* body = h + 27 + segments;
        bool first_on_page = true;
        for (size_t i = 0; i < segments; ++i) {
            partial.insert(partial.end(), body, body + h[27 + i]);
            body += h[27 + i];
            if (h[27 + i] == 255) continue;
            Packet p;
            p.data = std::move(partial);
            partial.clear();
            if (first_on_page && granule > 0) p.page_frames = static_cast<int32_t>(granule - last_granule);
            first_on_page = false;
            packets.push_back(std::move(p));
        }
        if (granule > 0) last_granule = granule;
        at = static_cast<size_t>(body - file.data());
    }
    return packets;
}

std::vector<uint8_t> input_buffer(const Packet& p, bool with_page_frames) {
    std::vector<uint8_t> au = p.data;
    const uint32_t count = static_cast<uint32_t>(with_page_frames ? p.page_frames : -1);
    for (int i = 0; i < 4; ++i) au.push_back(static_cast<uint8_t>(count >> (8 * i)));
    return au;
}

void test_vorbis(const std::string& dir) {
    const std::vector<uint8_t> file = read_file(dir + "/tone.ogg");
    const std::vector<Packet> packets = ogg_packets(file);
    check("tone.ogg has its headers and packets", packets.size() > 4, std::to_string(packets.size()));
    if (packets.size() <= 4) return;

    int channels = 0, rate = 0;
    short* whole = nullptr;
    const int frames = stb_vorbis_decode_memory(file.data(), static_cast<int>(file.size()), &channels, &rate, &whole);
    check("stb_vorbis reads the whole file", frames > 0 && channels > 0);
    if (frames <= 0) return;

    // packets[0] the identification header, [1] the comments, [2] the setup header.
    const std::vector<uint8_t> csd = soft::pack_vorbis_csd(packets[0].data, packets[2].data);
    auto dec = soft::VorbisDecoder::open(csd);
    check("the decoder opens on csd-0 and csd-1", dec != nullptr);
    if (!dec) return;
    check("the rate and channels are the identification header's",
          dec->sample_rate() == rate && dec->channels() == channels,
          std::to_string(dec->sample_rate()) + " Hz, " + std::to_string(dec->channels()));

    std::vector<int16_t> pcm;
    size_t first = 0;
    for (size_t i = 3; i < packets.size(); ++i) {
        const std::vector<uint8_t> au = input_buffer(packets[i], true);
        const std::vector<int16_t> out = dec->decode(au.data(), au.size());
        if (i == 3) first = out.size();
        pcm.insert(pcm.end(), out.begin(), out.end());
    }
    check("the first packet yields nothing", first == 0);
    check("the packets decode to the file's frames", pcm.size() == static_cast<size_t>(frames) * channels,
          std::to_string(pcm.size() / channels) + " of " + std::to_string(frames));
    int worst = 0;
    for (size_t i = 0; i < pcm.size() && i < static_cast<size_t>(frames) * channels; ++i) {
        const int d = std::abs(pcm[i] - whole[i]);
        if (d > worst) worst = d;
    }
    // The same decoder: one unit apart at most, where the two round a float differently.
    check("the samples are the file's", worst <= 1, "worst difference " + std::to_string(worst));

    // With no count (-1, a Matroska file's packets) nothing is cut: the last block plays whole.
    dec->flush();
    size_t uncut = 0, after_flush = 1;
    for (size_t i = 3; i < packets.size(); ++i) {
        const std::vector<uint8_t> au = input_buffer(packets[i], false);
        const size_t n = dec->decode(au.data(), au.size()).size();
        if (i == 3) after_flush = n;
        uncut += n;
    }
    check("a flush starts the stream again", after_flush == 0);
    check("no count, nothing cut", uncut >= pcm.size(), std::to_string(uncut / channels));

    // A packet that is no audio block, then the stream goes on.
    dec->flush();
    const uint8_t junk[] = {0x01, 0x02, 0x03, 0xff, 0xff, 0xff, 0xff};
    size_t got = dec->decode(junk, sizeof(junk)).size();
    const uint8_t count_only[] = {0xff, 0xff, 0xff, 0xff};
    got += dec->decode(count_only, sizeof(count_only)).size();
    got += dec->decode(junk, 3).size();  // shorter than its count
    size_t resumed = 0;
    for (size_t i = 3; i < packets.size(); ++i) {
        const std::vector<uint8_t> au = input_buffer(packets[i], false);
        resumed += dec->decode(au.data(), au.size()).size();
    }
    check("a packet that is no block yields nothing", got == 0);
    check("the stream decodes after it", resumed > 0, std::to_string(resumed / channels));

    // A packet longer than one Ogg page's 255 segments is given on continued pages.
    std::vector<uint8_t> big(70000, 0x55);
    big[0] = 0x01;  // an odd first byte: a header's type, not an audio block
    big.insert(big.end(), {0xff, 0xff, 0xff, 0xff});
    check("a packet over a page's size is refused whole", dec->decode(big.data(), big.size()).empty());

    check("headers that are not Vorbis' open nothing",
          !soft::VorbisDecoder::open(soft::pack_vorbis_csd(packets[2].data, packets[0].data)) &&
              !soft::VorbisDecoder::open({}) && !soft::VorbisDecoder::open(soft::pack_vorbis_csd(packets[0].data, {})));
    std::vector<uint8_t> cut = csd;
    cut.resize(cut.size() / 2);
    check("cut-off headers open nothing", !soft::VorbisDecoder::open(cut));
    std::free(whole);
}

}  // namespace

int main(int argc, char** argv) {
    test_g711();
    test_raw();
    if (argc > 1) test_vorbis(argv[1]);
    else check("the test/audio folder is given", false);
    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}

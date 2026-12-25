// speech_test.cpp -- winapk-speech-test: text spoken by Windows' voices (host/speech.h).
//
//   winapk-speech-test
//
// The WAV reader over made-up files; then every installed voice's language, and with the first voice a
// sentence's sound: its length, that it is not silence, that a faster rate is shorter and that its words are
// where the text has them. A Windows with no voice (Wine) skips that half.

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "speech.h"

namespace {

using namespace winapk::host::speech;

int g_failures = 0;

void check(const char* what, bool ok) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_failures;
}

std::vector<uint8_t> wav(uint16_t tag, uint16_t bits, uint32_t data_size, size_t data) {
    std::vector<uint8_t> f;
    const auto text = [&](const char* s) { f.insert(f.end(), s, s + 4); };
    const auto num = [&](uint32_t v, int n) {
        for (int i = 0; i < n; ++i) f.push_back(static_cast<uint8_t>(v >> (8 * i)));
    };
    text("RIFF"), num(0, 4), text("WAVE");
    text("LIST"), num(3, 4), num(0, 4);  // an odd chunk and its padding byte
    text("fmt "), num(16, 4), num(tag, 2), num(1, 2), num(16000, 4), num(32000, 4), num(2, 2), num(bits, 2);
    text("data"), num(data_size, 4);
    f.insert(f.end(), data, 7);
    return f;
}

double seconds(const Sound& s) { return static_cast<double>(s.pcm.size()) / 2 / s.channels / s.rate; }

}  // namespace

int main() {
    std::printf("the WAV reader\n");
    Sound s;
    check("PCM after another chunk", parse_wav(wav(1, 16, 100, 100), &s) && s.rate == 16000 && s.channels == 1 &&
                                         s.pcm.size() == 100);
    Sound cut;
    check("a length longer than the file: what is there",
          parse_wav(wav(1, 16, 0xffffffff, 51), &cut) && cut.pcm.size() == 50);
    check("8-bit and compressed are refused", !parse_wav(wav(1, 8, 4, 4), &cut) && !parse_wav(wav(85, 16, 4, 4), &cut));
    check("no file at all", !parse_wav({}, &cut));

    std::printf("Windows' voices\n");
    const std::vector<Voice> all = voices();
    bool languages = true;
    for (const Voice& v : all) {
        std::printf("  %ls, %ls%s\n", v.name.c_str(), v.language.c_str(), v.is_default ? " (default)" : "");
        languages = languages && !v.language.empty();
    }
    if (all.empty()) {
        std::printf("  [SKIP] this Windows has no voice\n");
    } else {
        check("each has a language", languages);
        const std::wstring text = L"Hello world, this is a test.";
        Sound normal, fast;
        const bool spoken = synthesize(all[0].id, text, 1, 1, &normal);
        check("a sentence is spoken", spoken && normal.rate >= 8000 && seconds(normal) > 0.5 && seconds(normal) < 20);
        int peak = 0;
        for (size_t i = 0; i + 1 < normal.pcm.size(); i += 2) {
            int16_t v;
            std::memcpy(&v, normal.pcm.data() + i, 2);
            peak = std::max(peak, std::abs(static_cast<int>(v)));
        }
        check("and is not silence", peak > 500);
        check("twice as fast is shorter", spoken && synthesize(all[0].id, text, 2, 1, &fast) &&
                                              seconds(fast) < seconds(normal) * 0.8);
        bool in_order = true;
        for (size_t i = 0; i < normal.words.size(); ++i) {
            const Word& w = normal.words[i];
            const std::wstring word = text.substr(static_cast<size_t>(w.start), static_cast<size_t>(w.end - w.start));
            std::printf("    \"%ls\" at %d\n", word.c_str(), w.frame);
            if (i && w.start < normal.words[i - 1].end) in_order = false;
        }
        check("its words, in order", normal.words.size() == 6 && in_order && normal.words[1].start == 6 &&
                                         normal.words[1].end == 11);
        Sound none;
        check("no such voice is refused", !synthesize(L"nobody", text, 1, 1, &none));
    }
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}

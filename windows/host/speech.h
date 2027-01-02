// speech.h -- text to speech with Windows' own voices (Windows.Media.SpeechSynthesis), with no JNI, so that
// winapk-speech-test drives it alone. native_speech.cpp hands it to Java, where the engine Android's
// TextToSpeech binds to is runtime/java/com/macapk/loader/HostSpeechService.java.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace winapk::host::speech {

struct Voice {
    std::wstring id;        // the registry path Windows names it by
    std::wstring name;      // "Microsoft Asaf"
    std::wstring language;  // BCP 47: "he-IL"
    bool female = false;
    bool is_default = false;  // the one chosen in Windows' settings
};

// A word of the text, in UTF-16 units, and the frame of the sound it starts at.
struct Word {
    int32_t frame, start, end;
};

struct Sound {
    int32_t rate = 0, channels = 0;
    std::vector<uint8_t> pcm;  // 16-bit
    std::vector<Word> words;   // empty where the voice reports none
};

// The voices installed; empty where Windows has none.
std::vector<Voice> voices();

// `text` spoken by voice `id` at `rate` and `pitch` (1 is the voice's own). False when Windows could not, or
// stop() was called while it did.
bool synthesize(const std::wstring& id, const std::wstring& text, double rate, double pitch, Sound* out);

// Ends the synthesize under way on another thread, which answers false without waiting for Windows to render
// the rest; nothing to one that starts later.
void stop();

// The 16-bit PCM of a WAV file, into `out`. False for any other format.
bool parse_wav(const std::vector<uint8_t>& file, Sound* out);

}  // namespace winapk::host::speech

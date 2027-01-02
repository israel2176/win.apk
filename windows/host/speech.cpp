// speech.cpp -- Windows.Media.SpeechSynthesis through its ABI (speech.h). combase and shcore are loaded at run
// time, as the host's other WinRT code does; the interfaces MinGW's headers lack are declared here.

#include "speech.h"

#include <algorithm>
#include <atomic>
#include <cstring>

#include <windows.h>
#include <inspectable.h>
#include <windows.media.speechsynthesis.h>

namespace winapk::host::speech {

namespace {

namespace ss = ABI::Windows::Media::SpeechSynthesis;
namespace wf = ABI::Windows::Foundation;

// ---- Windows.Media.Core, for the words' places in the sound ----------------------

struct IVectorViewAbi : IInspectable {  // IVectorView<T> of any interface T
    virtual HRESULT STDMETHODCALLTYPE GetAt(UINT32 index, IInspectable** item) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(UINT32* size) = 0;
    virtual HRESULT STDMETHODCALLTYPE IndexOf(IInspectable* value, UINT32* index, boolean* found) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetMany(UINT32 start, UINT32 n, IInspectable** items, UINT32* got) = 0;
};
struct ITimedMetadataTrackProvider : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_TimedMetadataTracks(IVectorViewAbi** tracks) = 0;
};
struct ITimedMetadataTrack : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE add_CueEntered(IUnknown* handler, INT64* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_CueEntered(INT64 token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_CueExited(IUnknown* handler, INT64* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_CueExited(INT64 token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_TrackFailed(IUnknown* handler, INT64* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_TrackFailed(INT64 token) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Cues(IVectorViewAbi** cues) = 0;
};
struct IMediaCue : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_StartTime(INT64 ticks) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_StartTime(INT64* ticks) = 0;  // 100 ns
};
struct IReferenceInt : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Value(INT32* value) = 0;
};
struct ISpeechCue : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Text(HSTRING* text) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Text(HSTRING text) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_StartPositionInInput(IReferenceInt** position) = 0;
};
constexpr GUID kIidTrackProvider = {0x3b7f2024, 0xf74e, 0x4ade, {0x93, 0xc5, 0x21, 0x9d, 0xa0, 0x5b, 0x68, 0x56}};
constexpr GUID kIidTrack = {0x9e6aed9e, 0xf67a, 0x49a9, {0xb3, 0x30, 0xcf, 0x03, 0xb0, 0xe9, 0xcf, 0x07}};
constexpr GUID kIidCue = {0xc7d15e5d, 0x59dc, 0x431f, {0xa0, 0xee, 0x27, 0x74, 0x43, 0x23, 0xb3, 0x6d}};
constexpr GUID kIidSpeechCue = {0xaee254dc, 0x1725, 0x4bad, {0x80, 0x43, 0xa9, 0x84, 0x99, 0xb0, 0x17, 0xa2}};
constexpr GUID kIidStream = {0x0000000c, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
constexpr GUID kIidAsyncInfo = {0x00000036, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

// ---- plumbing --------------------------------------------------------------------

template <typename T>
class Com {
public:
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() {
        if (p_) p_->Release();
    }
    T* operator->() const { return p_; }
    T* get() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
    T** put() { return &p_; }
    // This one's interface `iid`, into `out`.
    template <typename U>
    bool as(REFIID iid, Com<U>& out) const {
        return p_ && SUCCEEDED(p_->QueryInterface(iid, reinterpret_cast<void**>(out.put()))) && out;
    }

private:
    T* p_ = nullptr;
};

struct Api {
    HRESULT(WINAPI* ro_initialize)(int) = nullptr;
    void(WINAPI* ro_uninitialize)() = nullptr;
    HRESULT(WINAPI* activation_factory)(HSTRING, REFIID, void**) = nullptr;
    HRESULT(WINAPI* activate)(HSTRING, IInspectable**) = nullptr;
    HRESULT(WINAPI* create_string)(const wchar_t*, UINT32, HSTRING*) = nullptr;
    HRESULT(WINAPI* delete_string)(HSTRING) = nullptr;
    const wchar_t*(WINAPI* raw_buffer)(HSTRING, UINT32*) = nullptr;
    HRESULT(WINAPI* stream_over)(IUnknown*, REFIID, void**) = nullptr;
    bool ok() const {
        return ro_initialize && ro_uninitialize && activation_factory && activate && create_string && delete_string &&
               raw_buffer && stream_over;
    }
};

const Api& api() {
    static const Api a = [] {
        Api r;
        const auto get = [](HMODULE m, const char* name, auto& fn) {
            if (m) fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(
                       reinterpret_cast<void*>(GetProcAddress(m, name)));
        };
        const HMODULE c = LoadLibraryW(L"combase.dll");
        get(c, "RoInitialize", r.ro_initialize);
        get(c, "RoUninitialize", r.ro_uninitialize);
        get(c, "RoGetActivationFactory", r.activation_factory);
        get(c, "RoActivateInstance", r.activate);
        get(c, "WindowsCreateString", r.create_string);
        get(c, "WindowsDeleteString", r.delete_string);
        get(c, "WindowsGetStringRawBuffer", r.raw_buffer);
        get(LoadLibraryW(L"shcore.dll"), "CreateStreamOverRandomAccessStream", r.stream_over);
        return r;
    }();
    return a;
}

// The calling thread's WinRT for one call: the multithreaded apartment, or the one the thread already has.
class Apartment {
public:
    Apartment() : entered_(api().ok() && SUCCEEDED(api().ro_initialize(1 /* RO_INIT_MULTITHREADED */))) {}
    ~Apartment() {
        if (entered_) api().ro_uninitialize();
    }

private:
    bool entered_;
};

class String {
public:
    explicit String(const std::wstring& s) { api().create_string(s.c_str(), static_cast<UINT32>(s.size()), &h_); }
    String() = default;
    String(const String&) = delete;
    String& operator=(const String&) = delete;
    ~String() { api().delete_string(h_); }
    HSTRING get() const { return h_; }
    HSTRING* put() { return &h_; }
    std::wstring str() const {
        UINT32 n = 0;
        const wchar_t* p = api().raw_buffer(h_, &n);
        return p ? std::wstring(p, n) : std::wstring();
    }

private:
    HSTRING h_ = nullptr;
};

const wchar_t kClass[] = L"Windows.Media.SpeechSynthesis.SpeechSynthesizer";

using VoiceList = wf::Collections::IVectorView<ss::VoiceInformation*>;

bool installed(Com<ss::IInstalledVoicesStatic>& statics, Com<VoiceList>& all, UINT32* n) {
    return SUCCEEDED(api().activation_factory(String(kClass).get(), __uuidof(ss::IInstalledVoicesStatic),
                                              reinterpret_cast<void**>(statics.put()))) &&
           statics && SUCCEEDED(statics->get_AllVoices(all.put())) && all && SUCCEEDED(all->get_Size(n));
}

std::wstring id_of(ss::IVoiceInformation* v) {
    String id;
    return v && SUCCEEDED(v->get_Id(id.put())) ? id.str() : std::wstring();
}

// The words of `text` the stream names (its "SpeechWord" track), at the frames they start at.
std::vector<Word> words_of(ss::ISpeechSynthesisStream* stream, size_t text_len, int32_t rate) {
    std::vector<Word> out;
    Com<ITimedMetadataTrackProvider> provider;
    Com<IVectorViewAbi> tracks;
    if (FAILED(stream->QueryInterface(kIidTrackProvider, reinterpret_cast<void**>(provider.put()))) || !provider ||
        FAILED(provider->get_TimedMetadataTracks(tracks.put())) || !tracks) {
        return out;
    }
    UINT32 n = 0;
    tracks->get_Size(&n);
    for (UINT32 i = 0; i < n; ++i) {
        Com<IInspectable> item;
        Com<ITimedMetadataTrack> track;
        Com<IVectorViewAbi> cues;
        UINT32 count = 0;
        if (FAILED(tracks->GetAt(i, item.put())) || !item.as(kIidTrack, track) ||
            FAILED(track->get_Cues(cues.put())) || !cues || FAILED(cues->get_Size(&count))) {
            continue;
        }
        for (UINT32 k = 0; k < count; ++k) {
            Com<IInspectable> each;
            Com<IMediaCue> cue;
            Com<ISpeechCue> speech;
            Com<IReferenceInt> start;
            String text;
            INT64 ticks = 0;
            INT32 at = 0;
            if (FAILED(cues->GetAt(k, each.put())) || !each.as(kIidCue, cue) || !each.as(kIidSpeechCue, speech) ||
                FAILED(cue->get_StartTime(&ticks)) || FAILED(speech->get_Text(text.put())) ||
                FAILED(speech->get_StartPositionInInput(start.put())) || !start || FAILED(start->get_Value(&at))) {
                continue;
            }
            const int64_t end = at + static_cast<int64_t>(text.str().size());
            if (at < 0 || end <= at || end > static_cast<int64_t>(text_len)) continue;
            out.push_back({static_cast<int32_t>(ticks * rate / 10000000), at, static_cast<int32_t>(end)});
        }
    }
    std::sort(out.begin(), out.end(), [](const Word& a, const Word& b) { return a.frame < b.frame; });
    return out;
}

bool read_all(ss::ISpeechSynthesisStream* from, std::vector<uint8_t>* out) {
    Com<IStream> in;
    if (FAILED(api().stream_over(from, kIidStream, reinterpret_cast<void**>(in.put()))) || !in) return false;
    uint8_t block[65536];
    for (;;) {
        ULONG got = 0;
        if (FAILED(in->Read(block, sizeof(block), &got))) return false;
        if (got == 0) return !out->empty();
        out->insert(out->end(), block, block + got);
    }
}

}  // namespace

std::vector<Voice> voices() {
    std::vector<Voice> out;
    Apartment apartment;
    if (!api().ok()) return out;
    Com<ss::IInstalledVoicesStatic> statics;
    Com<VoiceList> all;
    UINT32 n = 0;
    if (!installed(statics, all, &n)) return out;
    Com<ss::IVoiceInformation> chosen;
    statics->get_DefaultVoice(chosen.put());
    const std::wstring chosen_id = id_of(chosen.get());
    for (UINT32 i = 0; i < n; ++i) {
        Com<ss::IVoiceInformation> v;
        String name, language;
        ss::VoiceGender gender = ss::VoiceGender_Male;
        if (FAILED(all->GetAt(i, v.put())) || !v || FAILED(v->get_DisplayName(name.put())) ||
            FAILED(v->get_Language(language.put()))) {
            continue;
        }
        v->get_Gender(&gender);
        const std::wstring id = id_of(v.get());
        if (id.empty()) continue;
        out.push_back({id, name.str(), language.str(), gender == ss::VoiceGender_Female, id == chosen_id});
    }
    return out;
}

// How many times stop() was called: a synthesize that sees it change was stopped.
static std::atomic<uint32_t> g_stops{0};

void stop() { ++g_stops; }

bool synthesize(const std::wstring& id, const std::wstring& text, double rate, double pitch, Sound* out) {
    const uint32_t stops = g_stops.load();
    Apartment apartment;
    if (!api().ok()) return false;
    Com<IInspectable> made;
    Com<ss::ISpeechSynthesizer> synth;
    if (FAILED(api().activate(String(kClass).get(), made.put())) || !made.as(__uuidof(ss::ISpeechSynthesizer), synth)) {
        return false;
    }
    Com<ss::IInstalledVoicesStatic> statics;
    Com<VoiceList> all;
    UINT32 n = 0;
    if (!installed(statics, all, &n)) return false;
    bool found = false;
    for (UINT32 i = 0; i < n && !found; ++i) {
        Com<ss::IVoiceInformation> v;
        if (FAILED(all->GetAt(i, v.put())) || id_of(v.get()) != id) continue;
        found = SUCCEEDED(synth->put_Voice(v.get()));
    }
    if (!found) return false;
    // Windows 10 1703's options: without them the voice speaks as it does by itself.
    Com<ss::ISpeechSynthesizer2> synth2;
    Com<ss::ISpeechSynthesizerOptions> options;
    if (synth.as(__uuidof(ss::ISpeechSynthesizer2), synth2) && SUCCEEDED(synth2->get_Options(options.put())) &&
        options) {
        options->put_IncludeWordBoundaryMetadata(TRUE);
        Com<ss::ISpeechSynthesizerOptions2> manner;
        if (options.as(__uuidof(ss::ISpeechSynthesizerOptions2), manner)) {
            manner->put_SpeakingRate(std::clamp(rate, 0.5, 6.0));
            manner->put_AudioPitch(std::clamp(pitch, 0.0, 2.0));
        }
    }
    Com<wf::IAsyncOperation<ss::SpeechSynthesisStream*>> operation;
    Com<IAsyncInfo> info;
    if (FAILED(synth->SynthesizeTextToStreamAsync(String(text).get(), operation.put())) ||
        !operation.as(kIidAsyncInfo, info)) {
        return false;
    }
    AsyncStatus status = Started;
    while (SUCCEEDED(info->get_Status(&status)) && status == Started) {
        if (g_stops.load() != stops) {  // TextToSpeechService.onStop: the utterance is not wanted any more
            info->Cancel();
            return false;
        }
        Sleep(2);
    }
    Com<ss::ISpeechSynthesisStream> stream;
    std::vector<uint8_t> wav;
    if (status != Completed || FAILED(operation->GetResults(stream.put())) || !stream ||
        !read_all(stream.get(), &wav) || !parse_wav(wav, out)) {
        return false;
    }
    out->words = words_of(stream.get(), text.size(), out->rate);
    return true;
}

bool parse_wav(const std::vector<uint8_t>& f, Sound* out) {
    if (f.size() < 12 || std::memcmp(f.data(), "RIFF", 4) != 0 || std::memcmp(f.data() + 8, "WAVE", 4) != 0) {
        return false;
    }
    bool format = false;
    for (size_t at = 12; at + 8 <= f.size();) {
        uint32_t size;
        std::memcpy(&size, f.data() + at + 4, 4);
        const uint8_t* body = f.data() + at + 8;
        const size_t left = f.size() - at - 8;
        if (std::memcmp(f.data() + at, "fmt ", 4) == 0 && size >= 16 && left >= 16) {
            uint16_t tag, channels, bits;
            uint32_t rate;
            std::memcpy(&tag, body, 2);
            std::memcpy(&channels, body + 2, 2);
            std::memcpy(&rate, body + 4, 4);
            std::memcpy(&bits, body + 14, 2);
            if (tag != 1 || bits != 16 || channels < 1 || channels > 2 || rate == 0) return false;
            out->rate = static_cast<int32_t>(rate);
            out->channels = channels;
            format = true;
        } else if (std::memcmp(f.data() + at, "data", 4) == 0) {
            // A stream written as it is made may not know its length: what is there is the sound.
            const size_t n = std::min<size_t>(size, left) & ~static_cast<size_t>(1);
            out->pcm.assign(body, body + n);
            return format;
        }
        at += 8 + static_cast<size_t>(size) + (size & 1);
    }
    return false;
}

}  // namespace winapk::host::speech

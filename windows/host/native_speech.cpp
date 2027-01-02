// native_speech.cpp -- com.macapk.loader.HostSpeech's natives: Windows' voices (speech.h).

#include "host_natives.h"
#include "speech.h"

#include <cstring>
#include <string>

namespace winapk::host {

namespace {

std::wstring wide(JNIEnv* env, jstring s) {
    if (!s) return {};
    const jsize n = env->GetStringLength(s);
    std::wstring out(static_cast<size_t>(n), L'\0');
    env->GetStringRegion(s, 0, n, reinterpret_cast<jchar*>(out.data()));
    return out;
}

// Each voice as "id\tname\tlanguage\tm|f\t1|0", the last whether it is Windows' default.
jobjectArray JNICALL Speech_voices(JNIEnv* env, jclass) {
    const std::vector<speech::Voice> all = speech::voices();
    jobjectArray out = env->NewObjectArray(static_cast<jsize>(all.size()), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; out && i < all.size(); ++i) {
        const speech::Voice& v = all[i];
        const std::wstring row = v.id + L'\t' + v.name + L'\t' + v.language + (v.female ? L"\tf" : L"\tm") +
                                 (v.is_default ? L"\t1" : L"\t0");
        jstring s = env->NewString(reinterpret_cast<const jchar*>(row.data()), static_cast<jsize>(row.size()));
        env->SetObjectArrayElement(out, static_cast<jsize>(i), s);
        env->DeleteLocalRef(s);
    }
    return out;
}

// Little-endian ints: the rate, the channels, how many words, then each word's frame, start and end; then the
// 16-bit PCM. Null when Windows could not speak it.
jbyteArray JNICALL Speech_synthesize(JNIEnv* env, jclass, jstring voice, jstring text, jdouble rate, jdouble pitch) {
    speech::Sound s;
    if (!speech::synthesize(wide(env, voice), wide(env, text), rate, pitch, &s)) return nullptr;
    const int32_t head[3] = {s.rate, s.channels, static_cast<int32_t>(s.words.size())};
    const jsize words = static_cast<jsize>(s.words.size() * sizeof(speech::Word));
    const jsize pcm = static_cast<jsize>(s.pcm.size());
    jbyteArray out = env->NewByteArray(static_cast<jsize>(sizeof(head)) + words + pcm);
    if (!out) return nullptr;
    env->SetByteArrayRegion(out, 0, sizeof(head), reinterpret_cast<const jbyte*>(head));
    env->SetByteArrayRegion(out, sizeof(head), words, reinterpret_cast<const jbyte*>(s.words.data()));
    env->SetByteArrayRegion(out, static_cast<jsize>(sizeof(head)) + words, pcm,
                            reinterpret_cast<const jbyte*>(s.pcm.data()));
    return out;
}

void JNICALL Speech_stop(JNIEnv*, jclass) { speech::stop(); }

#define SPEECH "com.macapk.loader.HostSpeech"
const HostMethod kMethods[] = {
    WINAPK_HOST_NATIVE(SPEECH, "nativeVoices", "()[Ljava/lang/String;", Speech_voices),
    WINAPK_HOST_NATIVE(SPEECH, "nativeSynthesize", "(Ljava/lang/String;Ljava/lang/String;DD)[B", Speech_synthesize),
    WINAPK_HOST_NATIVE(SPEECH, "nativeStop", "()V", Speech_stop),
};
#undef SPEECH

}  // namespace

HostMethods native_speech_methods() { return {kMethods, sizeof(kMethods) / sizeof(kMethods[0])}; }

}  // namespace winapk::host

// HostSpeech -- the natives of HostSpeechService (windows/host/native_speech.cpp), in a class of their own:
// natives are bound as the JVM starts, which would load AOSP's TextToSpeechService in every run.
package com.macapk.loader;

final class HostSpeech {
    private HostSpeech() {}

    /** Each voice as "id\tname\tlanguage tag\tm|f\t1|0", the last whether it is Windows' default. */
    static native String[] nativeVoices();

    /** Little-endian ints: rate, channels, how many words, each word's frame, start and end; then 16-bit PCM.
     *  Null when Windows could not speak it. */
    static native byte[] nativeSynthesize(String voice, String text, double rate, double pitch);
}

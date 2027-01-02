// HostSpeechService -- the text to speech engine of the host (com.macapk.host): Android's TextToSpeech
// speaks with the voices Windows has, as a phone's speaks with those of the engine it came with.
//
// Everything but the voice is AOSP 14's own (android.speech.tts, lib/aosp-app.jar): TextToSpeech finds the
// engine through PackageManager and binds to it (com.winapk.aospapp.TextToSpeechManagerService), and
// TextToSpeechService queues the utterances, plays them on an AudioTrack, writes synthesizeToFile's files
// and reports their progress. This class answers what an engine answers: which languages and voices there
// are, and the sound of a text (windows/host/speech.cpp, Windows.Media.SpeechSynthesis).
//
// A Windows with no voice at all still has the engine, one without any language's data: every language is
// LANG_NOT_SUPPORTED. More voices are added in Windows' own settings (Time & language > Speech).
package com.macapk.loader;

import android.content.Intent;
import android.media.AudioFormat;
import android.speech.tts.SynthesisCallback;
import android.speech.tts.SynthesisRequest;
import android.speech.tts.TextToSpeech;
import android.speech.tts.TextToSpeechService;
import android.speech.tts.Voice;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;

public final class HostSpeechService extends TextToSpeechService {
    /** A voice of Windows: its id there, and the name and language Android's Voice has. */
    private record HostVoice(String id, String name, Locale locale, boolean chosen) {
        String language() { return iso3(locale, false); }
        String country() { return iso3(locale, true); }
    }

    private static List<HostVoice> sVoices;

    /** The voices, the one chosen in Windows' settings first; asked once a process. */
    private static synchronized List<HostVoice> hostVoices() {
        if (sVoices != null) return sVoices;
        List<HostVoice> out = new ArrayList<>();
        try {
            for (String row : HostSpeech.nativeVoices()) {
                String[] f = row.split("\t");
                Locale locale = Locale.forLanguageTag(f[2]);
                // "he-IL-Asaf": Windows' ids are registry paths, and its names say Microsoft each time.
                String name = f[2] + "-" + f[1].replaceFirst("^Microsoft ", "").replace(' ', '-');
                HostVoice v = new HostVoice(f[0], name, locale, "1".equals(f[4]));
                if (out.stream().anyMatch(o -> o.name.equals(name))) continue;
                if (v.chosen) out.add(0, v); else out.add(v);
            }
        } catch (Throwable t) {
            NativeLog.w("HostSpeech", "voices: " + t);
        }
        return sVoices = out;
    }

    private static String iso3(Locale l, boolean country) {
        try {
            return country ? l.getISO3Country() : l.getISO3Language();
        } catch (java.util.MissingResourceException e) {
            return "";
        }
    }

    /** The voice for ISO 3 codes: of the country too when there is one, else any of the language. */
    private static HostVoice voiceFor(String language, String country) {
        HostVoice ofLanguage = null;
        for (HostVoice v : hostVoices()) {
            if (!v.language().equals(language)) continue;
            if (v.country().equals(country)) return v;
            if (ofLanguage == null) ofLanguage = v;
        }
        return ofLanguage;
    }

    private static HostVoice named(String name) {
        for (HostVoice v : hostVoices()) if (v.name.equals(name)) return v;
        return null;
    }

    @Override protected int onIsLanguageAvailable(String language, String country, String variant) {
        HostVoice v = voiceFor(language, country);
        if (v == null) return TextToSpeech.LANG_NOT_SUPPORTED;
        return country != null && !country.isEmpty() && v.country().equals(country)
                ? TextToSpeech.LANG_COUNTRY_AVAILABLE : TextToSpeech.LANG_AVAILABLE;
    }

    @Override protected int onLoadLanguage(String language, String country, String variant) {
        return onIsLanguageAvailable(language, country, variant);  // Windows loads a voice when it speaks
    }

    @Override protected String[] onGetLanguage() {
        HostVoice v = hostVoices().isEmpty() ? null : hostVoices().get(0);
        return v == null ? new String[] {"", "", ""} : new String[] {v.language(), v.country(), ""};
    }

    @Override public List<Voice> onGetVoices() {
        List<Voice> out = new ArrayList<>();
        for (HostVoice v : hostVoices()) {
            out.add(new Voice(v.name, v.locale, Voice.QUALITY_NORMAL, Voice.LATENCY_NORMAL, false,
                    Collections.emptySet()));
        }
        return out;
    }

    @Override public String onGetDefaultVoiceNameFor(String language, String country, String variant) {
        HostVoice v = voiceFor(language, country);
        return v == null ? null : v.name;
    }

    @Override public int onIsValidVoiceName(String name) {
        return named(name) != null ? TextToSpeech.SUCCESS : TextToSpeech.ERROR;
    }

    @Override public int onLoadVoice(String name) { return onIsValidVoiceName(name); }

    // An utterance stopped: its callback refuses the sound from then on, which ends the loop below, and
    // Windows stops rendering it (TextToSpeechService: onStop interrupts the synthesis in progress), so the
    // next utterance does not wait for the rest of a long text.
    private volatile int mStops;

    @Override protected void onStop() {
        mStops++;
        HostSpeech.nativeStop();
    }

    @Override protected void onSynthesizeText(SynthesisRequest request, SynthesisCallback callback) {
        HostVoice voice = named(request.getVoiceName());
        if (voice == null) voice = voiceFor(request.getLanguage(), request.getCountry());
        if (voice == null) {
            callback.error(TextToSpeech.ERROR_NOT_INSTALLED_YET);
            return;
        }
        String text = request.getCharSequenceText().toString();
        int stops = mStops;
        byte[] sound = HostSpeech.nativeSynthesize(voice.id, text, request.getSpeechRate() / 100.0,
                request.getPitch() / 100.0);
        if (sound == null && stops != mStops) return;  // stopped: the callback takes nothing more
        if (sound == null) {
            NativeLog.w("HostSpeech", voice.name + " could not speak a text of " + text.length() + " characters");
            callback.error(TextToSpeech.ERROR_SYNTHESIS);
            return;
        }
        ByteBuffer b = ByteBuffer.wrap(sound).order(ByteOrder.LITTLE_ENDIAN);
        int rate = b.getInt(), channels = b.getInt(), words = b.getInt();
        if (callback.start(rate, AudioFormat.ENCODING_PCM_16BIT, channels) != TextToSpeech.SUCCESS) return;
        // Where each word starts, before the sound that has it (UtteranceProgressListener.onRangeStart).
        for (int i = 0; i < words; i++) callback.rangeStart(b.getInt(), b.getInt(), b.getInt());
        int most = callback.getMaxBufferSize() & ~3;
        for (int at = b.position(); at < sound.length; at += most) {
            if (callback.audioAvailable(sound, at, Math.min(most, sound.length - at)) != TextToSpeech.SUCCESS) return;
        }
        callback.done();
    }

    // ---- the engine's data check (TextToSpeech.Engine.ACTION_CHECK_TTS_DATA) ------------------------

    static boolean isDataCheck(Intent intent) {
        return intent != null && TextToSpeech.Engine.ACTION_CHECK_TTS_DATA.equals(intent.getAction());
    }

    /** An engine's check activity shows nothing: it answers which voices ("eng-USA") are there. */
    static boolean handleDataCheck(Intent outer) {
        com.macapk.loader.app.HostResult token = com.macapk.loader.app.HostResults.claim(outer);
        if (token == null) return true;
        ArrayList<String> voices = new ArrayList<>();
        for (HostVoice v : hostVoices()) {
            String name = v.country().isEmpty() ? v.language() : v.language() + "-" + v.country();
            if (!voices.contains(name)) voices.add(name);
        }
        Intent data = new Intent();
        data.putStringArrayListExtra(TextToSpeech.Engine.EXTRA_AVAILABLE_VOICES, voices);
        data.putStringArrayListExtra(TextToSpeech.Engine.EXTRA_UNAVAILABLE_VOICES, new ArrayList<>());
        int result = voices.isEmpty() ? TextToSpeech.Engine.CHECK_VOICE_DATA_FAIL
                : TextToSpeech.Engine.CHECK_VOICE_DATA_PASS;
        ActivityHost.macapkPostOnOwner(() -> token.deliver(result, data));
        return true;
    }
}

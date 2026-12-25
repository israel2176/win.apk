// android.media.AudioSystem -- a hidden class of AOSP's, here only for what AudioFormat reads of it.
package android.media;

/** @hide */
public class AudioSystem {
    private AudioSystem() {}

    // The sample rates the API takes, as android_media_AudioSystem.cpp answers its natives.
    public static final int SAMPLE_RATE_HZ_MIN = 4000;
    public static final int SAMPLE_RATE_HZ_MAX = 192000;
}

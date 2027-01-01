package dev.winapk.ndksymbols;

import android.app.Activity;
import android.os.Bundle;
import android.util.Log;

/** Asks for every symbol of the NDK's libraries as an app's native code does (jni/probe.c) and logs the ones it
 *  is not given, an "NDKSYM" line each, then END: what symbols.py --ndk reads. */
public class ProbeActivity extends Activity {
    /** "MISSING <lib> <name>" or "NOLIB <lib>.so" a line, then "ASKED <how many names>". */
    static native String missing();

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        new Thread("ndksymbols") {
            @Override public void run() {
                try {
                    System.loadLibrary("ndksymbols");
                    for (String line : missing().split("\n")) Log.i("NDKSYM", line);
                    Log.i("NDKSYM", "END");
                } catch (Throwable t) {
                    Log.i("NDKSYM", "FAILED " + String.valueOf(t).replace('\n', ' '));
                }
                System.exit(0);
            }
        }.start();
    }
}

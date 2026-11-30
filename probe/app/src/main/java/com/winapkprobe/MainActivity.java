package com.winapkprobe;

import android.app.Activity;
import android.os.Bundle;
import android.util.Log;

public class MainActivity extends Activity {
    static { System.loadLibrary("probe"); }

    // Same signature as the protector's native scan method o.cKA.e(String,int,long,long[]).
    static native long e(String a, int b, long c, long[] d);

    @Override
    protected void onCreate(Bundle s) {
        super.onCreate(s);
        Log.i("WINAPKPROBE", "probe start; calling e() on main thread");
        try { e("/sys/fs/selinux/policy", 0, 0L, new long[]{0x1c222a0bL}); } catch (Throwable t) { Log.e("WINAPKPROBE", "main call", t); }
        new Thread(() -> {
            Log.i("WINAPKPROBE", "calling e() on worker thread");
            try { e("/sys/fs/selinux/policy", 0, 0L, new long[]{0x1c222a0bL}); } catch (Throwable t) { Log.e("WINAPKPROBE", "worker call", t); }
            Log.i("WINAPKPROBE", "probe end");
        }, "probe-worker").start();
    }
}

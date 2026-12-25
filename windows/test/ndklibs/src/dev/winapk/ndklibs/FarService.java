package dev.winapk.ndklibs;

import android.app.Service;
import android.content.Intent;
import android.os.IBinder;

/** A binder made by native code, in a process of its own. */
public class FarService extends Service {
    private final IBinder binder = ProbeActivity.nativeBinder();

    @Override public IBinder onBind(Intent intent) { return binder; }
}

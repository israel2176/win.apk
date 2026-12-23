package androidx.test;

import android.content.Context;

/** The one call the module makes of androidx.test: its context, the application's. */
public final class InstrumentationRegistry {
    public static volatile Context context;

    private InstrumentationRegistry() {}

    public static Context getContext() {
        return context;
    }
}

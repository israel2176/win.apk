package dev.winapk.ctesque;

import android.app.Application;
import android.os.Build;
import androidx.test.core.app.ApplicationProvider;

/** What the tests ask of Robolectric's environment, answered by the running app. build.sh names it in the
 *  tests in place of org.robolectric.RuntimeEnvironment, which Win.apk's aosp-graphics.jar has one of its own of. */
public class RuntimeEnvironment {
    public static Application getApplication() {
        return ApplicationProvider.getApplicationContext();
    }

    public static int getApiLevel() {
        return Build.VERSION.SDK_INT;
    }
}

package org.robolectric.shadows;

/** Its idle() is a device's wait for the main thread. */
public class ShadowLooper {
    public void idle() {
        androidx.test.platform.app.InstrumentationRegistry.getInstrumentation().waitForIdleSync();
    }
}

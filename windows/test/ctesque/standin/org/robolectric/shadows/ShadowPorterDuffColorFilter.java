package org.robolectric.shadows;

public class ShadowPorterDuffColorFilter {
    public int getColor() {
        throw new UnsupportedOperationException();
    }

    public android.graphics.PorterDuff.Mode getMode() {
        throw new UnsupportedOperationException();
    }
}

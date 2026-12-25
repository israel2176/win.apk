package org.robolectric.shadows;

public class ShadowDrawable {
    public int getCreatedFromResId() {
        throw new UnsupportedOperationException();
    }

    public boolean isStartInitiated() {
        throw new UnsupportedOperationException();
    }

    public static android.graphics.drawable.Drawable createFromResourceId(int id) {
        throw new org.junit.AssumptionViolatedException("asks for a drawable of Robolectric's");
    }
}

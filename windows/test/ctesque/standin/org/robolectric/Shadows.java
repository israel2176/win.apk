package org.robolectric;

import android.graphics.PorterDuffColorFilter;
import android.graphics.drawable.Drawable;
import android.os.Looper;
import org.robolectric.shadow.api.Shadow;
import org.robolectric.shadows.ShadowDrawable;
import org.robolectric.shadows.ShadowLooper;
import org.robolectric.shadows.ShadowPorterDuffColorFilter;

public class Shadows {
    public static ShadowDrawable shadowOf(Drawable drawable) {
        return Shadow.extract(drawable);
    }

    public static ShadowPorterDuffColorFilter shadowOf(PorterDuffColorFilter filter) {
        return Shadow.extract(filter);
    }

    public static ShadowLooper shadowOf(Looper looper) {
        return new ShadowLooper();
    }
}

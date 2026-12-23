package com.android.compatibility.common.util;

import android.os.Build;

/** The one call the module makes of CTS's utilities: a device whose vendor part is as new as the system. */
public final class PropertyUtil {
    private PropertyUtil() {}

    public static boolean isVendorApiLevelAtLeast(int expected) {
        return Build.VERSION.SDK_INT >= expected;
    }
}

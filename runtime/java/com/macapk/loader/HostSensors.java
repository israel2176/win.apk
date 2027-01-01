// HostSensors -- the PC's sensors, which android.hardware.SensorManager's are.
//
// A tablet or a 2-in-1 has an accelerometer, a gyroscope and a light sensor that Windows reads
// (Windows.Devices.Sensors, windows/host/native_sensor.cpp); a desktop PC has none. SensorManager
// builds its sensor list from catalog(), PackageManager's android.hardware.sensor.* features follow
// it, and a listener's events are read() when they are due. The values come in Android's units and
// axes (windows/host/sensor_model.h). The NDK's ASensorManager answers from the same sensors.
//
// On a plain JVM (a test with no host) the natives are not bound: no sensor.
package com.macapk.loader;

import java.util.HashMap;
import java.util.Map;

public final class HostSensors {
    private HostSensors() {}

    private static final int[] NONE = new int[0];
    private static int[] sCatalog;

    /** {type, minDelayUs, reportingMode} of each sensor the PC has, in the order of the sensor
     *  list. Asked of Windows once: the sensors of a PC do not come and go while an app runs. */
    public static synchronized int[] catalog() {
        if (sCatalog == null) {
            int[] c;
            try {
                c = nativeCatalog();
            } catch (UnsatisfiedLinkError e) {
                c = null;
            }
            sCatalog = c != null && c.length % 3 == 0 ? c : NONE;
        }
        return sCatalog;
    }

    /** The Sensor.TYPE_* of the sensors the PC has. */
    public static int[] types() {
        int[] c = catalog();
        int[] out = new int[c.length / 3];
        for (int i = 0; i < out.length; i++) out[i] = c[i * 3];
        return out;
    }

    /** {maxRange, resolution} of the sensor of `type`. */
    public static float[] range(int type) {
        float[] r = null;
        try {
            r = nativeRange(type);
        } catch (UnsatisfiedLinkError e) {
            // no host
        }
        return r != null && r.length == 2 ? r : new float[] {0f, 0f};
    }

    public static String name(int type) {
        String n = null;
        try {
            n = nativeName(type);
        } catch (UnsatisfiedLinkError e) {
            // no host
        }
        return n != null ? n : "";
    }

    /** The sensor's reading now, in SensorEvent's units and axes; null when it has none (yet).
     *  Three values long for each of the three types, as SensorEvent.values is on a device
     *  (Sensor.getMaxLengthValuesArray: 3 for the light sensor too, whose lux is values[0] and the
     *  rest 0). */
    public static float[] read(int type) {
        float[] v = new float[3];
        int n;
        try {
            n = nativeRead(type, v);
        } catch (UnsatisfiedLinkError e) {
            return null;
        }
        return n > 0 ? v : null;
    }

    // Who listens to which sensor, and how often: the host keeps the sensor at the shortest period
    // any SensorManager of the process asks of it, and lets it go when none does.
    private static final Map<Object, Map<Integer, Integer>> sRates = new HashMap<>();

    /** `owner` (a SensorManager) now reads the sensor of `type` every `periodUs` microseconds, or,
     *  with a negative period, no longer reads it. */
    public static void setRate(Object owner, int type, int periodUs) {
        int shortest = -1;
        synchronized (sRates) {
            Map<Integer, Integer> mine = sRates.get(owner);
            if (periodUs < 0) {
                if (mine == null || mine.remove(type) == null) return;
                if (mine.isEmpty()) sRates.remove(owner);
            } else {
                if (mine == null) sRates.put(owner, mine = new HashMap<>());
                mine.put(type, periodUs);
            }
            for (Map<Integer, Integer> m : sRates.values()) {
                Integer p = m.get(type);
                if (p != null && (shortest < 0 || p < shortest)) shortest = p;
            }
            try {
                nativeSetRate(type, shortest);
            } catch (UnsatisfiedLinkError e) {
                // no host
            }
        }
    }

    private static native int[] nativeCatalog();
    private static native float[] nativeRange(int type);
    private static native String nativeName(int type);
    private static native void nativeSetRate(int type, int periodUs);
    private static native int nativeRead(int type, float[] out);
}

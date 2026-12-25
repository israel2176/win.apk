// HostWakeLocks -- what keeps the PC and its display awake for the app: its wake locks (android.os.PowerManager)
// and its shown windows' FLAG_KEEP_SCREEN_ON (AospWindows), as PowerManagerService sums them up for a device.
//
// Windows is told through a power request of the app's process (windows/host/native_wake_locks.cpp), on a change
// only. It ends with the process, as a dead process's wake locks do.
package com.macapk.loader;

public final class HostWakeLocks {
    private HostWakeLocks() {}

    private static int sScreenLocks, sCpuLocks;
    private static boolean sWindow;
    private static boolean sDisplay, sSystem;   // what Windows was last told

    /** A wake lock of PowerManager's level (flags allowed) was taken or let go. The screen's levels keep the
     *  display on, and the PC with it; PARTIAL_WAKE_LOCK the PC alone. The proximity level keeps nothing awake. */
    public static synchronized void wakeLock(int levelAndFlags, boolean held) {
        int by = held ? 1 : -1;
        switch (levelAndFlags & 0xffff) {   // PowerManager.WAKE_LOCK_LEVEL_MASK
            case android.os.PowerManager.PARTIAL_WAKE_LOCK:
                sCpuLocks += by;
                break;
            case android.os.PowerManager.SCREEN_DIM_WAKE_LOCK:
            case android.os.PowerManager.SCREEN_BRIGHT_WAKE_LOCK:
            case android.os.PowerManager.FULL_WAKE_LOCK:
                sScreenLocks += by;
                break;
            default:
                return;
        }
        update();
    }

    /** Whether a shown window of the app has FLAG_KEEP_SCREEN_ON. */
    public static synchronized void windowKeepsScreenOn(boolean on) {
        sWindow = on;
        update();
    }

    static synchronized boolean displayRequired() { return sWindow || sScreenLocks > 0; }
    static synchronized boolean systemRequired() { return displayRequired() || sCpuLocks > 0; }

    private static void update() {
        boolean display = displayRequired(), system = systemRequired();
        if (display == sDisplay && system == sSystem) return;
        sDisplay = display;
        sSystem = system;
        try {
            nativeRequire(display, system);
        } catch (UnsatisfiedLinkError e) {
            // a plain JVM (a test): no host
        }
    }

    private static native void nativeRequire(boolean display, boolean system);
}

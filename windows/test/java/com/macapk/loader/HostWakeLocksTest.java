// HostWakeLocksTest -- what Windows is asked for by an app's wake locks and keep-screen-on windows
// (com.macapk.loader.HostWakeLocks): PowerManager's levels, reference counting, a lock dropped while held.
// On a plain JVM: no host, the sums alone. Prints ALL PASSED.
package com.macapk.loader;

import android.os.PowerManager;

public class HostWakeLocksTest {
    static int failures;

    static void check(String what, boolean display, boolean system) {
        boolean d = HostWakeLocks.displayRequired(), s = HostWakeLocks.systemRequired();
        boolean ok = d == display && s == system;
        System.out.println((ok ? "  ok   " : "  FAIL ") + what + ": display " + d + ", system " + s);
        if (!ok) failures++;
    }

    public static void main(String[] args) throws Exception {
        PowerManager pm = new PowerManager();
        check("nothing held", false, false);

        PowerManager.WakeLock cpu = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "test:cpu");
        cpu.acquire();
        check("partial: the PC, not the display", false, true);
        cpu.acquire();
        cpu.release();
        check("reference counted: still held", false, true);
        cpu.release();
        check("released", false, false);

        int[] screen = {PowerManager.SCREEN_DIM_WAKE_LOCK, PowerManager.SCREEN_BRIGHT_WAKE_LOCK,
                PowerManager.FULL_WAKE_LOCK, PowerManager.SCREEN_BRIGHT_WAKE_LOCK | PowerManager.ON_AFTER_RELEASE
                | PowerManager.ACQUIRE_CAUSES_WAKEUP};
        for (int level : screen) {
            PowerManager.WakeLock l = pm.newWakeLock(level, "test:screen");
            l.setReferenceCounted(false);
            l.acquire();
            l.acquire();
            check("screen level 0x" + Integer.toHexString(level), true, true);
            l.release();
            check("one release ends a lock not counted", false, false);
        }

        PowerManager.WakeLock near = pm.newWakeLock(PowerManager.PROXIMITY_SCREEN_OFF_WAKE_LOCK, "test:near");
        near.acquire();
        check("proximity keeps nothing awake", false, false);
        near.release();

        HostWakeLocks.windowKeepsScreenOn(true);
        HostWakeLocks.windowKeepsScreenOn(true);
        check("a window's FLAG_KEEP_SCREEN_ON", true, true);
        cpu.acquire();
        HostWakeLocks.windowKeepsScreenOn(false);
        check("the window gone, the partial lock left", false, true);
        cpu.release();

        dropHeld(pm);
        check("held by a dropped lock", false, true);
        for (int i = 0; i < 100 && HostWakeLocks.systemRequired(); i++) {
            System.gc();
            Thread.sleep(20);
        }
        check("a dropped lock is let go", false, false);

        System.out.println(failures == 0 ? "ALL PASSED" : failures + " FAILED");
        System.exit(failures == 0 ? 0 : 1);
    }

    private static void dropHeld(PowerManager pm) {
        pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "test:dropped").acquire();
    }
}

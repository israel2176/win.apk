/*
 * Win.apk java.base overlay: the names of the network interfaces for java.net.NetworkInterface.
 *
 * On Android java.net and native code name an interface alike (wlan0), since both ask the kernel, and
 * apps compare the two: WebRTC takes a native interface for up only when ConnectivityManager names it.
 * The JDK on Windows makes names of its own (ethernet_32769), so the runtime gives the ones getifaddrs
 * has in the guest shim (windows/src/bionic/socket.cpp, list_interfaces), by interface index.
 *
 * Only in winapk-runtime, which binds names0 (windows/host/host_natives.cpp); in any other JVM nothing
 * changes.
 */
package jdk.internal.util;

public final class WinApkNet {
    private WinApkNet() {}

    /** Whether the runtime names the interfaces. */
    public static boolean enabled() {
        return names(new int[0]) != null;
    }

    /** The name of each index's interface; an entry is null for one native code does not list (it is
     *  down), the array is null when there is no runtime to ask. */
    public static String[] names(int[] indexes) {
        try {
            return names0(indexes);
        } catch (UnsatisfiedLinkError e) {
            return null;
        }
    }

    private static native String[] names0(int[] indexes);
}

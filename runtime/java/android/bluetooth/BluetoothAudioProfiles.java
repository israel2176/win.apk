// android.bluetooth.BluetoothAudioProfiles
//
// The A2DP and HEADSET (HFP/HSP) profiles as an app sees them: which paired
// devices have them connected, for BluetoothAdapter.getProfileConnectionState
// and the BluetoothA2dp / BluetoothHeadset proxies getProfileProxy delivers.
// Not public API: those classes call it.
//
// Windows owns the audio connections: it connects a paired headset's profiles
// itself and plays through them. This only reports them (Host, by default
// com.macapk.loader.HostBluetoothClassic: windows/host/
// native_bluetooth_classic.cpp): a profile is connected when Windows has a
// link to the paired device now and installed that profile's service for it
// (the audio sink for A2DP; hands-free or headset for HEADSET). Nothing here
// connects or disconnects a profile, as AOSP's connect/disconnect are system
// APIs no app here may call.
//
// Apps such as 1MORE MUSIC wait for getProfileConnectionState(A2DP) to say
// CONNECTED before they open their own RFCOMM or GATT link to the earbuds.
//
// Where it differs from a device:
// - No ACTION_CONNECTION_STATE_CHANGED: the state is read when asked.
// - isA2dpPlaying and isAudioConnected answer false: Windows does not say.
// - Windows' list is read at most once per sTtlMs: apps poll this on their
//   main thread.
// - Without BLUETOOTH_CONNECT getProfileConnectionState answers
//   DISCONNECTED, as it did before this class (AOSP throws); the proxies'
//   queries, new here, throw as AOSP's do.
package android.bluetooth;

import com.macapk.loader.HostBluetooth;
import com.macapk.loader.HostBluetoothClassic;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

final class BluetoothAudioProfiles {
    private BluetoothAudioProfiles() {}

    /** What lies outside the process; a test's stand-in (BluetoothAudioProfilesTest). */
    interface Host {
        boolean enabled();
        boolean canConnect();
        /** HostBluetoothClassic.connectedAudio's four strings per device, null when not known. */
        String[] connectedAudio();
    }

    static Host sHost = new Host() {
        @Override public boolean enabled() {
            BluetoothAdapter adapter = BluetoothAdapter.getDefaultAdapter();
            return adapter != null && adapter.isEnabled();
        }
        @Override public boolean canConnect() { return HostBluetooth.canConnect(); }
        @Override public String[] connectedAudio() { return HostBluetoothClassic.connectedAudio(); }
    };

    /** Runs a proxy's onServiceConnected: on the main thread, as AOSP's
     *  binder callback is posted to the main looper. Tests run it in place. */
    static java.util.function.Consumer<Runnable> sPost =
            r -> new android.os.Handler(android.os.Looper.getMainLooper()).post(r);

    /** AOSP getProfileProxy for A2DP and HEADSET: true, and the proxy reaches
     *  the listener on the main thread. With the adapter off AOSP's proxy
     *  connects only once Bluetooth is on: true, and no callback. */
    static boolean getProfileProxy(BluetoothProfile.ServiceListener listener, int profile) {
        if (listener == null || !supported(profile)) return false;
        if (!sHost.enabled()) return true;
        final BluetoothProfile proxy = profile == BluetoothProfile.A2DP ? new BluetoothA2dp() : new BluetoothHeadset();
        sPost.accept(() -> listener.onServiceConnected(profile, proxy));
        return true;
    }

    /** How long Windows' list is reused, in ms; tests set 0. */
    static long sTtlMs = 1000;

    private static final Object sLock = new Object();
    private static String[] sConnected;  // as last read; null when unread
    private static long sReadAt;

    static boolean supported(int profile) {
        return profile == BluetoothProfile.A2DP || profile == BluetoothProfile.HEADSET;
    }

    private static String[] connected() {
        synchronized (sLock) {
            long now = System.nanoTime();
            if (sConnected == null || sTtlMs <= 0 || now - sReadAt > sTtlMs * 1_000_000L) {
                String[] read = sHost.connectedAudio();
                sConnected = read != null ? read : new String[0];
                sReadAt = now;
            }
            return sConnected;
        }
    }

    /** The devices with `profile` connected, in Windows' order; empty with the adapter off. */
    private static List<BluetoothDevice> devices(int profile) {
        if (!sHost.enabled()) return Collections.emptyList();
        String[] c = connected();
        List<BluetoothDevice> out = new ArrayList<>();
        for (int i = 0; i + 3 < c.length; i += 4) {
            int mask = 0, cod = 0;
            try { mask = Integer.parseInt(c[i + 3]); } catch (NumberFormatException ignored) {}
            if ((mask & (1 << profile)) == 0) continue;
            try { cod = Integer.parseInt(c[i + 2]); } catch (NumberFormatException ignored) {}
            out.add(new BluetoothDevice(c[i + 1], c[i].isEmpty() ? null : c[i], cod));
        }
        return out;
    }

    /** AOSP BluetoothAdapter.getProfileConnectionState for A2DP and HEADSET. */
    static int adapterState(int profile) {
        if (!supported(profile) || !sHost.enabled() || !sHost.canConnect()) {
            return BluetoothProfile.STATE_DISCONNECTED;
        }
        return devices(profile).isEmpty() ? BluetoothProfile.STATE_DISCONNECTED : BluetoothProfile.STATE_CONNECTED;
    }

    /** A proxy's getConnectedDevices. */
    static List<BluetoothDevice> connectedDevices(int profile, String what) {
        if (!sHost.enabled()) return Collections.emptyList();
        if (!sHost.canConnect()) throw HostBluetooth.denied(HostBluetooth.PERM_CONNECT, what);
        return devices(profile);
    }

    /** A proxy's getConnectionState(device). */
    static int state(int profile, BluetoothDevice device, String what) {
        if (device == null) return BluetoothProfile.STATE_DISCONNECTED;
        for (BluetoothDevice d : connectedDevices(profile, what)) {
            if (d.getAddress().equalsIgnoreCase(device.getAddress())) return BluetoothProfile.STATE_CONNECTED;
        }
        return BluetoothProfile.STATE_DISCONNECTED;
    }

    /** A proxy's getDevicesMatchingConnectionStates: only CONNECTED devices are known. */
    static List<BluetoothDevice> matching(int profile, int[] states, String what) {
        List<BluetoothDevice> connected = connectedDevices(profile, what);
        if (states != null) {
            for (int s : states) {
                if (s == BluetoothProfile.STATE_CONNECTED) return connected;
            }
        }
        return Collections.emptyList();
    }
}

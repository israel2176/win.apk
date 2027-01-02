// android.bluetooth.BluetoothAudioProfiles
//
// The A2DP and HEADSET (HFP/HSP) profiles as an app sees them: which paired
// devices have them connected, for BluetoothAdapter.getProfileConnectionState,
// BluetoothDevice.isConnected and the BluetoothA2dp / BluetoothHeadset proxies
// getProfileProxy delivers, and the broadcasts a device sends when a headset
// connects or goes. Not public API: those classes call it.
//
// Windows owns the audio connections: it connects a paired headset's profiles
// itself and plays through them. This only reports them (Host, by default
// com.macapk.loader.HostBluetoothClassic: windows/host/
// native_bluetooth_classic.cpp): a profile is connected when Windows has a
// link to the paired device now and installed that profile's service for it
// (the audio sink for A2DP; hands-free or headset for HEADSET). Nothing here
// connects or disconnects a profile: AOSP's connect/disconnect are system
// APIs no app here may call.
//
// Apps such as 1MORE MUSIC wait for getProfileConnectionState(A2DP) to say
// CONNECTED, or for ACL_CONNECTED and the profiles' CONNECTION_STATE_CHANGED,
// before they open their own RFCOMM or GATT link to the earbuds.
//
// Broadcasts: once the app has used any of this, a watcher thread reads
// Windows' list every sPollMs and, for each change, sends what AOSP 14's
// stack sends, in its order: on a connect ACL_CONNECTED, the adapter's
// CONNECTION_STATE_CHANGED (the first connected device), each profile's
// CONNECTION_STATE_CHANGED CONNECTING then CONNECTED (HEADSET before A2DP),
// and a profile's ACTIVE_DEVICE_CHANGED when its active device changes; on a
// disconnect the reverse, DISCONNECTING then DISCONNECTED, ACL_DISCONNECTED
// last. Devices already connected when the watcher starts get none, as on a
// device for an app started after the headset connected. Only with
// BLUETOOTH_CONNECT, the permission AOSP sends them with.
//
// Where it differs from a device:
// - A change is seen up to sPollMs late (Windows is asked, not listened to).
// - The active device is the first connected one in Windows' list, not
//   Windows' default audio endpoint.
// - isA2dpPlaying and isAudioConnected answer false: Windows does not say.
// - Without BLUETOOTH_CONNECT getProfileConnectionState answers
//   DISCONNECTED, as it did before this class (AOSP throws); the proxies'
//   queries, new here, throw as AOSP's do.
package android.bluetooth;

import android.content.Intent;

import com.macapk.loader.HostBluetooth;
import com.macapk.loader.HostBluetoothClassic;

import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

final class BluetoothAudioProfiles {
    private BluetoothAudioProfiles() {}

    private static final String TAG = "BluetoothAudio";

    /** BluetoothA2dp / BluetoothHeadset ACTION_ACTIVE_DEVICE_CHANGED (hidden on AOSP). */
    static final String A2DP_ACTIVE_DEVICE_CHANGED =
            "android.bluetooth.a2dp.profile.action.ACTIVE_DEVICE_CHANGED";
    static final String HEADSET_ACTIVE_DEVICE_CHANGED =
            "android.bluetooth.headset.profile.action.ACTIVE_DEVICE_CHANGED";

    /** What lies outside the process; a test's stand-in (BluetoothAudioProfilesTest). */
    interface Host {
        boolean enabled();
        boolean canConnect();
        /** HostBluetoothClassic.connectedAudio's four strings per device, null when not known. */
        String[] connectedAudio();
        void sendBroadcast(Intent intent);
    }

    static Host sHost = new Host() {
        @Override public boolean enabled() {
            BluetoothAdapter adapter = BluetoothAdapter.getDefaultAdapter();
            return adapter != null && adapter.isEnabled();
        }
        @Override public boolean canConnect() { return HostBluetooth.canConnect(); }
        @Override public String[] connectedAudio() { return HostBluetoothClassic.connectedAudio(); }
        @Override public void sendBroadcast(Intent intent) {
            android.app.Application app = com.macapk.loader.app.Apps.current();
            if (app == null) return;
            intent.setPackage(app.getPackageName());
            app.sendBroadcast(intent);
        }
    };

    /** Runs a proxy's onServiceConnected: on the main thread, as AOSP's
     *  binder callback is posted to the main looper. Tests run it in place. */
    static java.util.function.Consumer<Runnable> sPost =
            r -> new android.os.Handler(android.os.Looper.getMainLooper()).post(r);

    /** How long Windows' list is reused by queries, in ms; tests set 0. */
    static long sTtlMs = 1000;
    /** How often the watcher reads it for broadcasts, in ms; 0 starts no watcher (tests poll()). */
    static long sPollMs = 2000;

    /** A connected device as Windows reports it. */
    private static final class Entry {
        final String name, address;
        final int classOfDevice, mask;
        Entry(String name, String address, int classOfDevice, int mask) {
            this.name = name;
            this.address = address;
            this.classOfDevice = classOfDevice;
            this.mask = mask;
        }
        BluetoothDevice device() { return new BluetoothDevice(address, name, classOfDevice); }
        boolean has(int profile) { return (mask & (1 << profile)) != 0; }
    }

    private static final Object sLock = new Object();
    private static List<Entry> sConnected;  // as last read; null when unread
    private static long sReadAt;
    private static boolean sKnown;  // whether Windows gave the list at the last read
    private static Thread sWatcher;
    private static Map<String, Entry> sWatched;  // what the watcher last reported, by address

    static boolean supported(int profile) {
        return profile == BluetoothProfile.A2DP || profile == BluetoothProfile.HEADSET;
    }

    private static List<Entry> parse(String[] c) {
        List<Entry> out = new ArrayList<>();
        for (int i = 0; c != null && i + 3 < c.length; i += 4) {
            int mask = 0, cod = 0;
            try { mask = Integer.parseInt(c[i + 3]); } catch (NumberFormatException ignored) {}
            try { cod = Integer.parseInt(c[i + 2]); } catch (NumberFormatException ignored) {}
            if (mask == 0 || !BluetoothAdapter.checkBluetoothAddress(c[i + 1].toUpperCase())) continue;
            out.add(new Entry(c[i].isEmpty() ? null : c[i], c[i + 1].toUpperCase(), cod, mask));
        }
        return out;
    }

    /** Windows' list, read anew when older than sTtlMs (or when `fresh`). */
    private static List<Entry> connected(boolean fresh) {
        synchronized (sLock) {
            long now = System.nanoTime();
            if (fresh || sConnected == null || sTtlMs <= 0 || now - sReadAt > sTtlMs * 1_000_000L) {
                String[] read = sHost.connectedAudio();
                sKnown = read != null;
                sConnected = parse(read);
                sReadAt = now;
            }
            return sConnected;
        }
    }

    /** The devices with `profile` connected, in Windows' order; empty with the adapter off. */
    private static List<BluetoothDevice> devices(int profile) {
        watch();
        if (!sHost.enabled()) return Collections.emptyList();
        List<BluetoothDevice> out = new ArrayList<>();
        for (Entry e : connected(false)) {
            if (e.has(profile)) out.add(e.device());
        }
        return out;
    }

    // ---- queries -----------------------------------------------------------------

    /** AOSP getProfileProxy for A2DP and HEADSET: true, and the proxy reaches
     *  the listener on the main thread. With the adapter off AOSP's proxy
     *  connects only once Bluetooth is on: true, and no callback. */
    static boolean getProfileProxy(BluetoothProfile.ServiceListener listener, int profile) {
        if (listener == null || !supported(profile)) return false;
        watch();
        if (!sHost.enabled()) return true;
        final BluetoothProfile proxy = profile == BluetoothProfile.A2DP ? new BluetoothA2dp() : new BluetoothHeadset();
        sPost.accept(() -> listener.onServiceConnected(profile, proxy));
        return true;
    }

    /** AOSP BluetoothAdapter.getProfileConnectionState for A2DP and HEADSET. */
    static int adapterState(int profile) {
        if (!supported(profile) || !sHost.enabled() || !sHost.canConnect()) {
            watch();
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

    /** A proxy's getActiveDevice (hidden on AOSP, apps call it by reflection):
     *  the first device with the profile connected, null when none. */
    static BluetoothDevice activeDevice(int profile, String what) {
        List<BluetoothDevice> connected = connectedDevices(profile, what);
        return connected.isEmpty() ? null : connected.get(0);
    }

    /** BluetoothDevice.isConnected for an audio device: whether Windows has
     *  it connected. False without BLUETOOTH_CONNECT, as before this class. */
    static boolean isConnected(String address) {
        if (address == null || !sHost.enabled() || !sHost.canConnect()) return false;
        watch();
        for (Entry e : connected(false)) {
            if (e.address.equalsIgnoreCase(address)) return true;
        }
        return false;
    }

    // ---- broadcasts --------------------------------------------------------------

    /** Starts the watcher once; the first poll is the baseline. */
    private static void watch() {
        synchronized (sLock) {
            if (sWatcher != null || sPollMs <= 0) return;
            sWatcher = new Thread(() -> {
                for (;;) {
                    try {
                        poll();
                    } catch (Throwable t) {
                        android.util.Log.w(TAG, "watching Windows' audio devices: " + t);
                    }
                    try {
                        Thread.sleep(sPollMs);
                    } catch (InterruptedException e) {
                        return;
                    }
                }
            }, "bt-audio-watch");
            sWatcher.setDaemon(true);
            sWatcher.start();
        }
    }

    /** Reads Windows' list and sends the broadcasts for what changed since the
     *  last poll. The first poll only records. Package-private for tests. */
    static void poll() {
        boolean on = sHost.enabled();
        Map<String, Entry> now = new LinkedHashMap<>();
        if (on) {
            synchronized (sLock) {
                List<Entry> read = connected(true);
                // A list Windows could not give is not known, not empty: what was last reported stands, or
                // one failed read would be broadcast as every headset disconnecting and connecting again.
                if (!sKnown) return;
                for (Entry e : read) now.put(e.address, e);
            }
        }
        List<Intent> out = new ArrayList<>();
        synchronized (sLock) {
            Map<String, Entry> before = sWatched;
            sWatched = now;
            if (before == null) return;
            for (Entry gone : before.values()) {
                Entry still = now.get(gone.address);
                if (still == null) {
                    disconnected(gone, gone.mask, out);
                } else if ((gone.mask & ~still.mask) != 0) {
                    profiles(gone, gone.mask & ~still.mask, false, out);
                }
            }
            if (!before.isEmpty() && now.isEmpty()) {
                out.add(adapterState(lastGone(before), BluetoothAdapter.STATE_CONNECTED,
                        BluetoothAdapter.STATE_DISCONNECTED));
            }
            boolean firstConnect = before.isEmpty() && !now.isEmpty();
            for (Entry e : now.values()) {
                Entry was = before.get(e.address);
                if (was == null) {
                    out.add(device(BluetoothDevice.ACTION_ACL_CONNECTED, e));
                    if (firstConnect) {
                        out.add(adapterState(e, BluetoothAdapter.STATE_DISCONNECTED, BluetoothAdapter.STATE_CONNECTED));
                        firstConnect = false;
                    }
                    profiles(e, e.mask, true, out);
                } else if ((e.mask & ~was.mask) != 0) {
                    profiles(e, e.mask & ~was.mask, true, out);
                }
            }
            // Each profile's active device: the first device that has it.
            activeChanged(before, now, BluetoothProfile.A2DP, A2DP_ACTIVE_DEVICE_CHANGED, out);
            activeChanged(before, now, BluetoothProfile.HEADSET, HEADSET_ACTIVE_DEVICE_CHANGED, out);
        }
        if (out.isEmpty()) return;
        if (!sHost.canConnect()) return;
        for (Intent i : out) {
            android.util.Log.i(TAG, i.getAction() + " " + describe(i));
            sHost.sendBroadcast(i);
        }
    }

    private static String first(Map<String, Entry> m, int profile) {
        for (Entry e : m.values()) {
            if (e.has(profile)) return e.address;
        }
        return null;
    }

    private static void activeChanged(Map<String, Entry> before, Map<String, Entry> now, int profile,
            String action, List<Intent> out) {
        String was = first(before, profile), is = first(now, profile);
        if (is == null ? was == null : is.equals(was)) return;
        out.add(active(action, is == null ? null : now.get(is)));
    }

    private static Entry lastGone(Map<String, Entry> m) {
        Entry last = null;
        for (Entry e : m.values()) last = e;
        return last;
    }

    private static void disconnected(Entry e, int mask, List<Intent> out) {
        profiles(e, mask, false, out);
        out.add(device(BluetoothDevice.ACTION_ACL_DISCONNECTED, e));
    }

    /** CONNECTION_STATE_CHANGED for each profile in `mask`, HEADSET first on a
     *  connect and A2DP first on a disconnect, each through its middle state. */
    private static void profiles(Entry e, int mask, boolean connect, List<Intent> out) {
        int[] order = connect ? new int[] {BluetoothProfile.HEADSET, BluetoothProfile.A2DP}
                : new int[] {BluetoothProfile.A2DP, BluetoothProfile.HEADSET};
        for (int p : order) {
            if ((mask & (1 << p)) == 0) continue;
            String action = p == BluetoothProfile.A2DP ? BluetoothA2dp.ACTION_CONNECTION_STATE_CHANGED
                    : BluetoothHeadset.ACTION_CONNECTION_STATE_CHANGED;
            if (connect) {
                out.add(profileState(action, e, BluetoothProfile.STATE_DISCONNECTED, BluetoothProfile.STATE_CONNECTING));
                out.add(profileState(action, e, BluetoothProfile.STATE_CONNECTING, BluetoothProfile.STATE_CONNECTED));
            } else {
                out.add(profileState(action, e, BluetoothProfile.STATE_CONNECTED, BluetoothProfile.STATE_DISCONNECTING));
                out.add(profileState(action, e, BluetoothProfile.STATE_DISCONNECTING, BluetoothProfile.STATE_DISCONNECTED));
            }
        }
    }

    private static Intent device(String action, Entry e) {
        Intent i = new Intent(action);
        i.putExtra(BluetoothDevice.EXTRA_DEVICE, e.device());
        i.putExtra(BluetoothDevice.EXTRA_TRANSPORT, BluetoothDevice.TRANSPORT_BREDR);
        return i;
    }

    private static Intent profileState(String action, Entry e, int previous, int state) {
        Intent i = new Intent(action);
        i.putExtra(BluetoothDevice.EXTRA_DEVICE, e.device());
        i.putExtra(BluetoothProfile.EXTRA_PREVIOUS_STATE, previous);
        i.putExtra(BluetoothProfile.EXTRA_STATE, state);
        return i;
    }

    private static Intent adapterState(Entry e, int previous, int state) {
        Intent i = new Intent(BluetoothAdapter.ACTION_CONNECTION_STATE_CHANGED);
        i.putExtra(BluetoothDevice.EXTRA_DEVICE, e.device());
        i.putExtra(BluetoothAdapter.EXTRA_PREVIOUS_CONNECTION_STATE, previous);
        i.putExtra(BluetoothAdapter.EXTRA_CONNECTION_STATE, state);
        return i;
    }

    private static Intent active(String action, Entry e) {
        Intent i = new Intent(action);
        i.putExtra(BluetoothDevice.EXTRA_DEVICE, e == null ? null : e.device());
        return i;
    }

    private static String describe(Intent i) {
        Object d = i.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE);
        String s = d instanceof BluetoothDevice ? ((BluetoothDevice) d).getAddress() : "none";
        if (i.hasExtra(BluetoothProfile.EXTRA_STATE)) {
            s += " " + i.getIntExtra(BluetoothProfile.EXTRA_PREVIOUS_STATE, -1) + "->"
                    + i.getIntExtra(BluetoothProfile.EXTRA_STATE, -1);
        }
        if (i.hasExtra(BluetoothAdapter.EXTRA_CONNECTION_STATE)) {
            s += " " + i.getIntExtra(BluetoothAdapter.EXTRA_PREVIOUS_CONNECTION_STATE, -1) + "->"
                    + i.getIntExtra(BluetoothAdapter.EXTRA_CONNECTION_STATE, -1);
        }
        return s;
    }
}

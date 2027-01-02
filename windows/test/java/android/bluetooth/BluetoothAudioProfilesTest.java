// BluetoothAudioProfilesTest -- A2DP and HEADSET as an app sees them (BluetoothAudioProfiles, through
// BluetoothAdapter.getProfileConnectionState, getProfileProxy and the BluetoothA2dp / BluetoothHeadset
// proxies) over a stand-in for Windows (BluetoothAudioProfiles.Host), on a plain JVM: a paired device
// Windows has connected with the audio sink makes A2DP CONNECTED, hands-free makes HEADSET CONNECTED;
// nothing connected, the adapter off or no BLUETOOTH_CONNECT is DISCONNECTED; the proxy reaches the
// listener for A2DP and HEADSET only; the proxies' queries (connected devices, a device's state, the
// states matched) and their SecurityException without the permission; connect/disconnect, which apps
// call by reflection, exist and answer false; Windows' list is read at most once per sTtlMs.
package android.bluetooth;

import java.util.ArrayList;
import java.util.List;

public class BluetoothAudioProfilesTest {
    static int failures;

    static void check(String what, Object got, Object want) {
        boolean ok = want == null ? got == null : want.equals(got);
        System.out.println((ok ? "  ok   " : "  FAIL ") + what + ": " + got + (ok ? "" : " (want " + want + ")"));
        if (!ok) failures++;
    }

    static final String EARBUDS = "AA:BB:CC:DD:EE:01", SPEAKER = "AA:BB:CC:DD:EE:02";
    static final int A2DP_BIT = 1 << BluetoothProfile.A2DP, HEADSET_BIT = 1 << BluetoothProfile.HEADSET;

    static final class FakeHost implements BluetoothAudioProfiles.Host {
        boolean enabled = true, connect = true;
        String[] connected = new String[0];
        int reads;
        final List<android.content.Intent> sent = new ArrayList<>();
        @Override public void sendBroadcast(android.content.Intent intent) { sent.add(intent); }
        @Override public boolean enabled() { return enabled; }
        @Override public boolean canConnect() { return connect; }
        @Override public String[] connectedAudio() {
            reads++;
            return connected;
        }
    }

    static final class Listener implements BluetoothProfile.ServiceListener {
        final List<Integer> profiles = new ArrayList<>();
        final List<BluetoothProfile> proxies = new ArrayList<>();
        @Override public void onServiceConnected(int profile, BluetoothProfile proxy) {
            profiles.add(profile);
            proxies.add(proxy);
        }
        @Override public void onServiceDisconnected(int profile) {}
    }

    static String addresses(List<BluetoothDevice> devices) {
        StringBuilder b = new StringBuilder();
        for (BluetoothDevice d : devices) b.append(b.length() == 0 ? "" : ",").append(d.getAddress());
        return b.toString();
    }

    static String thrown(Runnable r) {
        try {
            r.run();
            return "none";
        } catch (SecurityException e) {
            return "SecurityException";
        }
    }

    public static void main(String[] args) {
        FakeHost host = new FakeHost();
        BluetoothAudioProfiles.sHost = host;
        BluetoothAudioProfiles.sTtlMs = 0;
        BluetoothAudioProfiles.sPost = Runnable::run;
        BluetoothAudioProfiles.sPollMs = 0;
        BluetoothAdapter adapter = new BluetoothAdapter();
        android.content.Context context = new android.content.ContextWrapper(null);

        System.out.println("nothing connected");
        check("A2DP", adapter.getProfileConnectionState(BluetoothProfile.A2DP), BluetoothProfile.STATE_DISCONNECTED);
        check("HEADSET", adapter.getProfileConnectionState(BluetoothProfile.HEADSET), BluetoothProfile.STATE_DISCONNECTED);

        System.out.println("earbuds with A2DP and hands-free, a speaker with A2DP only");
        host.connected = new String[] {
            "1MORE ComfoBuds", EARBUDS, "2360324", String.valueOf(A2DP_BIT | HEADSET_BIT),
            "Speaker", SPEAKER, "2360340", String.valueOf(A2DP_BIT),
        };
        check("A2DP", adapter.getProfileConnectionState(BluetoothProfile.A2DP), BluetoothProfile.STATE_CONNECTED);
        check("HEADSET", adapter.getProfileConnectionState(BluetoothProfile.HEADSET), BluetoothProfile.STATE_CONNECTED);
        check("HEALTH (no such profile here)", adapter.getProfileConnectionState(BluetoothProfile.HEALTH),
                BluetoothProfile.STATE_DISCONNECTED);

        System.out.println("proxies");
        Listener listener = new Listener();
        check("getProfileProxy(A2DP)", adapter.getProfileProxy(context, listener, BluetoothProfile.A2DP), true);
        check("getProfileProxy(HEADSET)", adapter.getProfileProxy(context, listener, BluetoothProfile.HEADSET), true);
        check("getProfileProxy(HEALTH)", adapter.getProfileProxy(context, listener, BluetoothProfile.HEALTH), false);
        check("getProfileProxy(null context)", adapter.getProfileProxy(null, listener, BluetoothProfile.A2DP), false);
        check("getProfileProxy(null listener)", adapter.getProfileProxy(context, null, BluetoothProfile.A2DP), false);
        check("listener called for", listener.profiles.toString(), "[2, 1]");
        BluetoothA2dp a2dp = (BluetoothA2dp) listener.proxies.get(0);
        BluetoothHeadset headset = (BluetoothHeadset) listener.proxies.get(1);
        check("A2DP connected devices", addresses(a2dp.getConnectedDevices()), EARBUDS + "," + SPEAKER);
        check("HEADSET connected devices", addresses(headset.getConnectedDevices()), EARBUDS);
        check("A2DP state of the speaker", a2dp.getConnectionState(adapter.getRemoteDevice(SPEAKER)),
                BluetoothProfile.STATE_CONNECTED);
        check("HEADSET state of the speaker", headset.getConnectionState(adapter.getRemoteDevice(SPEAKER)),
                BluetoothProfile.STATE_DISCONNECTED);
        check("state, lower-case address", a2dp.getConnectionState(adapter.getRemoteDevice("aa:bb:cc:dd:ee:01")),
                BluetoothProfile.STATE_CONNECTED);
        check("state of null", a2dp.getConnectionState(null), BluetoothProfile.STATE_DISCONNECTED);
        check("matching CONNECTED", addresses(headset.getDevicesMatchingConnectionStates(
                new int[] {BluetoothProfile.STATE_CONNECTED})), EARBUDS);
        check("matching DISCONNECTED", addresses(headset.getDevicesMatchingConnectionStates(
                new int[] {BluetoothProfile.STATE_DISCONNECTED})), "");
        check("A2DP connect (reflection)", invoke(a2dp, "connect"), false);
        check("A2DP disconnect (reflection)", invoke(a2dp, "disconnect"), false);
        check("HEADSET connect (reflection)", invoke(headset, "connect"), false);
        check("isA2dpPlaying", a2dp.isA2dpPlaying(adapter.getRemoteDevice(EARBUDS)), false);
        check("A2DP active device (reflection)", address(invoke0(a2dp, "getActiveDevice")), EARBUDS);
        check("earbuds isConnected", adapter.getRemoteDevice(EARBUDS).isConnected(), true);
        check("unknown device isConnected", adapter.getRemoteDevice("11:22:33:44:55:66").isConnected(), false);

        System.out.println("no BLUETOOTH_CONNECT");
        host.connect = false;
        check("adapter state A2DP", adapter.getProfileConnectionState(BluetoothProfile.A2DP),
                BluetoothProfile.STATE_DISCONNECTED);
        check("proxy getConnectedDevices", thrown(a2dp::getConnectedDevices), "SecurityException");
        check("proxy getConnectionState",
                thrown(() -> headset.getConnectionState(adapter.getRemoteDevice(EARBUDS))), "SecurityException");
        host.connect = true;

        System.out.println("adapter off");
        host.enabled = false;
        check("A2DP", adapter.getProfileConnectionState(BluetoothProfile.A2DP), BluetoothProfile.STATE_DISCONNECTED);
        check("proxy getConnectedDevices", addresses(a2dp.getConnectedDevices()), "");
        Listener off = new Listener();
        check("getProfileProxy", adapter.getProfileProxy(context, off, BluetoothProfile.A2DP), true);
        check("no callback while off", off.profiles.size(), 0);
        host.enabled = true;

        System.out.println("host without the list (no natives)");
        host.connected = null;
        check("A2DP", adapter.getProfileConnectionState(BluetoothProfile.A2DP), BluetoothProfile.STATE_DISCONNECTED);
        check("proxy getConnectedDevices", addresses(a2dp.getConnectedDevices()), "");

        System.out.println("broadcasts: connect, add a profile, disconnect");
        host.connected = new String[0];
        host.sent.clear();
        BluetoothAudioProfiles.poll();  // baseline: nothing
        check("baseline sends nothing", host.sent.size(), 0);
        host.connected = new String[] {"1MORE ComfoBuds", EARBUDS, "2360324", String.valueOf(A2DP_BIT)};
        BluetoothAudioProfiles.poll();
        check("on connect", events(host.sent),
                "ACL_CONNECTED " + EARBUDS + "; adapter " + EARBUDS + " 0->2; "
                + "a2dp " + EARBUDS + " 0->1; a2dp " + EARBUDS + " 1->2; a2dp-active " + EARBUDS);
        host.sent.clear();
        BluetoothAudioProfiles.poll();
        check("no change sends nothing", host.sent.size(), 0);
        host.connected = new String[] {"1MORE ComfoBuds", EARBUDS, "2360324", String.valueOf(A2DP_BIT | HEADSET_BIT)};
        BluetoothAudioProfiles.poll();
        check("hands-free added", events(host.sent), "headset " + EARBUDS + " 0->1; headset " + EARBUDS + " 1->2; "
                + "headset-active " + EARBUDS);
        host.sent.clear();
        String[] known = host.connected;
        host.connected = null;
        BluetoothAudioProfiles.poll();
        check("a list Windows could not give sends nothing", host.sent.size(), 0);
        host.connected = known;
        BluetoothAudioProfiles.poll();
        check("and nothing when it is read again", host.sent.size(), 0);
        host.connected = new String[0];
        BluetoothAudioProfiles.poll();
        check("on disconnect", events(host.sent),
                "a2dp " + EARBUDS + " 2->3; a2dp " + EARBUDS + " 3->0; headset " + EARBUDS + " 2->3; headset "
                + EARBUDS + " 3->0; ACL_DISCONNECTED " + EARBUDS + "; adapter " + EARBUDS + " 2->0; "
                + "a2dp-active none; headset-active none");
        host.sent.clear();
        host.connect = false;
        host.connected = new String[] {"Speaker", SPEAKER, "0", String.valueOf(A2DP_BIT)};
        BluetoothAudioProfiles.poll();
        check("no broadcasts without BLUETOOTH_CONNECT", host.sent.size(), 0);
        host.connect = true;
        host.connected = new String[0];
        BluetoothAudioProfiles.poll();
        host.sent.clear();
        host.enabled = false;
        host.connected = new String[] {"Speaker", SPEAKER, "0", String.valueOf(A2DP_BIT)};
        BluetoothAudioProfiles.poll();
        check("none with the adapter off", host.sent.size(), 0);
        host.enabled = true;

        System.out.println("cache");
        host.connected = new String[] {"Speaker", SPEAKER, "0", String.valueOf(A2DP_BIT)};
        BluetoothAudioProfiles.sTtlMs = 60_000;
        adapter.getProfileConnectionState(BluetoothProfile.A2DP);  // read once
        host.reads = 0;
        for (int i = 0; i < 50; i++) adapter.getProfileConnectionState(BluetoothProfile.A2DP);
        check("Windows' list read within the TTL", host.reads, 0);

        System.out.println(failures == 0 ? "ALL PASSED" : failures + " FAILED");
        System.exit(failures == 0 ? 0 : 1);
    }

    static String address(Object device) {
        return device instanceof BluetoothDevice ? ((BluetoothDevice) device).getAddress() : String.valueOf(device);
    }

    static String events(List<android.content.Intent> sent) {
        StringBuilder b = new StringBuilder();
        for (android.content.Intent i : sent) {
            String a = i.getAction();
            Object d = i.getParcelableExtra(BluetoothDevice.EXTRA_DEVICE);
            String dev = d instanceof BluetoothDevice ? ((BluetoothDevice) d).getAddress() : "none";
            String e;
            if (a.equals(BluetoothDevice.ACTION_ACL_CONNECTED)) e = "ACL_CONNECTED " + dev;
            else if (a.equals(BluetoothDevice.ACTION_ACL_DISCONNECTED)) e = "ACL_DISCONNECTED " + dev;
            else if (a.equals(BluetoothAdapter.ACTION_CONNECTION_STATE_CHANGED)) e = "adapter " + dev + " "
                    + i.getIntExtra(BluetoothAdapter.EXTRA_PREVIOUS_CONNECTION_STATE, -1) + "->"
                    + i.getIntExtra(BluetoothAdapter.EXTRA_CONNECTION_STATE, -1);
            else if (a.equals(BluetoothA2dp.ACTION_CONNECTION_STATE_CHANGED)) e = "a2dp " + dev + " "
                    + i.getIntExtra(BluetoothProfile.EXTRA_PREVIOUS_STATE, -1) + "->" + i.getIntExtra(BluetoothProfile.EXTRA_STATE, -1);
            else if (a.equals(BluetoothHeadset.ACTION_CONNECTION_STATE_CHANGED)) e = "headset " + dev + " "
                    + i.getIntExtra(BluetoothProfile.EXTRA_PREVIOUS_STATE, -1) + "->" + i.getIntExtra(BluetoothProfile.EXTRA_STATE, -1);
            else if (a.equals(BluetoothAudioProfiles.A2DP_ACTIVE_DEVICE_CHANGED)) e = "a2dp-active " + dev;
            else if (a.equals(BluetoothAudioProfiles.HEADSET_ACTIVE_DEVICE_CHANGED)) e = "headset-active " + dev;
            else e = a;
            b.append(b.length() == 0 ? "" : "; ").append(e);
        }
        return b.toString();
    }

    static Object invoke0(Object proxy, String name) {
        try {
            return proxy.getClass().getMethod(name).invoke(proxy);
        } catch (ReflectiveOperationException e) {
            return e.getClass().getSimpleName();
        }
    }

    static Object invoke(Object proxy, String name) {
        try {
            return proxy.getClass().getMethod(name, BluetoothDevice.class)
                    .invoke(proxy, new BluetoothAdapter().getRemoteDevice(EARBUDS));
        } catch (ReflectiveOperationException e) {
            return e.getClass().getSimpleName();
        }
    }
}

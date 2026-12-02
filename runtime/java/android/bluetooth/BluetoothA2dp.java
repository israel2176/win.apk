// android.bluetooth.BluetoothA2dp -- the A2DP (audio sink) profile proxy.
//
// BluetoothAdapter.getProfileProxy delivers one to the app's listener. Its
// queries report what Windows has connected (BluetoothAudioProfiles): a
// paired device Windows has a link to and installed this profile's service
// for. Windows connects and plays; the proxy only reports. The constructor is
// package-private, as on AOSP, so an app cannot fabricate one.
//
// Mirrors packages/modules/Bluetooth
// framework/java/android/bluetooth/BluetoothA2dp.java.
package android.bluetooth;

import java.util.List;

public final class BluetoothA2dp implements BluetoothProfile {

    public static final String ACTION_CONNECTION_STATE_CHANGED =
            "android.bluetooth.a2dp.profile.action.CONNECTION_STATE_CHANGED";
    public static final String ACTION_PLAYING_STATE_CHANGED =
            "android.bluetooth.a2dp.profile.action.PLAYING_STATE_CHANGED";

    public static final int STATE_PLAYING = 10;
    public static final int STATE_NOT_PLAYING = 11;

    BluetoothA2dp() {}

    /** AOSP connect(BluetoothDevice), a system API apps reach by reflection:
     *  false, Windows connects the profile itself. */
    public boolean connect(BluetoothDevice device) { return false; }

    /** AOSP disconnect(BluetoothDevice), a system API: false, Windows' audio
     *  connection is the user's. */
    public boolean disconnect(BluetoothDevice device) { return false; }

    /** False: Windows does not say whether it is streaming to the device. */
    public boolean isA2dpPlaying(BluetoothDevice device) { return false; }

    /** AOSP getActiveDevice(), hidden; apps call it by reflection: the
     *  device audio goes to, here the first one Windows has connected. */
    public BluetoothDevice getActiveDevice() {
        return BluetoothAudioProfiles.activeDevice(A2DP, "getActiveDevice");
    }

    @Override public int getConnectionState(BluetoothDevice device) {
        return BluetoothAudioProfiles.state(A2DP, device, "getConnectionState");
    }

    @Override public List<BluetoothDevice> getConnectedDevices() {
        return BluetoothAudioProfiles.connectedDevices(A2DP, "getConnectedDevices");
    }

    @Override public List<BluetoothDevice> getDevicesMatchingConnectionStates(int[] states) {
        return BluetoothAudioProfiles.matching(A2DP, states, "getDevicesMatchingConnectionStates");
    }
}

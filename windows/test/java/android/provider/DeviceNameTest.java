package android.provider;

/**
 * Settings.Global.DEVICE_NAME is never null on a device: AOSP's SettingsProvider writes Build.MODEL
 * there on first boot. Provision Home 1.3.7 (#410) passes it to a Kotlin non-null parameter in
 * Application.onCreate and died with "Parameter specified as non-null is null ... deviceName".
 *
 *   java -cp <framework jars>;<this> android.provider.DeviceNameTest <empty dir>
 */
public class DeviceNameTest {
    static int failures;

    static void check(String what, boolean ok) {
        System.out.println((ok ? "PASS " : "FAIL ") + what);
        if (!ok) failures++;
    }

    public static void main(String[] a) {
        System.setProperty("macapk.android.root", a[0]);  // a settings store of its own
        String model = android.os.Build.MODEL;
        String name = SettingsStore.getString(SettingsStore.NS_GLOBAL, "device_name");
        check("device_name unset answers Build.MODEL (" + name + ")", name != null && name.equals(model));
        check("other unset global keys stay null",
                SettingsStore.getString(SettingsStore.NS_GLOBAL, "winapk_no_such_key") == null);
        SettingsStore.putString(SettingsStore.NS_GLOBAL, "device_name", "My PC");
        check("a written device_name comes back",
                "My PC".equals(SettingsStore.getString(SettingsStore.NS_GLOBAL, "device_name")));
        System.out.println(failures == 0 ? "ALL PASSED" : failures + " FAILED");
        System.exit(failures == 0 ? 0 : 1);
    }
}

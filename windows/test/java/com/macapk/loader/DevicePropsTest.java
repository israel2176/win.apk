// DevicePropsTest -- the device's system properties are one list: what android.os.SystemProperties answers
// is windows/include/winapk/device_props.inc, which the Bionic shim's property store is compiled from
// (com.macapk.loader.DeviceProps is generated from it, windows/tools/gen_device_props.py), and what
// android.os.Build says is what the properties say, as on a device, where Build reads each field from
// its property. Issues #85, #432 and #496 were two of these tables telling an app two devices.
//
//   java -cp <android-framework.jar>;<macapk-loader.jar>;<this> com.macapk.loader.DevicePropsTest
//
// A plain JVM, with no app (no MACAPK_APK_PATH) and no window: the list's values are that process's. Three
// things differ in an app's process, and are checked as such: the level of an app whose minSdkVersion is
// above the platform's, the window's density, and the ABI lists of an app whose primary ABI is arm64-v8a
// (WINAPK_ARM64_DEVICE; run with it set to check that side).
//
// Prints PASS/FAIL per check and "ALL PASSED" at the end; exits 1 on a failure.
package com.macapk.loader;

import android.os.Build;
import android.os.SystemProperties;
import java.util.Map;
import java.util.TreeMap;
import java.util.TreeSet;

public final class DevicePropsTest {
    private static int failures;

    private static void check(String what, boolean ok) {
        System.out.println("  [" + (ok ? "PASS" : "FAIL") + "] " + what);
        if (!ok) failures++;
    }

    private static void same(String what, String want, String got) {
        boolean ok = want != null && want.equals(got);
        check(ok ? what : what + ": \"" + got + "\", not \"" + want + "\"", ok);
    }

    public static void main(String[] args) {
        boolean arm64App = System.getenv("WINAPK_ARM64_DEVICE") != null;
        Map<String, String> list = new TreeMap<String, String>(DeviceProps.DEFAULTS);
        if (arm64App) {
            // What the shim's store does to the list for such an app (windows/src/bionic/misc.cpp, props()).
            list.put("ro.product.cpu.abilist", "arm64-v8a");
            list.put("ro.product.cpu.abilist64", "arm64-v8a");
        }
        Map<String, String> java = SystemProperties.macapkSnapshot();

        // The same properties: one the list lacks would be unset for native code with no framework, one
        // Java lacks is a second table in the shim again.
        TreeSet<String> onlyJava = new TreeSet<String>(java.keySet());
        onlyJava.removeAll(list.keySet());
        check("SystemProperties answers no property the list lacks" + (onlyJava.isEmpty() ? "" : ": " + onlyJava),
              onlyJava.isEmpty());
        TreeSet<String> onlyList = new TreeSet<String>(list.keySet());
        onlyList.removeAll(java.keySet());
        check("SystemProperties answers every property of the list" + (onlyList.isEmpty() ? "" : ": " + onlyList),
              onlyList.isEmpty());

        // The same values, through the getter an app's code calls.
        check("this process has no app and no window: the list's values are its own",
              PresentedSdk.get() == PresentedSdk.PLATFORM_SDK && System.getProperty("macapk.display.density") == null);
        for (Map.Entry<String, String> e : list.entrySet()) {
            same(e.getKey(), e.getValue(), SystemProperties.get(e.getKey()));
        }
        same("an unset property", "", SystemProperties.get("ro.kernel.qemu"));

        // Build's fields are the properties, each as AOSP's Build reads it.
        same("Build.ID", SystemProperties.get("ro.build.id"), Build.ID);
        same("Build.DISPLAY", SystemProperties.get("ro.build.display.id"), Build.DISPLAY);
        same("Build.PRODUCT", SystemProperties.get("ro.product.name"), Build.PRODUCT);
        same("Build.DEVICE", SystemProperties.get("ro.product.device"), Build.DEVICE);
        same("Build.BOARD", SystemProperties.get("ro.product.board"), Build.BOARD);
        same("Build.MANUFACTURER", SystemProperties.get("ro.product.manufacturer"), Build.MANUFACTURER);
        same("Build.BRAND", SystemProperties.get("ro.product.brand"), Build.BRAND);
        same("Build.MODEL", SystemProperties.get("ro.product.model"), Build.MODEL);
        same("Build.BOOTLOADER", SystemProperties.get("ro.bootloader"), Build.BOOTLOADER);
        same("Build.HARDWARE", SystemProperties.get("ro.hardware"), Build.HARDWARE);
        same("Build.RADIO", SystemProperties.get("gsm.version.baseband"), Build.RADIO);
        same("Build.getRadioVersion()", SystemProperties.get("gsm.version.baseband"), Build.getRadioVersion());
        same("Build.TYPE", SystemProperties.get("ro.build.type"), Build.TYPE);
        same("Build.TAGS", SystemProperties.get("ro.build.tags"), Build.TAGS);
        same("Build.USER", SystemProperties.get("ro.build.user"), Build.USER);
        same("Build.HOST", SystemProperties.get("ro.build.host"), Build.HOST);
        same("Build.FINGERPRINT", SystemProperties.get("ro.build.fingerprint"), Build.FINGERPRINT);
        check("Build.TIME is ro.build.date.utc in milliseconds",
              Build.TIME == SystemProperties.getLong("ro.build.date.utc", -1) * 1000);
        check("Build.IS_DEBUGGABLE is ro.debuggable",
              Build.IS_DEBUGGABLE == (SystemProperties.getInt("ro.debuggable", 0) == 1));
        same("Build.SUPPORTED_ABIS", SystemProperties.get("ro.product.cpu.abilist"),
             String.join(",", Build.SUPPORTED_ABIS));
        same("Build.SUPPORTED_64_BIT_ABIS", SystemProperties.get("ro.product.cpu.abilist64"),
             String.join(",", Build.SUPPORTED_64_BIT_ABIS));
        same("Build.SUPPORTED_32_BIT_ABIS", SystemProperties.get("ro.product.cpu.abilist32"),
             String.join(",", Build.SUPPORTED_32_BIT_ABIS));
        same("Build.CPU_ABI", SystemProperties.get("ro.product.cpu.abi"), Build.CPU_ABI);
        check("Build.VERSION.SDK_INT is ro.build.version.sdk",
              Build.VERSION.SDK_INT == SystemProperties.getInt("ro.build.version.sdk", 0));
        same("Build.VERSION.RELEASE", SystemProperties.get("ro.build.version.release"), Build.VERSION.RELEASE);
        same("Build.VERSION.INCREMENTAL", SystemProperties.get("ro.build.version.incremental"),
             Build.VERSION.INCREMENTAL);
        same("Build.VERSION.CODENAME", SystemProperties.get("ro.build.version.codename"), Build.VERSION.CODENAME);
        same("Build.VERSION.SECURITY_PATCH", SystemProperties.get("ro.build.version.security_patch"),
             Build.VERSION.SECURITY_PATCH);
        same("Build.VERSION.BASE_OS", SystemProperties.get("ro.build.version.base_os"), Build.VERSION.BASE_OS);

        if (failures != 0) {
            System.out.println(failures + " FAILED");
            System.exit(1);
        }
        System.out.println("ALL PASSED");
    }
}

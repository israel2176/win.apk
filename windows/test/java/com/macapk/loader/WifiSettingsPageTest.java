package com.macapk.loader;

import android.content.Intent;

/**
 * Settings' Wi-Fi screen opens Windows' Wi-Fi page. On a phone ACTION_WIFI_SETTINGS always has an
 * activity; with none, startActivity threw ActivityNotFoundException and Dreamehome's router-password
 * screen (RouterConnectPasswordActivity) died on the click (#409).
 *
 *   java -cp <framework jars>;<this> com.macapk.loader.WifiSettingsPageTest
 */
public class WifiSettingsPageTest {
    static int failures;

    static void check(String what, boolean ok) {
        System.out.println((ok ? "PASS " : "FAIL ") + what);
        if (!ok) failures++;
    }

    public static void main(String[] a) {
        ActivityHost.HostAction wifi =
                ActivityHost.hostActionFor(new Intent(android.provider.Settings.ACTION_WIFI_SETTINGS));
        check("WIFI_SETTINGS has a host action", wifi != null);
        check("it opens ms-settings:network-wifi",
                wifi != null && wifi.kind == ActivityHost.HostAction.Kind.OPEN_URL
                        && "ms-settings:network-wifi".equals(wifi.url));
        check("an unrelated settings action is still unanswered",
                ActivityHost.hostActionFor(new Intent("android.settings.WINAPK_NO_SUCH_SETTINGS")) == null);
        System.out.println(failures == 0 ? "ALL PASSED" : failures + " FAILED");
        System.exit(failures == 0 ? 0 : 1);
    }
}

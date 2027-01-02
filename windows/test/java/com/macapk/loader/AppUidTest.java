// AppUidTest -- every way of asking a package's uid answers from one table (com.macapk.loader.AppUids).
//
// On a device PackageManagerService keeps one uid per installed package: getPackageUid,
// getApplicationInfo(pkg).uid, the entry of getInstalledApplications and of getInstalledPackages,
// and the calling uid Binder reports for the package's process are the same number. With the system
// broker on (MACAPK_BROKER=1) each package has its own uid from app_uids.properties; the lists of
// installed apps answered 10000, the broker-off uid, for every other package.
//
//   MACAPK_LOG_LEVEL=7 MACAPK_BROKER=1 MACAPK_PM_REGISTRY_FILE=<scratch dir>/installed_apps.json \
//     java -Duser.home=<scratch dir> -Dmacapk.android.root=<scratch dir>/android \
//     -cp android-framework.jar;aosp-graphics.jar;macapk-loader.jar;aosp-app.jar;<classes> \
//     com.macapk.loader.AppUidTest <scratch dir>
//
// The test writes the registry file (two other installed packages, neither with an APK to read: the
// thin row) before anything reads it. Run with MACAPK_BROKER=0 it checks the broker-off answer
// instead: every package at 10000.
// Prints PASS/FAIL per check and "ALL PASSED" at the end; exits 1 on a failure.
package com.macapk.loader;

import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.List;
import java.util.Objects;

public class AppUidTest {
    static int failures;

    static void check(String name, boolean ok) {
        System.out.println((ok ? "PASS " : "FAIL ") + name);
        if (!ok) failures++;
    }

    static void eq(String name, Object want, Object got) {
        check(name + " (want " + want + ", got " + got + ")", Objects.equals(want, got));
    }

    static final String SELF = "com.example.self";
    static final String B = "com.example.b";
    static final String C = "com.example.c";

    static int listed(List<ApplicationInfo> apps, String pkg) {
        for (ApplicationInfo ai : apps) if (pkg.equals(ai.packageName)) return ai.uid;
        return -1;
    }

    static int listedPackage(List<PackageInfo> pkgs, String pkg) {
        for (PackageInfo pi : pkgs) {
            if (pkg.equals(pi.packageName)) return pi.applicationInfo != null ? pi.applicationInfo.uid : -1;
        }
        return -1;
    }

    public static void main(String[] args) throws Exception {
        File dir = new File(args.length > 0 ? args[0] : "app-uid-test");
        dir.mkdirs();
        String registry = System.getenv("MACAPK_PM_REGISTRY_FILE");
        if (registry == null || registry.isEmpty()) {
            System.out.println("FAIL MACAPK_PM_REGISTRY_FILE is not set");
            System.exit(1);
        }
        Files.write(new File(registry).toPath(), ("{\"apps\":["
                + "{\"package\":\"" + B + "\",\"label\":\"B\",\"versionName\":\"1\",\"versionCode\":1},"
                + "{\"package\":\"" + C + "\",\"label\":\"C\",\"versionName\":\"1\",\"versionCode\":1}]}")
                .getBytes(StandardCharsets.UTF_8));

        boolean broker = AppUids.enabled();
        System.out.println("broker " + (broker ? "on" : "off"));
        AppUids.setSelf(SELF, null);
        // targetSdk below 30: the app sees every installed package, as before Android 11.
        MacApkPackageManager pm = new MacApkPackageManager(SELF);
        pm.macapkSetVersionInfo(21, 29, "1", 1);

        // The broker's side: what Binder.getCallingUid() is for the package's process
        // (SystemServer.uidOfPid -> AppUids.uidFor).
        int self = broker ? AppUids.uidFor(SELF, null) : AppUids.SINGLE;
        int b = broker ? AppUids.uidFor(B, null) : AppUids.SINGLE;
        int c = broker ? AppUids.uidFor(C, null) : AppUids.SINGLE;
        if (broker) {
            check("broker on: each package has its own uid, from 10001",
                    self >= AppUids.FIRST && b >= AppUids.FIRST && c >= AppUids.FIRST
                    && self != b && b != c && self != c);
            eq("Process.myUid is the package's", self, android.os.Process.myUid());
        }
        eq("installedUid(self)", self, AppUids.installedUid(SELF, null));
        eq("installedUid(B)", b, AppUids.installedUid(B, null));

        // The package itself.
        eq("getApplicationInfo(self).uid", self, pm.getApplicationInfo(SELF, 0).uid);
        eq("getPackageUid(self)", self, pm.getPackageUid(SELF, 0));
        eq("getPackageInfo(self).applicationInfo.uid", self, pm.getPackageInfo(SELF, 0).applicationInfo.uid);

        // Another installed package, by every door.
        for (String pkg : new String[] { B, C }) {
            int want = pkg.equals(B) ? b : c;
            eq("getApplicationInfo(" + pkg + ").uid", want, pm.getApplicationInfo(pkg, 0).uid);
            eq("getPackageUid(" + pkg + ")", want, pm.getPackageUid(pkg, 0));
            eq("getPackageInfo(" + pkg + ").applicationInfo.uid", want,
                    pm.getPackageInfo(pkg, 0).applicationInfo.uid);
            eq("getInstalledApplications: " + pkg, want, listed(pm.getInstalledApplications(0), pkg));
            eq("getInstalledPackages: " + pkg, want, listedPackage(pm.getInstalledPackages(0), pkg));
        }

        // And back: the uid names the package.
        if (broker) {
            String[] owners = pm.getPackagesForUid(b);
            check("getPackagesForUid(B's uid) is B", owners != null && owners.length == 1 && B.equals(owners[0]));
            eq("getNameForUid(B's uid)", B, pm.getNameForUid(b));
        }

        System.out.println(failures == 0 ? "ALL PASSED" : failures + " FAILED");
        System.exit(failures == 0 ? 0 : 1);
    }
}

// InstalledPathsTest -- the names an installed package's files have for an app and on the host
// (InstalledSplits.androidPath and hostPath): ApplicationInfo.nativeLibraryDir and sourceDir are
// /data/app/... names, as on a device, with no drive colon in them, and System.load of one finds the
// host file again.
//
//   javac -cp "<framework>;<runtime>/lib/macapk-loader.jar" -d out \
//         windows/test/java/com/macapk/loader/InstalledPathsTest.java
//   java  -cp "<framework>;<runtime>/lib/macapk-loader.jar;out" \
//         com.macapk.loader.InstalledPathsTest
//
// <framework> is the whole framework: <build>/java/android-framework.jar, and the runtime's
// aosp-graphics.jar and aosp-app.jar. Run with MACAPK_LOG_LEVEL=7 (no log natives on a plain JVM).
// Prints ALL PASSED and exits 0 when every check passes.

package com.macapk.loader;

import java.io.File;
import java.nio.file.Files;
import java.nio.file.Path;

public final class InstalledPathsTest {
    static int failures = 0;

    static void check(String what, Object got, Object want) {
        boolean ok = String.valueOf(want).equals(String.valueOf(got));
        System.out.println((ok ? "ok   " : "FAIL ") + what + ": " + got + (ok ? "" : ", expected " + want));
        if (!ok) failures++;
    }

    public static void main(String[] args) throws Exception {
        Path root = Files.createTempDirectory("installed-paths");
        System.setProperty("winapk.android.root", root.toString());
        Path pkg = root.resolve("data/app/~~n1==/com.example-n2==");
        Path lib = Files.createDirectories(pkg.resolve("lib/x86_64"));
        Files.write(pkg.resolve("base.apk"), new byte[] {1});
        Path so = Files.write(lib.resolve("libfoo.so"), new byte[] {1});

        String android = "/data/app/~~n1==/com.example-n2==/lib/x86_64";
        File dir = InstalledSplits.nativeLibDir(pkg.resolve("base.apk").toString());
        String reported = InstalledSplits.androidPath(dir.getPath());
        check("the library directory's name", reported, android);
        check("no drive colon to split a path list at", reported.indexOf(':'), -1);
        check("the package manager reports it",
              new MacApkPackageManager("com.example", pkg.resolve("base.apk").toString(), root.toString(), dir.getPath())
                  .getApplicationInfo("com.example", 0).nativeLibraryDir, android);
        File host = new File(InstalledSplits.hostPath(android + "/libfoo.so"));
        check("and back to the host's file", host.getCanonicalPath(), so.toFile().getCanonicalPath());
        check("an Android name is left as it is", InstalledSplits.androidPath(android), android);
        check("a path outside the install tree is left as it is",
              InstalledSplits.hostPath("/data/user/0/com.example/files/libfoo.so"),
              "/data/user/0/com.example/files/libfoo.so");
        check("a host path is left as it is", InstalledSplits.hostPath(so.toString()), so.toString());
        check("null", InstalledSplits.hostPath(null), null);

        System.out.println(failures == 0 ? "ALL PASSED" : failures + " FAILED");
        System.exit(failures == 0 ? 0 : 1);
    }
}

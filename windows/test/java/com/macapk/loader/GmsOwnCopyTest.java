// GmsOwnCopyTest -- which GooglePlayServicesUtilLight an app gets: its own copy of
// play-services-basement whenever it bundles one, whatever R8 made of its members' names,
// Win.apk's class only when it has none. On a phone the platform has no such class (issue
// #384). And what that copy asks PackageManager before it says SUCCESS: the store and Play services
// installed, enabled and signed by Google's certificate. A plain JVM with a JDK (the app's classes are
// compiled here):
//
//   javac -cp "<android-framework.jar>;<macapk-loader.jar>" -d out windows/test/java/com/macapk/loader/GmsOwnCopyTest.java
//   java -cp "<android-framework.jar>;<macapk-loader.jar>;out" com.macapk.loader.GmsOwnCopyTest
//
// Prints ALL PASSED and exits 0 when every check passes.
package com.macapk.loader;

import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import javax.tools.JavaCompiler;
import javax.tools.ToolProvider;

public final class GmsOwnCopyTest {

    static final String NAME = "com.google.android.gms.common.GooglePlayServicesUtilLight";
    static int failed = 0;

    static void eq(String what, Object got, Object want) {
        if (got == null ? want == null : got.equals(want)) return;
        failed++;
        System.err.println("FAIL " + what + ": got <" + got + "> want <" + want + ">");
    }

    /** An app's classes: its copy of the class and a caller in the app's own package. */
    static Path app(Path tmp, String name, String copyBody, String probeBody) throws Exception {
        Path src = Files.createDirectories(tmp.resolve(name + "-src"));
        Path out = Files.createDirectories(tmp.resolve(name));
        Path o = src.resolve("GooglePlayServicesUtilLight.java");
        Files.writeString(o, "package com.google.android.gms.common;\n"
                + "public class GooglePlayServicesUtilLight {\n" + copyBody + "\n}\n", StandardCharsets.UTF_8);
        Path p = src.resolve("Probe.java");
        Files.writeString(p, "package com.example.app;\n"
                + "import com.google.android.gms.common.GooglePlayServicesUtilLight;\n"
                + "public class Probe {\n" + probeBody + "\n}\n", StandardCharsets.UTF_8);
        JavaCompiler javac = ToolProvider.getSystemJavaCompiler();
        if (javac == null) throw new IllegalStateException("no compiler: run this test on a JDK");
        int rc = javac.run(null, null, null, "-nowarn", "-cp", System.getProperty("java.class.path"),
                "-d", out.toString(), o.toString(), p.toString());
        if (rc != 0) throw new IllegalStateException("javac failed for " + name);
        return out;
    }

    /** Which loader defined the class for this app, and what Probe.value() answered. */
    static String[] run(Path classes, Path tmp) throws Exception {
        ClassLoader platform = GmsOwnCopyTest.class.getClassLoader();
        Path appDir = Files.createDirectories(tmp.resolve("data-" + classes.getFileName()));
        try (AppClassLoader app = new AppClassLoader(new URL[] {classes.toUri().toURL()}, platform,
                null, appDir.toFile(), null, null)) {
            ClassLoader l = app.loadClass(NAME).getClassLoader();
            String who = l == app ? "app" : l == platform ? "platform" : String.valueOf(l);
            String value;
            try {
                value = String.valueOf(app.loadClass("com.example.app.Probe").getMethod("value").invoke(null));
            } catch (java.lang.reflect.InvocationTargetException e) {
                value = e.getCause().getClass().getSimpleName();
            }
            return new String[] {who, value};
        }
    }

    /** What an app's own copy asks PackageManager before it answers SUCCESS (basement's
     *  GooglePlayServicesUtilLight.isGooglePlayServicesAvailable and GoogleSignatureVerifier): the store and
     *  Play services both installed and enabled, each signed, by the same certificate, Google's, and Play
     *  services no older than the copy (12451000, the version code this test's copies carry). Anything else is
     *  SERVICE_MISSING, SERVICE_INVALID or SERVICE_VERSION_UPDATE_REQUIRED, which Firebase takes for no Play
     *  services at all. */
    @SuppressWarnings("deprecation")
    static void packageManagerAnswers() throws Exception {
        android.content.pm.PackageManager pm = new MacApkPackageManager("com.example.app");
        android.content.pm.PackageInfo store =
                pm.getPackageInfo("com.android.vending", android.content.pm.PackageManager.GET_SIGNATURES);
        android.content.pm.PackageInfo gms =
                pm.getPackageInfo("com.google.android.gms", android.content.pm.PackageManager.GET_SIGNATURES);
        eq("the store: one signature", store.signatures == null ? -1 : store.signatures.length, 1);
        eq("Play services: one signature", gms.signatures == null ? -1 : gms.signatures.length, 1);
        if (failed > 0) return;
        eq("the store's and Play services' signatures are equal", store.signatures[0], gms.signatures[0]);
        eq("Play services' signature is Google's", gms.signatures[0],
                com.macapk.gms.GoogleGmsCertificate.signature());
        eq("the store is enabled", store.applicationInfo != null && store.applicationInfo.enabled, true);
        eq("Play services are enabled", gms.applicationInfo != null && gms.applicationInfo.enabled, true);
        eq("Play services are no older than a bundled basement", gms.versionCode >= 12451000, true);
        eq("getApplicationInfo finds Play services enabled",
                pm.getApplicationInfo("com.google.android.gms", 0).enabled, true);
    }

    public static void main(String[] args) throws Exception {
        Path tmp = Files.createTempDirectory("gms-own-copy-test");

        // basement as published: the names Win.apk's class has too.
        Path plain = app(tmp, "plain",
                "public static final int GOOGLE_PLAY_SERVICES_VERSION_CODE = Integer.parseInt(\"12451000\");\n"
                + "public static int isGooglePlayServicesAvailable(android.content.Context c, int v) { return 9; }",
                "public static int value() {"
                + " return GooglePlayServicesUtilLight.isGooglePlayServicesAvailable(null, 0); }");
        String[] r = run(plain, tmp);
        eq("published basement: the class's loader", r[0], "app");
        eq("published basement: the answer is the app's own", r[1], "9");

        // R8 renamed the members (Baseus): a read of the renamed version code field.
        Path renamed = app(tmp, "renamed",
                "public static final int a = Integer.parseInt(\"12451000\");\n"
                + "public static int h(android.content.Context c, int v) { return 9; }",
                "public static int value() { return GooglePlayServicesUtilLight.a; }");
        r = run(renamed, tmp);
        eq("renamed basement: the class's loader", r[0], "app");
        eq("renamed basement: the renamed field links", r[1], "12451000");

        // An app that names the class and bundles none.
        Path none = app(tmp, "none",
                "public static int isGooglePlayServicesAvailable(android.content.Context c, int v) { return 9; }",
                "public static int value() {"
                + " return GooglePlayServicesUtilLight.isGooglePlayServicesAvailable(null, 0); }");
        Files.delete(none.resolve(NAME.replace('.', '/') + ".class"));
        r = run(none, tmp);
        eq("no basement: the class's loader", r[0], "platform");
        eq("no basement: available", r[1], "0");

        packageManagerAnswers();

        if (failed > 0) {
            System.err.println(failed + " check(s) failed");
            System.exit(1);
        }
        System.out.println("GmsOwnCopyTest: ALL PASSED");
    }
}

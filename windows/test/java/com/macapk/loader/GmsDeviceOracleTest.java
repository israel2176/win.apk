// GmsDeviceOracleTest -- which GooglePlayServicesUtilLight an app gets
// (AppClassLoader.oracleAnswersAppCopy): Win.apk's device oracle when the app's
// own copy declares nothing ours lacks (its private members aside), the app's own
// copy when R8 renamed the class's members. Baseus 2.8.6.1 died at start with
// NoSuchFieldError "GooglePlayServicesUtilLight does not have member field 'int a'":
// its GoogleApiAvailabilityLight read the renamed GOOGLE_PLAY_SERVICES_VERSION_CODE
// from ours. A plain JVM with a JDK (the app's classes are compiled here):
//
//   javac -cp "<android-framework.jar>;<macapk-loader.jar>" -d out windows/test/java/com/macapk/loader/GmsDeviceOracleTest.java
//   java -cp "<android-framework.jar>;<macapk-loader.jar>;out" com.macapk.loader.GmsDeviceOracleTest
//
// Prints ALL PASSED and exits 0 when every check passes.
package com.macapk.loader;

import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import javax.tools.JavaCompiler;
import javax.tools.ToolProvider;

public final class GmsDeviceOracleTest {

    static final String ORACLE = "com.google.android.gms.common.GooglePlayServicesUtilLight";
    static int failed = 0;

    static void eq(String what, Object got, Object want) {
        if (got == null ? want == null : got.equals(want)) return;
        failed++;
        System.err.println("FAIL " + what + ": got <" + got + "> want <" + want + ">");
    }

    /** An app's classes: its copy of the oracle and a caller in the app's own package. */
    static Path app(Path tmp, String name, String oracleBody, String probeBody) throws Exception {
        Path src = Files.createDirectories(tmp.resolve(name + "-src"));
        Path out = Files.createDirectories(tmp.resolve(name));
        Path o = src.resolve("GooglePlayServicesUtilLight.java");
        Files.writeString(o, "package com.google.android.gms.common;\n"
                + "public class GooglePlayServicesUtilLight {\n" + oracleBody + "\n}\n", StandardCharsets.UTF_8);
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

    /** Which loader defined the oracle for this app, and what Probe.value() answered. */
    static String[] run(Path classes, Path tmp) throws Exception {
        ClassLoader platform = GmsDeviceOracleTest.class.getClassLoader();
        Path appDir = Files.createDirectories(tmp.resolve("data-" + classes.getFileName()));
        try (AppClassLoader app = new AppClassLoader(new URL[] {classes.toUri().toURL()}, platform,
                null, appDir.toFile(), null, null)) {
            ClassLoader l = app.loadClass(ORACLE).getClassLoader();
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

    public static void main(String[] args) throws Exception {
        Path tmp = Files.createTempDirectory("gms-device-oracle-test");

        // basement as published: names ours has (and a private helper ours has not).
        Path plain = app(tmp, "plain",
                "public static final int GOOGLE_PLAY_SERVICES_VERSION_CODE = Integer.parseInt(\"12451000\");\n"
                + "public static boolean zza;\n"
                + "public static int isGooglePlayServicesAvailable(android.content.Context c, int v) { return 9; }\n"
                + "private static int zzc(int v) { return v; }",
                "public static int value() { return GooglePlayServicesUtilLight.isGooglePlayServicesAvailable(null, 0)"
                + " == 9 ? -1 : 0; }");
        String[] r = run(plain, tmp);
        eq("published basement: the oracle's loader", r[0], "platform");
        eq("published basement: the answer is ours, not the app's 9", r[1], "0");

        // R8 renamed the members (Baseus): a read of the renamed version code field.
        Path renamed = app(tmp, "renamed",
                "public static final int a = Integer.parseInt(\"12451000\");\n"
                + "public static final java.util.concurrent.atomic.AtomicBoolean b ="
                + " new java.util.concurrent.atomic.AtomicBoolean();\n"
                + "public static int h(android.content.Context c, int v) { return 9; }",
                "public static int value() { return GooglePlayServicesUtilLight.a; }");
        r = run(renamed, tmp);
        eq("renamed basement: the oracle's loader", r[0], "app");
        eq("renamed basement: the renamed field links", r[1], "12451000");

        // One member ours lacks is enough: a static where ours has none of that name.
        Path oneMore = app(tmp, "one-more",
                "public static boolean zza;\n"
                + "public static java.util.concurrent.atomic.AtomicBoolean a ="
                + " new java.util.concurrent.atomic.AtomicBoolean();",
                "public static boolean value() { return GooglePlayServicesUtilLight.a.get(); }");
        r = run(oneMore, tmp);
        eq("partly renamed basement: the oracle's loader", r[0], "app");
        eq("partly renamed basement: the field links", r[1], "false");

        // declaredMembers itself, on ours: statics marked, <clinit> left out.
        try (java.io.InputStream in = GmsDeviceOracleTest.class.getClassLoader()
                .getResourceAsStream(ORACLE.replace('.', '/') + ".class")) {
            java.util.Set<String> ours = AppClassLoader.declaredMembers(in.readAllBytes(), false);
            eq("ours: the version code field", ours.contains("static GOOGLE_PLAY_SERVICES_VERSION_CODE:I"), true);
            eq("ours: isGooglePlayServicesAvailable(Context,int)",
                    ours.contains("static isGooglePlayServicesAvailable:(Landroid/content/Context;I)I"), true);
            eq("ours: the constructor", ours.contains("<init>:()V"), true);
            eq("ours: no <clinit>", ours.stream().anyMatch(m -> m.contains("<clinit>")), false);
        }

        if (failed > 0) {
            System.err.println(failed + " check(s) failed");
            System.exit(1);
        }
        System.out.println("GmsDeviceOracleTest: ALL PASSED");
    }
}

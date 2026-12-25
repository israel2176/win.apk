// com.macapk.loader.PresentedSdk -- the ONE process-wide answer to "what
// Android version is this device?". Build.VERSION.SDK_INT/RELEASE,
// SystemProperties ro.build.version.*, the resources' -v<N> qualifiers and
// the shim's android_get_device_api_level all derive from it.
//
// ONE LEVEL, THE PLATFORM'S (Win.apk, issue #496). The classes an app runs on
// are AOSP 14's (android.app, views, resources, graphics, the manifest
// parser), so the device is Android 14, API 34, for every app, as SDK_INT is
// a constant of a device. What differs per app is behaviour, by its
// targetSdkVersion.
//
// Upstream presented each app its own level (its targetSdk within 29..36).
// Measured before leaving that: the 92-app sweep gave the same result for
// every app at 34, with the same exceptions and no missing native
// (docs/research/core-compat.md, section 6).
//
// THE ONE EXCEPTION: an app whose minSdkVersion is above 34 is presented that.
// Android 14 would not install it; Win.apk runs it, and it would refuse to
// start on a level below its own minimum.
//
// WHY THE APK'S PATH IN THE ENVIRONMENT AND NOT A Boot-time SETTER:
// Build.VERSION.SDK_INT must be a static final int, so its value is fixed at
// Build.VERSION's class-init, and any framework class's <clinit> may touch it
// before Boot reaches its manifest parse. MACAPK_APK_PATH is there from the
// process's birth (runtime_main.cpp exports it).
package com.macapk.loader;

public final class PresentedSdk {
    private PresentedSdk() {}

    /** The level of the AOSP classes, framework-res and graphics apps run on. */
    static final int PLATFORM_SDK = 34;

    /** The newest API level this build can NAME a release string for.
     *  MUST equal the highest `case` in releaseString(int). */
    static final int MAX_KNOWN_SDK = 37;

    private static final int PRESENTED = level();

    private static int level() {
        int min = 0;
        try {
            min = readSdks()[1];
        } catch (Throwable t) {
            // the platform's own
        }
        int sdk = presentedFor(min);
        logi("presenting API " + sdk + " (Android " + releaseString(sdk) + ")"
            + (sdk != PLATFORM_SDK ? ", the app's minSdkVersion" : ""));
        return sdk;
    }

    /** The API level this process presents everywhere. Process-constant. */
    public static int get() { return PRESENTED; }

    /** Build.VERSION.RELEASE for the presented level. Every consumer that
     *  derives a version STRING (fingerprint included) must use this so the
     *  numbers can never disagree. */
    public static String releaseString() { return releaseString(PRESENTED); }

    /** Package-visible so the offline 1..37 gate driver can exercise every row
     *  without constructing a process per level. */
    static String releaseString(int level) {
        switch (level) {
            case 1:  return "1.0";
            case 2:  return "1.1";
            case 3:  return "1.5";
            case 4:  return "1.6";
            case 5:  return "2.0";
            case 6:  return "2.0.1";
            case 7:  return "2.1";
            case 8:  return "2.2";
            case 9:  return "2.3";
            case 10: return "2.3.3";
            case 11: return "3.0";
            case 12: return "3.1";
            case 13: return "3.2";
            case 14: return "4.0";
            // CONFLICT, surfaced rather than resolved silently: the
            // android14-release mirror renders this javadoc line as
            // "Android 4.03" and android11-release as "Android 4.0.3".
            // 4.03 is not a string any device ever reported, so the older
            // rendering wins.
            case 15: return "4.0.3";
            case 16: return "4.1";
            case 17: return "4.2";
            case 18: return "4.3";
            case 19: return "4.4";
            case 20: return "4.4W";
            case 21: return "5.0";
            case 22: return "5.1";
            case 23: return "6.0";
            case 24: return "7.0";
            case 25: return "7.1";
            case 26: return "8.0.0";
            case 27: return "8.1.0";
            case 28: return "9";
            case 29: return "10";
            case 30: return "11";
            case 31: return "12";
            case 32: return "12";   // S_V2 (12L) still reports RELEASE "12"
            case 33: return "13";
            case 34: return "14";
            case 35: return "15";
            case 36: return "16";
            // Sourced from Google's OWN aapt2 output, not from a guess: the
            // Aurora Store APK's binary manifest carries
            // platformBuildVersionCode="37" platformBuildVersionName="17"
            // and android:compileSdkVersionCodename="17".
            case 37: return "17";
            default:
                // NEVER return the level as a string, which is what this used
                // to do for everything outside 21..36. Build.FINGERPRINT
                // concatenates RELEASE, and crash reporters, analytics SDKs and
                // WebView UA strings PARSE it -- a bare "8" is not a
                // wrong-but-harmless value, it is one that parses as a
                // NONEXISTENT Android. Fall back to the newest level we can
                // actually name, and say so loudly.
                logw("no release string for API " + level
                     + "; reporting Android " + releaseString(MAX_KNOWN_SDK)
                     + " (the newest level this build can name)");
                return releaseString(MAX_KNOWN_SDK);
        }
    }

    /** Log via the runtime sink; fall back to stderr when the native lib
     *  is absent (offline drivers). A log failure must never disturb the
     *  computed presentation, so callers treat these as infallible. */
    private static void logw(String msg) {
        try { NativeLog.w("Mac.apk.PresentedSdk", msg); }
        catch (Throwable t) { System.err.println("[W] Mac.apk.PresentedSdk: " + msg); }
    }
    private static void logi(String msg) {
        try { NativeLog.i("Mac.apk.PresentedSdk", msg); }
        catch (Throwable t) { System.err.println("[I] Mac.apk.PresentedSdk: " + msg); }
    }

    /** The app's declared targetSdkVersion, from the BINARY AndroidManifest
     *  inside the APK at MACAPK_APK_PATH. The apktool-decoded text manifest
     *  is NOT usable here: apktool strips <uses-sdk> into apktool.yml
     *  (verified across the decoded corpus: zero uses-sdk elements), which
     *  our pipeline does not keep, so the binary manifest is the only
     *  reliable source. AOSP PackageParser defaulting is mirrored:
     *  targetSdkVersion absent -> minSdkVersion -> 1. Returns 0 when the
     *  gate cannot answer (no path, no zip entry, parse failure). */
    private static int[] readSdks() {
        String apk = System.getenv("MACAPK_APK_PATH");
        if (apk == null || apk.isEmpty()) return new int[2];  // no app: the broker, --gms, --verify-apk
        return readSdksFromApk(apk);
    }

    /** The level presented to an app with this minSdkVersion (0 = not declared): the platform's, or its
     *  minSdk when that is above it, up to MAX_KNOWN_SDK. Package-visible for the unit test. */
    static int presentedFor(int min) {
        return Math.max(PLATFORM_SDK, Math.min(min, MAX_KNOWN_SDK));
    }

    /** Public because Manifest.java needs the same read: the decoded text
     *  manifest it parses today has NO uses-sdk element (apktool strips it),
     *  so Manifest.targetSdk silently degrades to 1 for every app, and
     *  Boot's targetSdk-gated rules (resizeableActivity >= 24, the pre-O
     *  aspect cap) all run on 1. This helper is the cure; wiring it into
     *  Manifest belongs to that file's owner. Returns 0 when unreadable. */
    public static int readTargetSdkFromApk(String apk) {
        return readSdksFromApk(apk)[0];
    }

    /** {targetSdkVersion, minSdkVersion} from the APK's binary manifest, with
     *  readTargetSdkFromApk's defaulting for the target; minSdk is 0 when the
     *  manifest declares none, and both are 0 when it cannot be read. */
    static int[] readSdksFromApk(String apk) {
        try (java.util.zip.ZipFile zf = new java.util.zip.ZipFile(apk)) {
            java.util.zip.ZipEntry e = zf.getEntry("AndroidManifest.xml");
            byte[] axml;
            if (e != null) {
                try (java.io.InputStream in = zf.getInputStream(e)) {
                    axml = in.readAllBytes();
                }
            } else {
                // No top-level AndroidManifest.xml is the NORMAL shape of a
                // multi-part bundle (.apkm / .xapk / .apks), whose root holds
                // base.apk plus config splits -- 11 of the 62-app local corpus,
                // several of them in the protected sweep. Returning 0 here made
                // the caller present the default level while
                // ApplicationInfo.targetSdkVersion, which parses the same
                // bundle through Manifest.parse, reported the app's real level.
                // One app, two answers: every targetSdk-gated AOSP behaviour
                // (Build.VERSION.SDK_INT, the pre-O aspect cap, resizeability,
                // the scoped-storage and notification-permission gates) then
                // disagreed with the app's own ApplicationInfo.
                //
                // Manifest.binaryManifestFromBundle is the SAME base-member
                // selector Manifest.parse uses, deliberately shared rather than
                // re-implemented, so the two cannot drift apart.
                axml = Manifest.binaryManifestFromBundle(zf);
                if (axml == null) {
                    logw("no AndroidManifest.xml in "
                        + apk + "; presenting API " + PLATFORM_SDK);
                    return new int[2];
                }
            }
            org.w3c.dom.Document doc = BinaryXmlParser.parse(axml);
            org.w3c.dom.NodeList sdks = doc.getElementsByTagName("uses-sdk");
            int target = 0, min = 0;
            if (sdks.getLength() > 0) {
                org.w3c.dom.Element sdk = (org.w3c.dom.Element) sdks.item(0);
                target = parseIntAttr(sdk, "targetSdkVersion");
                min    = parseIntAttr(sdk, "minSdkVersion");
            }
            if (target == 0) target = min > 0 ? min : 1;
            return new int[] { target, min };
        } catch (Throwable t) {
            logw("binary manifest read failed for "
                + apk + " (" + t + "); presenting API " + PLATFORM_SDK);
            return new int[2];
        }
    }

    private static int parseIntAttr(org.w3c.dom.Element el, String name) {
        String v = el.getAttributeNS(
            "http://schemas.android.com/apk/res/android", name);
        if (v == null || v.isEmpty()) return 0;
        try {
            // BinaryXmlParser renders int-typed attributes as decimal text.
            return Integer.parseInt(v.trim());
        } catch (NumberFormatException nfe) {
            return 0;
        }
    }
}

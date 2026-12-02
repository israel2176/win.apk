// AospManifest.java -- an APK's manifest as Android reads it: AOSP 14's own parser
// (ParsingPackageUtils, lib/aosp-app.jar), which the system server runs at install on a device.
//
// Manifest.java reads the same file by hand into Win.apk's own model, and field by field its
// answers are becoming this parse's (docs/research/core-compat.md, section 6; issue #393). The
// first: android:enabled of the application and of every component, which AOSP resolves when it is
// a resource (WorkManager's SystemAlarmService is enabled="@bool/..." and disabled on a phone) and
// Manifest.java took for enabled; then an activity's task affinity, which is the application's
// when the activity names none.
//
// One parse per file, kept. Where AOSP's parser cannot read the file (a bundle that is not an APK,
// one split alone, a manifest Android would refuse at install, a JVM with no AOSP resources or
// without the parser's classes, as some tests are) there
// is none, said once per file in the log, and the caller keeps what it read itself: how this
// differs from a phone, which would not have installed such a package.
package com.macapk.loader;

import android.content.pm.parsing.result.ParseResult;
import android.content.pm.parsing.result.ParseTypeImpl;

import com.android.server.pm.parsing.pkg.ParsedPackage;
import com.android.server.pm.pkg.component.ParsedComponent;
import com.android.server.pm.pkg.component.ParsedMainComponent;
import com.android.server.pm.pkg.parsing.ParsingPackageUtils;

import java.io.File;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

final class AospManifest {
    private static final String TAG = "Win.apk.AospManifest";

    /** android:enabled by component class name, and the application's. */
    final boolean applicationEnabled;
    private final Map<String, Boolean> enabled = new HashMap<>();
    /** An activity's task affinity as AOSP resolves it: its own, else the application's, else the
     *  package name; null for one it declares empty. */
    private final Map<String, String> taskAffinity = new HashMap<>();
    private final String packageName;

    private AospManifest(ParsedPackage p) {
        packageName = p.getPackageName();
        applicationEnabled = p.isEnabled();
        note(p.getActivities());
        for (com.android.server.pm.pkg.component.ParsedActivity act : p.getActivities()) {
            taskAffinity.put(act.getName(), act.getTaskAffinity());
        }
        note(p.getReceivers());
        note(p.getServices());
        note(p.getProviders());
    }

    private void note(List<? extends ParsedMainComponent> components) {
        for (ParsedMainComponent c : components) enabled.put(((ParsedComponent) c).getName(), c.isEnabled());
    }

    /** android:enabled of the component of this class name, or null when the parse has none of
     *  that name. A name with no dot is the package's, as AOSP builds class names. */
    Boolean enabled(String className) {
        if (className == null) return null;
        Boolean b = enabled.get(className);
        if (b == null && className.indexOf('.') < 0) b = enabled.get(packageName + "." + className);
        return b;
    }

    /** Whether the parse has an activity (or alias) of this class name. */
    boolean hasActivity(String className) { return taskAffinity.containsKey(className); }

    /** That activity's task affinity (above). */
    String taskAffinity(String className) { return taskAffinity.get(className); }

    // path -> { length, modified, AospManifest or NONE }
    private static final Map<String, Object[]> PARSED = new ConcurrentHashMap<>();
    private static final Object NONE = new Object();

    /** AOSP's parse of this APK, or null when there is none (the header says when). */
    static AospManifest of(String apkPath) {
        if (apkPath == null || apkPath.isEmpty()) return null;
        File f = new File(apkPath);
        long size = f.length(), modified = f.lastModified();
        Object[] hit = PARSED.get(apkPath);
        if (hit != null && (Long) hit[0] == size && (Long) hit[1] == modified) {
            return hit[2] == NONE ? null : (AospManifest) hit[2];
        }
        AospManifest m = null;
        String why = null;
        long t0 = System.nanoTime();
        try {
            com.macapk.loader.res.ResBackend.get().ensureSystemAssets();
            // By reflection: the method's signature names PermissionManager.SplitPermissionInfo, and
            // the framework has no PermissionManager for javac to read it from (the list is empty).
            @SuppressWarnings("unchecked")
            ParseResult<ParsedPackage> r = (ParseResult<ParsedPackage>) ParsingPackageUtils.class
                    .getMethod("parseDefault", android.content.pm.parsing.result.ParseInput.class, File.class,
                            int.class, List.class, boolean.class)
                    .invoke(null,
                    ParseTypeImpl.forParsingWithoutPlatformCompat(), f, 0, new ArrayList<>(), false);
            if (r.isError()) why = r.getErrorCode() + " " + r.getErrorMessage();
            else m = new AospManifest(r.getResult());
        } catch (java.lang.reflect.InvocationTargetException t) {
            why = String.valueOf(t.getCause());
        } catch (Throwable t) {
            why = t.toString();
        }
        long ms = (System.nanoTime() - t0) / 1_000_000;
        if (m != null) {
            NativeLog.i(TAG, "AOSP's parse of " + f.getName() + ": " + m.enabled.size() + " components in " + ms + " ms");
        } else {
            NativeLog.w(TAG, "no AOSP parse of " + f.getName() + " (" + why + "); its manifest is read by Manifest alone");
        }
        PARSED.put(apkPath, new Object[] { size, modified, m == null ? NONE : m });
        return m;
    }
}

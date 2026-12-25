// AospManifest.java -- an APK's manifest as Android reads it: AOSP 14's own parser
// (ParsingPackageUtils, lib/aosp-app.jar), which the system server runs at install on a device.
//
// Manifest.java reads the same file by hand into Win.apk's own model, and field by field its
// answers are becoming this parse's (docs/research/core-compat.md, section 6; issue #393). The
// first: android:enabled of the application and of every component, which AOSP resolves when it is
// a resource (WorkManager's SystemAlarmService is enabled="@bool/..." and disabled on a phone) and
// Manifest.java took for enabled; then an activity's task affinity, which is the application's
// when the activity names none; its configChanges; which of its intent filters are registered
// (none without an action); the permissions the package requests; and the permissions and
// permission groups it declares, each made into the record PackageManager hands out by the system
// server's own PackageInfoUtils.
//
// One parse per file, kept. Where AOSP's parser cannot read the file (a bundle that is not an APK,
// one split alone, a manifest Android would refuse at install, a JVM with no AOSP resources or
// without the parser's classes, as some tests are) there
// is none, said once per file in the log, and the caller keeps what it read itself: how this
// differs from a phone, which would not have installed such a package.
package com.macapk.loader;

import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageItemInfo;
import android.content.pm.ProviderInfo;
import android.content.pm.ServiceInfo;
import android.content.pm.parsing.result.ParseResult;
import android.content.pm.parsing.result.ParseTypeImpl;

import com.android.server.pm.parsing.PackageInfoUtils;
import com.android.server.pm.parsing.pkg.AndroidPackageUtils;
import com.android.server.pm.parsing.pkg.ParsedPackage;
import com.android.server.pm.pkg.AndroidPackage;
import com.android.server.pm.pkg.PackageUserStateInternal;
import com.android.server.pm.pkg.component.ParsedActivity;
import com.android.server.pm.pkg.component.ParsedComponent;
import com.android.server.pm.pkg.component.ParsedMainComponent;
import com.android.server.pm.pkg.component.ParsedProvider;
import com.android.server.pm.pkg.component.ParsedService;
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
    /** An activity's configChanges as ActivityInfo holds it on a device: what the manifest names,
     *  and mcc and mnc unless android:recreateOnConfigChanges asks for them back. */
    private final Map<String, Integer> configChanges = new HashMap<>();
    /** The action sets of the intent filters AOSP registered for an activity or a receiver, in
     *  order: it registers none that has no action. */
    private final Map<String, List<java.util.Set<String>>> filterActions = new HashMap<>();
    /** The permissions the package requests, in AOSP's order: those of the manifest that apply at
     *  this API level, and the ones AOSP adds to an app that targets an older one
     *  (POST_NOTIFICATIONS below 33, the storage and phone-state ones of the first releases). */
    private final List<String[]> usesPermissions = new ArrayList<>();  // { name, flags }
    /** The <permission> and <permission-tree> elements, in order, and the <permission-group>s. */
    private final List<com.android.server.pm.pkg.component.ParsedPermission> permissions;
    private final List<com.android.server.pm.pkg.component.ParsedPermissionGroup> permissionGroups;
    private final String packageName;
    /** The package, and its components by class name: what the infos below are made of. */
    private final AndroidPackage pkg;
    private final Map<String, ParsedActivity> activities = new HashMap<>();
    private final Map<String, ParsedActivity> receivers = new HashMap<>();
    private final Map<String, ParsedService> services = new HashMap<>();
    private final Map<String, ParsedProvider> providers = new HashMap<>();
    /** A package installed for the user with nothing changed since: whether it, or a component, is
     *  enabled is MacApkPackageManager's to say. */
    private static final PackageUserStateInternal INSTALLED = PackageUserStateInternal.DEFAULT;

    private AospManifest(ParsedPackage p) {
        packageName = p.getPackageName();
        pkg = (AndroidPackage) p;
        for (ParsedActivity c : p.getActivities()) activities.put(c.getName(), c);
        for (ParsedActivity c : p.getReceivers()) receivers.put(c.getName(), c);
        for (ParsedService c : p.getServices()) services.put(c.getName(), c);
        for (ParsedProvider c : p.getProviders()) providers.put(c.getName(), c);
        applicationEnabled = p.isEnabled();
        note(p.getActivities());
        for (com.android.server.pm.pkg.component.ParsedActivity act : p.getActivities()) {
            taskAffinity.put(act.getName(), act.getTaskAffinity());
            configChanges.put(act.getName(), act.getConfigChanges());
            noteFilters(act);
        }
        for (com.android.server.pm.pkg.component.ParsedActivity r : p.getReceivers()) noteFilters(r);
        for (com.android.server.pm.pkg.component.ParsedUsesPermission u : p.getUsesPermissions()) {
            usesPermissions.add(new String[] { u.getName(), Integer.toString(u.getUsesPermissionFlags()) });
        }
        permissions = p.getPermissions();
        permissionGroups = p.getPermissionGroups();
        note(p.getReceivers());
        note(p.getServices());
        note(p.getProviders());
    }

    private void noteFilters(com.android.server.pm.pkg.component.ParsedActivity c) {
        List<java.util.Set<String>> sets = new ArrayList<>();
        for (com.android.server.pm.pkg.component.ParsedIntentInfo i : c.getIntents()) {
            java.util.Set<String> actions = new java.util.HashSet<>();
            for (int k = 0; k < i.getIntentFilter().countActions(); k++) actions.add(i.getIntentFilter().getAction(k));
            sets.add(actions);
        }
        filterActions.put(c.getName(), sets);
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

    /** That activity's configChanges (above). */
    int configChanges(String className) { return configChanges.get(className); }

    /** Which of a component's intent filters, given as their action lists in manifest order, AOSP
     *  registered: each of AOSP's is matched, in order, with the next that has the same actions.
     *  Null when the parse has no activity or receiver of this name. */
    boolean[] registered(String className, List<List<String>> actionsOfEach) {
        List<java.util.Set<String>> kept = filterActions.get(className);
        if (kept == null) return null;
        boolean[] out = new boolean[actionsOfEach.size()];
        int next = 0;
        for (int i = 0; i < out.length && next < kept.size(); i++) {
            if (kept.get(next).equals(new java.util.HashSet<>(actionsOfEach.get(i)))) {
                out[i] = true;
                next++;
            }
        }
        return out;
    }

    /** The requested permissions (above), each { name, usesPermissionFlags }. */
    List<String[]> usesPermissions() { return usesPermissions; }

    /** PackageInfo.permissions as the system server fills it for these flags: every <permission>
     *  and <permission-tree>, in order. `trees` false leaves the trees out: the permissions the
     *  package defines. */
    List<android.content.pm.PermissionInfo> permissions(long flags, boolean trees) {
        List<android.content.pm.PermissionInfo> out = new ArrayList<>(permissions.size());
        for (com.android.server.pm.pkg.component.ParsedPermission p : permissions) {
            if (!trees && p.isTree()) continue;
            out.add(com.android.server.pm.parsing.PackageInfoUtils.generatePermissionInfo(p, flags));
        }
        return out;
    }

    /** The <permission-group>s, each as PackageManager.getPermissionGroupInfo answers for these flags. */
    List<android.content.pm.PermissionGroupInfo> permissionGroups(long flags) {
        List<android.content.pm.PermissionGroupInfo> out = new ArrayList<>(permissionGroups.size());
        for (com.android.server.pm.pkg.component.ParsedPermissionGroup g : permissionGroups) {
            out.add(com.android.server.pm.parsing.PackageInfoUtils.generatePermissionGroupInfo(g, flags));
        }
        return out;
    }

    /** What PackageManager answers for an activity (or alias) or a receiver of this class name with
     *  these flags, as the system server makes it (PackageInfoUtils), its applicationInfo `app`; null
     *  when the parse has none of that name. The next two: a service's, a provider's. */
    ActivityInfo activityInfo(String className, long flags, ApplicationInfo app) {
        ParsedActivity a = activities.get(className);
        if (a == null) a = receivers.get(className);
        return own(PackageInfoUtils.generateActivityInfo(pkg, a, flags, INSTALLED, app, 0, null));
    }

    ServiceInfo serviceInfo(String className, long flags, ApplicationInfo app) {
        return own(PackageInfoUtils.generateServiceInfo(pkg, services.get(className), flags, INSTALLED, app, 0, null));
    }

    ProviderInfo providerInfo(String className, long flags, ApplicationInfo app) {
        return own(PackageInfoUtils.generateProviderInfo(pkg, providers.get(className), flags, INSTALLED, app, 0, null));
    }

    /** The package's ApplicationInfo as its manifest alone gives it, for these flags: what the
     *  installation adds (paths, uid, native library directory, installed) is the caller's. */
    ApplicationInfo applicationInfo(long flags) {
        ApplicationInfo info = AndroidPackageUtils.generateAppInfoWithoutState(pkg);
        info.flags = PackageInfoUtils.appInfoFlags(pkg, null);
        info.privateFlags = PackageInfoUtils.appInfoPrivateFlags(pkg, null);
        // PackageInfoUtils.appInfoPrivateFlagsExt without the system server's list of the platform's
        // apps that may use hidden API, which no app here is on.
        info.privateFlagsExt = (pkg.isProfileable() ? ApplicationInfo.PRIVATE_FLAG_EXT_PROFILEABLE : 0)
                | (pkg.hasRequestForegroundServiceExemption()
                        ? ApplicationInfo.PRIVATE_FLAG_EXT_REQUEST_FOREGROUND_SERVICE_EXEMPTION : 0)
                | (pkg.isAttributionsUserVisible() ? ApplicationInfo.PRIVATE_FLAG_EXT_ATTRIBUTIONS_ARE_USER_VISIBLE : 0)
                | (pkg.isOnBackInvokedCallbackEnabled()
                        ? ApplicationInfo.PRIVATE_FLAG_EXT_ENABLE_ON_BACK_INVOKED_CALLBACK : 0);
        if ((flags & android.content.pm.PackageManager.GET_META_DATA) == 0) info.metaData = null;
        return own(info);
    }

    /** The parse is kept and on a device the info crosses to the app in a parcel: the app gets a
     *  Bundle of its own, so that what it puts there stays its own. */
    private static <T extends PackageItemInfo> T own(T info) {
        if (info != null && info.metaData != null) info.metaData = new android.os.Bundle(info.metaData);
        return info;
    }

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

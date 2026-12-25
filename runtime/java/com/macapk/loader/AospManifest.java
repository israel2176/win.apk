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
// server's own PackageInfoUtils; and the application's own record, ApplicationInfo, made by the
// same class from the parse and the system's state of the package (applicationInfo below), with an
// activity's and a receiver's, a service's and a provider's (activityInfo, serviceInfo and
// providerInfo below).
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
    private final ParsedPackage pkg;
    /** The activities, aliases and receivers by class name. */
    private final Map<String, com.android.server.pm.pkg.component.ParsedActivity> activities = new HashMap<>();
    private final Map<String, com.android.server.pm.pkg.component.ParsedService> services = new HashMap<>();
    private final Map<String, com.android.server.pm.pkg.component.ParsedProvider> providers = new HashMap<>();

    private AospManifest(ParsedPackage p) {
        packageName = p.getPackageName();
        pkg = p;
        applicationEnabled = p.isEnabled();
        note(p.getActivities());
        for (com.android.server.pm.pkg.component.ParsedActivity act : p.getActivities()) {
            activities.put(act.getName(), act);
            taskAffinity.put(act.getName(), act.getTaskAffinity());
            configChanges.put(act.getName(), act.getConfigChanges());
            noteFilters(act);
        }
        for (com.android.server.pm.pkg.component.ParsedActivity r : p.getReceivers()) {
            activities.put(r.getName(), r);
            noteFilters(r);
        }
        for (com.android.server.pm.pkg.component.ParsedUsesPermission u : p.getUsesPermissions()) {
            usesPermissions.add(new String[] { u.getName(), Integer.toString(u.getUsesPermissionFlags()) });
        }
        permissions = p.getPermissions();
        permissionGroups = p.getPermissionGroups();
        note(p.getReceivers());
        note(p.getServices());
        note(p.getProviders());
        for (com.android.server.pm.pkg.component.ParsedService s : p.getServices()) services.put(s.getName(), s);
        for (com.android.server.pm.pkg.component.ParsedProvider c : p.getProviders()) providers.put(c.getName(), c);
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

    /** ApplicationInfo as the system server makes it for these flags
     *  (PackageInfoUtils.generateApplicationInfo): everything the manifest says of the
     *  application, with the flags' gates (metaData only for GET_META_DATA). `enabledSetting` is
     *  PackageManager.setApplicationEnabledSetting's state of the package. What the system decides
     *  at install is not in it and the caller's to set, as the server sets it on the package before
     *  this: the uid, the installed files' paths, the native library directory. */
    android.content.pm.ApplicationInfo applicationInfo(long flags, int enabledSetting) {
        if (TRANSIENT == null) return null;
        com.android.server.pm.pkg.PackageUserStateInternal user = userState(enabledSetting);
        com.android.server.pm.pkg.PackageStateInternal setting = packageState(user);
        android.content.pm.ApplicationInfo info =
                com.android.server.pm.parsing.PackageInfoUtils.generateApplicationInfo(pkg, flags, user, 0, setting);
        if (info == null) return null;
        // The manifest's flags. The server computes the three words once, when it finishes the
        // package at the end of an install (PackageImpl.hideAsFinal), and the generator starts from
        // them. That step also asks the system configuration (SystemConfig, for the hidden-API
        // allowlist), a table of the system server's own process that Win.apk has none of, so the
        // parse is not finished here and the words are computed per record: the first two by the
        // functions the server calls, the third as its function does without the allowlist.
        info.flags |= com.android.server.pm.parsing.PackageInfoUtils.appInfoFlags(pkg, setting);
        info.privateFlags |= com.android.server.pm.parsing.PackageInfoUtils.appInfoPrivateFlags(pkg, setting);
        if (pkg.isProfileable()) info.privateFlagsExt |= android.content.pm.ApplicationInfo.PRIVATE_FLAG_EXT_PROFILEABLE;
        if (pkg.hasRequestForegroundServiceExemption()) {
            info.privateFlagsExt |= android.content.pm.ApplicationInfo.PRIVATE_FLAG_EXT_REQUEST_FOREGROUND_SERVICE_EXEMPTION;
        }
        if (pkg.isAttributionsUserVisible()) {
            info.privateFlagsExt |= android.content.pm.ApplicationInfo.PRIVATE_FLAG_EXT_ATTRIBUTIONS_ARE_USER_VISIBLE;
        }
        if (pkg.isOnBackInvokedCallbackEnabled()) {
            info.privateFlagsExt |= android.content.pm.ApplicationInfo.PRIVATE_FLAG_EXT_ENABLE_ON_BACK_INVOKED_CALLBACK;
        }
        return info;
    }

    /** ActivityInfo of an activity, an alias or a receiver as the system server makes it for these
     *  flags (PackageInfoUtils.generateActivityInfo), owned by this application's record; null when
     *  the parse has none of that class name. Whether the component is enabled for the caller is
     *  the caller's to ask first, as the server does. */
    android.content.pm.ActivityInfo activityInfo(String className, long flags,
                                                 android.content.pm.ApplicationInfo application) {
        com.android.server.pm.pkg.component.ParsedActivity a = activities.get(className);
        if (a == null || TRANSIENT == null) return null;
        return com.android.server.pm.parsing.PackageInfoUtils.generateActivityInfo(pkg, a, flags,
                INSTALLED, application, 0, INSTALLED_STATE);
    }

    /** ServiceInfo of a service, as activityInfo above (PackageInfoUtils.generateServiceInfo). */
    android.content.pm.ServiceInfo serviceInfo(String className, long flags,
                                               android.content.pm.ApplicationInfo application) {
        com.android.server.pm.pkg.component.ParsedService s = services.get(className);
        if (s == null || TRANSIENT == null) return null;
        return com.android.server.pm.parsing.PackageInfoUtils.generateServiceInfo(pkg, s, flags,
                INSTALLED, application, 0, INSTALLED_STATE);
    }

    /** ProviderInfo of a provider, as activityInfo above (PackageInfoUtils.generateProviderInfo). */
    android.content.pm.ProviderInfo providerInfo(String className, long flags,
                                                 android.content.pm.ApplicationInfo application) {
        com.android.server.pm.pkg.component.ParsedProvider p = providers.get(className);
        if (p == null || TRANSIENT == null) return null;
        return com.android.server.pm.parsing.PackageInfoUtils.generateProviderInfo(pkg, p, flags,
                INSTALLED, application, 0, INSTALLED_STATE);
    }

    // The system's state of a package, PackageStateInternal and PackageUserStateInternal, is the
    // system server's PackageSetting on a device. Win.apk keeps no such table: what it knows of an
    // installed package (its uid, its files, its enabled setting) is the package manager's, and
    // the generators are given an object that answers those and, for the rest of the two
    // interfaces, what a package installed for the one user with nothing else set answers: false,
    // zero, none.
    private static com.android.server.pm.pkg.PackageUserStateInternal userState(int enabledSetting) {
        Map<String, Object> user = new HashMap<>();
        user.put("isInstalled", true);
        user.put("getEnabledState", enabledSetting);
        return state(com.android.server.pm.pkg.PackageUserStateInternal.class, user);
    }

    private static com.android.server.pm.pkg.PackageStateInternal packageState(
            com.android.server.pm.pkg.PackageUserStateInternal user) {
        Map<String, Object> state = new HashMap<>();
        state.put("getTransientState", TRANSIENT);
        state.put("getUserStateOrDefault", user);
        return state(com.android.server.pm.pkg.PackageStateInternal.class, state);
    }

    private static <T> T state(Class<T> type, Map<String, Object> answers) {
        return type.cast(java.lang.reflect.Proxy.newProxyInstance(type.getClassLoader(), new Class<?>[] { type },
                (proxy, method, args) -> {
                    Object v = answers.get(method.getName());
                    if (v != null) return v;
                    Class<?> r = method.getReturnType();
                    if (r == boolean.class) return false;
                    if (r == int.class) return 0;
                    if (r == long.class) return 0L;
                    if (r == float.class) return 0f;
                    return null;
                }));
    }

    /** PackageStateInternal.getTransientState of such a package: no shared libraries, not hidden.
     *  By reflection: the constructor names PackageSetting, which javac has no class of. */
    private static final Object TRANSIENT;
    static {
        Object t = null;
        try {
            t = com.android.server.pm.pkg.PackageStateUnserialized.class.getDeclaredConstructors()[0]
                    .newInstance(new Object[] { null });
        } catch (Throwable e) {
            NativeLog.w(TAG, "no PackageStateUnserialized (" + e + "); application records are Manifest's");
        }
        TRANSIENT = t;
    }

    /** The state of an installed package with nothing set, all a component's record asks for. */
    private static final com.android.server.pm.pkg.PackageUserStateInternal INSTALLED = userState(0);
    private static final com.android.server.pm.pkg.PackageStateInternal INSTALLED_STATE = packageState(INSTALLED);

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

// IShortcutService in this process ("shortcut"), what AOSP's ShortcutManager asks system_server's
// ShortcutService (frameworks/base/services/core/java/com/android/server/pm). It keeps the app's shortcuts
// under the same rules: the declared ones cannot be changed, at most 15 dynamic and declared ones per launcher
// activity, ranks made consecutive, a published icon not handed back. com.macapk.loader.ShortcutStore keeps
// them and gives them to Windows, whose jump list shows them.
//
// How it differs from a device: nothing pins a shortcut (isRequestPinShortcutSupported is false, as where the
// launcher does not support it), a long-lived one is not cached for notifications, no sharing target is
// matched to one, and there is no rate limit (AOSP has none for an app on screen).
package com.winapk.aospapp;

import android.app.ActivityThread;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.IntentSender;
import android.content.pm.ParceledListSlice;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.os.Handler;

import com.android.internal.infra.AndroidFuture;
import com.macapk.loader.ShortcutStore;

import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;
import java.util.Objects;
import java.util.function.Consumer;

public final class ShortcutService {
    private static final int MAX_UPDATES = 10;        // ShortcutService.DEFAULT_MAX_UPDATES_PER_INTERVAL
    private static final int MAX_ICON_DP = 96;        // ShortcutService.DEFAULT_MAX_ICON_DIMENSION_DP
    private static final long PUBLISH_DELAY_MS = 500;
    /** The first list of a start, for the declared ones, out of the way of the app's own start. */
    private static final long FIRST_PUBLISH_MS = 5000;

    private final AospApp app;
    private final Handler handler;
    private final Runnable publish = this::publish;

    ShortcutService(AospApp app, Handler handler) {
        this.app = app;
        this.handler = handler;
        handler.postDelayed(publish, FIRST_PUBLISH_MS);
    }

    private ShortcutStore store() { return ShortcutStore.of(app.info.packageName, app.packageManager); }

    // ---- publishing ----------------------------------------------------------------------------------

    public boolean setDynamicShortcuts(String pkg, ParceledListSlice list, int user) {
        verifyCaller(pkg);
        List<ShortcutInfo> incoming = incoming(list, false);
        change(all -> {
            ensureNotDeclared(all, incoming);
            enforceMax(all, incoming, false);
            all.removeIf(s -> s.isDynamic());
            for (ShortcutInfo s : incoming) putDynamic(all, s);
        });
        return true;
    }

    public boolean addDynamicShortcuts(String pkg, ParceledListSlice list, int user) {
        verifyCaller(pkg);
        List<ShortcutInfo> incoming = incoming(list, false);
        change(all -> {
            ensureNotDeclared(all, incoming);
            enforceMax(all, incoming, true);
            for (ShortcutInfo s : incoming) {
                s.setRankChanged();
                putDynamic(all, s);
            }
        });
        return true;
    }

    public void pushDynamicShortcut(String pkg, ShortcutInfo shortcut, int user) {
        verifyCaller(pkg);
        List<ShortcutInfo> incoming = incoming(new ParceledListSlice<>(List.of(shortcut)), false);
        change(all -> {
            ensureNotDeclared(all, incoming);
            ShortcutInfo s = incoming.get(0);
            if (find(all, s.getId()) == null) {
                // A full list drops its lowest ranked one.
                List<ShortcutInfo> there = new ArrayList<>();
                int declared = 0;
                for (ShortcutInfo o : all) {
                    if (!Objects.equals(o.getActivity(), s.getActivity())) continue;
                    if (o.isDeclaredInManifest()) declared++; else if (o.isDynamic()) there.add(o);
                }
                if (declared + there.size() >= ShortcutStore.MAX_PER_ACTIVITY) {
                    if (there.isEmpty()) {
                        throw new IllegalArgumentException("Max number of dynamic shortcuts exceeded");
                    }
                    all.remove(there.stream().max(Comparator.comparingInt(ShortcutInfo::getRank)).get());
                }
            }
            s.setRankChanged();
            putDynamic(all, s);
        });
    }

    public boolean updateShortcuts(String pkg, ParceledListSlice list, int user) {
        verifyCaller(pkg);
        List<ShortcutInfo> incoming = incoming(list, true);
        change(all -> {
            ensureNotDeclared(all, incoming);
            for (ShortcutInfo s : incoming) {
                ShortcutInfo old = find(all, s.getId());
                if (old == null) continue;
                String path = s.getBitmapPath();
                old.copyNonNullFieldsFrom(s);
                if (path != null) old.setBitmapPath(path);
                if (s.hasRank()) old.setRankChanged();
                old.updateTimestamp();
            }
        });
        return true;
    }

    public void removeDynamicShortcuts(String pkg, List<String> ids, int user) {
        verifyCaller(pkg);
        Objects.requireNonNull(ids, "shortcutIds must be provided");
        change(all -> {
            ensureNotDeclaredIds(all, ids);
            all.removeIf(s -> !s.isDeclaredInManifest() && ids.contains(s.getId()));
        });
    }

    public void removeLongLivedShortcuts(String pkg, List<String> ids, int user) {
        removeDynamicShortcuts(pkg, ids, user);
    }

    public void removeAllDynamicShortcuts(String pkg, int user) {
        verifyCaller(pkg);
        change(all -> all.removeIf(s -> !s.isDeclaredInManifest()));
    }

    /** A disabled dynamic shortcut is removed; only a pinned one stays, disabled, and nothing is pinned here. */
    public void disableShortcuts(String pkg, List<String> ids, CharSequence message, int messageResId, int user) {
        removeDynamicShortcuts(pkg, ids, user);
    }

    public void enableShortcuts(String pkg, List<String> ids, int user) {
        verifyCaller(pkg);
        Objects.requireNonNull(ids, "shortcutIds must be provided");
        change(all -> ensureNotDeclaredIds(all, ids));
    }

    // ---- asking --------------------------------------------------------------------------------------

    public ParceledListSlice getShortcuts(String pkg, int match, int user) {
        verifyCaller(pkg);
        boolean dynamic = (match & ShortcutManager.FLAG_MATCH_DYNAMIC) != 0;
        boolean declared = (match & ShortcutManager.FLAG_MATCH_MANIFEST) != 0;
        List<ShortcutInfo> out = new ArrayList<>();
        ShortcutStore store = store();
        synchronized (store) {
            for (ShortcutInfo s : store.all()) {
                if (!(dynamic && s.isDynamic() || declared && s.isDeclaredInManifest() && s.isEnabled())) continue;
                ShortcutInfo copy = s.clone(ShortcutInfo.CLONE_REMOVE_FOR_CREATOR);
                copy.setReturnedByServer();
                out.add(copy);
            }
        }
        return new ParceledListSlice<>(out);
    }

    public int getMaxShortcutCountPerActivity(String pkg, int user) {
        verifyCaller(pkg);
        return ShortcutStore.MAX_PER_ACTIVITY;
    }

    public int getRemainingCallCount(String pkg, int user) {
        verifyCaller(pkg);
        return MAX_UPDATES;
    }

    public long getRateLimitResetTime(String pkg, int user) {
        verifyCaller(pkg);
        long day = 24 * 60 * 60 * 1000L;
        return (System.currentTimeMillis() / day + 1) * day;
    }

    public int getIconMaxDimensions(String pkg, int user) {
        verifyCaller(pkg);
        return Math.max(1, Math.round(MAX_ICON_DP
                * android.content.res.Resources.getSystem().getDisplayMetrics().density));
    }

    /** Usage statistics rank a launcher's suggestions; Windows ranks its own. */
    public void reportShortcutUsed(String pkg, String id, int user) { verifyCaller(pkg); }

    public boolean isRequestPinItemSupported(int user, int requestType) { return false; }

    public void requestPinShortcut(String pkg, ShortcutInfo shortcut, IntentSender result, int user,
                                   AndroidFuture<String> answer) {
        verifyCaller(pkg);
        answer.complete(String.valueOf(false));
    }

    public void createShortcutResultIntent(String pkg, ShortcutInfo shortcut, int user,
                                           AndroidFuture<Intent> answer) {
        verifyCaller(pkg);
        answer.complete(null);
    }

    public ParceledListSlice getShareTargets(String pkg, IntentFilter filter, int user) {
        return new ParceledListSlice<>(new ArrayList<ShortcutManager.ShareShortcutInfo>());
    }

    public boolean hasShareTargets(String pkg, String packageToCheck, int user) { return false; }

    public void onApplicationActive(String pkg, int user) {}

    // ---- the rules -----------------------------------------------------------------------------------

    private void verifyCaller(String pkg) {
        if (!Objects.equals(pkg, app.info.packageName)) {
            throw new SecurityException("Calling package name mismatch: " + pkg);
        }
    }

    /** Copies of what the app gave, checked as fixUpIncomingShortcutInfo does, each icon drawn. */
    private List<ShortcutInfo> incoming(ParceledListSlice<?> list, boolean update) {
        List<ComponentName> launchers = store().launcherActivities();
        List<ShortcutInfo> out = new ArrayList<>();
        for (Object o : list.getList()) {
            ShortcutInfo given = Objects.requireNonNull((ShortcutInfo) o, "Null shortcut detected");
            if (!app.info.packageName.equals(given.getPackage())) {
                throw new SecurityException("Shortcut package name mismatch");
            }
            if (given.getActivity() != null && !launchers.contains(given.getActivity())) {
                throw new IllegalStateException("Cannot publish shortcut: activity " + given.getActivity()
                        + " is not main activity");
            }
            if (given.getIcon() != null) ShortcutInfo.validateIcon(given.getIcon());
            ShortcutInfo s = given.clone(0);
            if (!update) {
                if (s.getActivity() == null) {
                    if (launchers.isEmpty()) {
                        throw new IllegalStateException("Launcher activity not found for package "
                                + app.info.packageName);
                    }
                    s.setActivity(launchers.get(0));
                }
                s.enforceMandatoryFields(false);
            }
            s.replaceFlags(s.getFlags() & ShortcutInfo.FLAG_LONG_LIVED);
            Context context = ActivityThread.currentApplication();
            if (s.hasStringResources()) {   // fixUpShortcutResourceNamesAndValues
                s.lookupAndFillInResourceNames(context.getResources());
                s.resolveResourceStrings(context.getResources());
            }
            if (given.getIcon() != null) {
                s.setBitmapPath(store().drawIcon(context, given.getIcon()));
                s.clearIcon();
            }
            s.setImplicitRank(out.size());
            out.add(s);
        }
        return out;
    }

    private static ShortcutInfo find(List<ShortcutInfo> all, String id) {
        for (ShortcutInfo s : all) if (s.getId().equals(id)) return s;
        return null;
    }

    private static void putDynamic(List<ShortcutInfo> all, ShortcutInfo s) {
        all.removeIf(o -> o.getId().equals(s.getId()));
        s.addFlags(ShortcutInfo.FLAG_DYNAMIC);
        s.updateTimestamp();
        all.add(s);
    }

    private static void ensureNotDeclared(List<ShortcutInfo> all, List<ShortcutInfo> incoming) {
        for (ShortcutInfo s : incoming) ensureNotDeclaredIds(all, List.of(s.getId()));
    }

    private static void ensureNotDeclaredIds(List<ShortcutInfo> all, List<String> ids) {
        for (String id : ids) {
            ShortcutInfo s = find(all, id);
            if (s != null && s.isImmutable()) {
                throw new IllegalArgumentException("Manifest shortcut ID=" + id + " may not be manipulated via APIs");
            }
        }
    }

    /** At most 15 of an activity, declared ones counted (ShortcutPackage.enforceShortcutCountsBeforeOperation). */
    private static void enforceMax(List<ShortcutInfo> all, List<ShortcutInfo> incoming, boolean adding) {
        for (ShortcutInfo in : incoming) {
            java.util.Set<String> ids = new java.util.HashSet<>();
            for (ShortcutInfo s : all) {
                if (Objects.equals(s.getActivity(), in.getActivity()) && (adding || s.isDeclaredInManifest())) {
                    ids.add(s.getId());
                }
            }
            for (ShortcutInfo s : incoming) if (Objects.equals(s.getActivity(), in.getActivity())) ids.add(s.getId());
            if (ids.size() > ShortcutStore.MAX_PER_ACTIVITY) {
                throw new IllegalArgumentException("Max number of dynamic shortcuts exceeded");
            }
        }
    }

    private void change(Consumer<List<ShortcutInfo>> what) {
        ShortcutStore store = store();
        synchronized (store) {
            List<ShortcutInfo> all = store.all();
            what.accept(all);
            adjustRanks(all);
            store.save();
        }
        handler.removeCallbacks(publish);
        handler.postDelayed(publish, PUBLISH_DELAY_MS);
    }

    /** ShortcutPackage.adjustRanks: each activity's dynamic ones ranked 0, 1, 2... by the rank given, one just
     *  given before one that had it, then in the order given. */
    private static void adjustRanks(List<ShortcutInfo> all) {
        List<ShortcutInfo> dynamic = new ArrayList<>();
        for (ShortcutInfo s : all) if (s.isDynamic()) dynamic.add(s);
        dynamic.sort(Comparator.comparingInt(ShortcutInfo::getRank).thenComparing(s -> !s.isRankChanged())
                .thenComparingInt(ShortcutInfo::getImplicitRank).thenComparing(ShortcutInfo::getId));
        java.util.Map<ComponentName, Integer> next = new java.util.HashMap<>();
        for (ShortcutInfo s : dynamic) {
            s.setRank(next.merge(s.getActivity(), 1, Integer::sum) - 1);
            s.clearImplicitRankAndRankChangedFlag();
        }
    }

    private void publish() {
        Context context = ActivityThread.currentApplication();
        if (context == null) return;
        try {
            store().publish(context);
        } catch (RuntimeException e) {
            System.err.println("[aosp-app] the app's shortcuts were not given to Windows: " + e);
        }
    }
}

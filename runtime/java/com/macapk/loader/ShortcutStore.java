// ShortcutStore -- an app's shortcuts (android.content.pm.ShortcutInfo): what a phone's system server keeps of
// them (ShortcutPackage) and its launcher shows of them on a long press of the app's icon. Here Windows shows
// them, in the menu of the app's icon on the taskbar and in Start: its jump list
// (windows/host/native_shortcuts.cpp).
//
// The ones an app declares (the android.app.shortcuts meta-data of its launcher activities) are read from its
// package, as AOSP's ShortcutParser does; the ones it publishes as it runs, com.winapk.aospapp.ShortcutService's,
// are kept in apps\<name>\shortcuts.parcel, sealed for the Windows user (DataProtection) since an intent may
// name a person or a chat. Each shortcut's picture is an .ico in apps\<name>\shortcuts\.
//
// An entry of the jump list starts Win.apk.exe --run <app> --view winapk-shortcut:<id>, the way of an app's own
// links (HostUrlIntake): a copy that runs is handed it, else the app starts with the shortcut's intents.
package com.macapk.loader;

import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.content.pm.ShortcutInfo;
import android.content.res.Resources;
import android.content.res.TypedArray;
import android.content.res.XmlResourceParser;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.Icon;
import android.os.Parcel;
import android.util.ArraySet;
import android.util.AttributeSet;

import org.xmlpull.v1.XmlPullParser;

import java.io.File;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

public final class ShortcutStore {
    private static final String TAG = "Shortcuts";
    private static final String SCHEME = "winapk-shortcut:";
    private static final String META_DATA = "android.app.shortcuts";
    private static final int MAGIC = 0x57534331;   // "WSC1"
    /** AOSP's default (ShortcutService.DEFAULT_MAX_SHORTCUTS_PER_ACTIVITY). */
    public static final int MAX_PER_ACTIVITY = 15;

    // The framework's styleables, in the order of their attributes' ids: Shortcut and ShortcutCategories.
    private static final int[] SHORTCUT = {android.R.attr.icon, android.R.attr.enabled, android.R.attr.shortcutId,
            android.R.attr.shortcutShortLabel, android.R.attr.shortcutLongLabel,
            android.R.attr.shortcutDisabledMessage};
    private static final int ICON = 0, ENABLED = 1, ID = 2, SHORT_LABEL = 3, LONG_LABEL = 4, DISABLED_MESSAGE = 5;
    private static final int[] CATEGORIES = {android.R.attr.name};

    private static ShortcutStore sStore;
    private static Resources sBootResources;

    /** The app's resources for a shortcut that starts it: there is no Application yet to ask for them. */
    static void setBootResources(Resources r) { sBootResources = r; }

    private static Resources resources() {
        android.app.Application app = com.macapk.loader.app.Apps.current();
        return app != null && app.getResources() != null ? app.getResources() : sBootResources;
    }

    /** The one app's of this process. */
    public static synchronized ShortcutStore of(String packageName, PackageManager pm) {
        if (sStore == null) sStore = new ShortcutStore(packageName, pm);
        return sStore;
    }

    private final String packageName;
    private final PackageManager pm;
    /** apps\<name>; null in a JVM with no app of the library. */
    private final File dir;
    private List<ShortcutInfo> shortcuts;
    private long readAt;

    private ShortcutStore(String packageName, PackageManager pm) {
        this.packageName = packageName;
        this.pm = pm;
        String inbox = System.getProperty("winapk.url.inbox");
        this.dir = inbox == null || inbox.isEmpty() ? null : new File(inbox).getParentFile();
    }

    private File file() { return new File(dir, "shortcuts.parcel"); }

    /** Every shortcut, declared and published; the caller holds this object's lock while it changes them.
     *  Another process of the app may have changed the file: then it is read again. */
    public synchronized List<ShortcutInfo> all() {
        long written = dir == null ? 0 : file().lastModified();
        if (shortcuts != null && written == readAt) return shortcuts;
        List<ShortcutInfo> out = new ArrayList<>(declared());
        Set<String> ids = new HashSet<>();
        for (ShortcutInfo s : out) ids.add(s.getId());
        for (ShortcutInfo s : read()) if (ids.add(s.getId())) out.add(s);
        shortcuts = out;
        readAt = written;
        return out;
    }

    public synchronized ShortcutInfo find(String id) {
        for (ShortcutInfo s : all()) if (s.getId().equals(id)) return s;
        return null;
    }

    // ---- the published ones, kept ----------------------------------------------------------------

    private List<ShortcutInfo> read() {
        List<ShortcutInfo> out = new ArrayList<>();
        if (dir == null || !file().isFile()) return out;
        Parcel p = Parcel.obtain();
        try {
            byte[] bytes = DataProtection.unseal(Files.readAllBytes(file().toPath()));
            p.unmarshall(bytes, 0, bytes.length);
            p.setDataPosition(0);
            if (p.readInt() == MAGIC) {
                Resources res = resources();
                for (int n = p.readInt(); n > 0; n--) {
                    ShortcutInfo s = ShortcutInfo.CREATOR.createFromParcel(p);
                    // The app may have been updated since: its resources by their names.
                    s.lookupAndFillInResourceIds(res);
                    out.add(s);
                }
            }
        } catch (Exception e) {
            NativeLog.w(TAG, "the published shortcuts could not be read: " + e);
            out.clear();
        } finally {
            p.recycle();
        }
        return out;
    }

    /** Keeps what the caller changed in all(), under this object's lock. */
    public synchronized void save() {
        if (dir == null) return;
        Parcel p = Parcel.obtain();
        try {
            List<ShortcutInfo> own = new ArrayList<>();
            for (ShortcutInfo s : shortcuts) if (!s.isDeclaredInManifest()) own.add(s);
            p.writeInt(MAGIC);
            p.writeInt(own.size());
            for (ShortcutInfo s : own) s.writeToParcel(p, 0);
            File part = new File(file().getPath() + ".part");
            Files.write(part.toPath(), DataProtection.seal(p.marshall()));
            Files.move(part.toPath(), file().toPath(), StandardCopyOption.REPLACE_EXISTING,
                    StandardCopyOption.ATOMIC_MOVE);
            readAt = file().lastModified();
        } catch (Exception e) {
            NativeLog.w(TAG, "the published shortcuts could not be kept: " + e);
        } finally {
            p.recycle();
        }
    }

    // ---- the declared ones (AOSP ShortcutParser) --------------------------------------------------

    /** The launcher activities, the main one first. */
    public List<ComponentName> launcherActivities() {
        List<ComponentName> out = new ArrayList<>();
        for (ResolveInfo r : launchers()) out.add(new ComponentName(packageName, r.activityInfo.name));
        return out;
    }

    private List<ResolveInfo> launchers() {
        Intent main = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER).setPackage(packageName);
        List<ResolveInfo> out = pm.queryIntentActivities(main, PackageManager.GET_META_DATA);
        return out == null ? List.of() : out;
    }

    private List<ShortcutInfo> declared() {
        List<ShortcutInfo> out = new ArrayList<>();
        Set<String> ids = new HashSet<>();
        for (ResolveInfo r : launchers()) {
            int id = r.activityInfo.metaData == null ? 0 : r.activityInfo.metaData.getInt(META_DATA);
            if (id == 0) continue;
            Resources res = resources();
            try (XmlResourceParser xml = res.getXml(id)) {
                parse(res, xml, new ComponentName(packageName, r.activityInfo.name), ids, out);
            } catch (Exception e) {
                NativeLog.w(TAG, r.activityInfo.name + ": its " + META_DATA + " could not be read: " + e);
            }
        }
        return out;
    }

    private void parse(Resources res, XmlResourceParser xml, ComponentName activity, Set<String> ids,
                       List<ShortcutInfo> out) throws Exception {
        ShortcutInfo current = null;
        List<Intent> intents = new ArrayList<>();
        Set<String> categories = null;
        int rank = 0;
        for (int type; (type = xml.next()) != XmlPullParser.END_DOCUMENT; ) {
            int depth = xml.getDepth();
            String tag = xml.getName();
            if (type == XmlPullParser.END_TAG && depth == 2 && "shortcut".equals(tag) && current != null) {
                // Enabled with no intent, or one with no action: AOSP logs it and leaves it out.
                boolean usable = !intents.isEmpty();
                for (Intent i : intents) usable &= i.getAction() != null;
                if (!current.isEnabled() || usable) {
                    if (usable) {
                        intents.get(0).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK
                                | Intent.FLAG_ACTIVITY_TASK_ON_HOME);
                        current.setIntents(intents.toArray(new Intent[0]));
                    }
                    if (categories != null) current.setCategories(categories);
                    if (ids.add(current.getId()) && rank < MAX_PER_ACTIVITY) {
                        current.setRank(rank++);
                        current.resolveResourceStrings(res);
                        out.add(current);
                    }
                }
                current = null;
            }
            if (type != XmlPullParser.START_TAG) continue;
            AttributeSet attrs = xml;
            if (depth == 2 && "shortcut".equals(tag)) {
                current = declaredShortcut(res, attrs, activity);
                intents.clear();
                categories = null;
            } else if (depth == 3 && current != null && "intent".equals(tag)) {
                intents.add(Intent.parseIntent(res, xml, attrs));
            } else if (depth == 3 && current != null && "categories".equals(tag)) {
                TypedArray a = res.obtainAttributes(attrs, CATEGORIES);
                String name = a.getString(0);
                a.recycle();
                if (name != null) (categories = categories == null ? new ArraySet<>() : categories).add(name);
            }
        }
    }

    private ShortcutInfo declaredShortcut(Resources res, AttributeSet attrs, ComponentName activity) {
        TypedArray a = res.obtainAttributes(attrs, SHORTCUT);
        try {
            // The labels must be resources, the id plain text (ShortcutParser).
            String id = a.getString(ID);
            boolean enabled = a.getBoolean(ENABLED, true);
            int icon = a.getResourceId(ICON, 0);
            int title = a.getResourceId(SHORT_LABEL, 0);
            int text = a.getResourceId(LONG_LABEL, 0);
            int disabled = a.getResourceId(DISABLED_MESSAGE, 0);
            if (id == null || id.isEmpty() || title == 0) {
                NativeLog.w(TAG, "a declared shortcut with no id or short label: left out");
                return null;
            }
            int flags = ShortcutInfo.FLAG_IMMUTABLE | (icon != 0 ? ShortcutInfo.FLAG_HAS_ICON_RES : 0)
                    | (enabled ? ShortcutInfo.FLAG_MANIFEST : ShortcutInfo.FLAG_DISABLED | ShortcutInfo.FLAG_MANIFEST);
            return new ShortcutInfo(android.os.UserHandle.myUserId(), id, packageName, activity, null, null, title,
                    null, null, text, null, null, disabled, null, null, null, 0, null, System.currentTimeMillis(),
                    flags, icon, null, null, null, enabled ? ShortcutInfo.DISABLED_REASON_NOT_DISABLED
                    : ShortcutInfo.DISABLED_REASON_BY_APP, null, null, null, null);
        } finally {
            a.recycle();
        }
    }

    // ---- opened from Windows ----------------------------------------------------------------------

    static boolean isShortcutUrl(String url) { return url != null && url.startsWith(SCHEME); }

    /** What LauncherApps.startShortcut starts: the shortcut's intents, the last on top. Empty for one that is
     *  gone or disabled. */
    static List<Intent> intentsFor(String url, String packageName, PackageManager pm) {
        ShortcutStore store = of(packageName, pm);
        ShortcutInfo s = store.find(android.net.Uri.decode(url.substring(SCHEME.length())));
        List<Intent> out = new ArrayList<>();
        if (s == null || !s.isEnabled() || s.getIntents() == null) {
            NativeLog.w(TAG, "a shortcut opened from Windows is " + (s == null ? "not there any more" : "disabled"));
            return out;
        }
        for (Intent i : s.getIntents()) {
            Intent in = new Intent(i);
            if (in.getComponent() == null) {
                ResolveInfo r = pm.resolveActivity(in.setPackage(packageName), PackageManager.MATCH_DEFAULT_ONLY);
                if (r == null || r.activityInfo == null) continue;
                in.setComponent(new ComponentName(r.activityInfo.packageName, r.activityInfo.name));
            }
            out.add(in);
        }
        if (!out.isEmpty()) out.get(0).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        return out;
    }

    // ---- shown by Windows ---------------------------------------------------------------------------

    /** The icon a shortcut just published with, drawn while its bitmap is at hand; its .ico's name, or null. */
    public String drawIcon(android.content.Context context, Icon icon) {
        if (dir == null || icon == null) return null;
        try {
            return write(icon.loadDrawable(context));
        } catch (Exception e) {
            NativeLog.w(TAG, "a shortcut's icon could not be drawn: " + e);
            return null;
        }
    }

    /** Gives Windows the list a launcher would show: declared ones first, then by rank (ShortcutManager's
     *  documentation), those of the main activity's. The jump list shows as many as it has room for. */
    public void publish(android.content.Context context) {
        if (dir == null || !HostAppSupport.windowsHost()) return;
        List<String> urls = new ArrayList<>(), labels = new ArrayList<>(), icons = new ArrayList<>();
        Set<String> used = new HashSet<>();
        synchronized (this) {
            List<ShortcutInfo> shown = new ArrayList<>();
            for (ShortcutInfo s : all()) {
                if (!s.isEnabled() || !(s.isDynamic() || s.isDeclaredInManifest())) continue;
                if (s.isExcludedFromSurfaces(ShortcutInfo.SURFACE_LAUNCHER)) continue;
                shown.add(s.clone(0));
            }
            shown.sort(Comparator.comparing((ShortcutInfo s) -> !s.isDeclaredInManifest())
                    .thenComparingInt(ShortcutInfo::getRank));
            for (ShortcutInfo s : all()) if (s.getBitmapPath() != null) used.add(s.getBitmapPath());
            Resources res = context.getResources();
            for (ShortcutInfo s : shown) {
                s.resolveResourceStrings(res);
                CharSequence label = s.getLabel();
                if (label == null || label.length() == 0) continue;
                String icon = s.getBitmapPath();
                if (icon == null && s.hasIconResource()) {
                    icon = drawIcon(context, Icon.createWithResource(packageName, s.getIconResourceId()));
                    if (icon != null) used.add(icon);
                }
                urls.add(SCHEME + android.net.Uri.encode(s.getId()));
                labels.add(label.toString());
                icons.add(icon == null ? "" : new File(iconDir(), icon).getPath());
            }
        }
        nativePublish(urls.toArray(new String[0]), labels.toArray(new String[0]), icons.toArray(new String[0]));
        File[] old = iconDir().listFiles((d, n) -> n.endsWith(".ico") && !used.contains(n));
        if (old != null) for (File f : old) f.delete();
    }

    private File iconDir() { return new File(dir, "shortcuts"); }

    private String write(Drawable d) throws Exception {
        if (d == null) return null;
        int[] sizes = {16, 24, 32, 48};   // the shell's small and large icon at 100% to 200%
        ByteBuffer b = ByteBuffer.allocate(64 * 1024).order(ByteOrder.LITTLE_ENDIAN);
        b.putShort((short) 0).putShort((short) 1).putShort((short) sizes.length);
        int at = 6 + 16 * sizes.length;
        for (int n : sizes) {
            int mask = (n + 31) / 32 * 4 * n, bytes = 40 + n * n * 4 + mask;
            b.put((byte) n).put((byte) n).putShort((short) 0).putShort((short) 1).putShort((short) 32);
            b.putInt(bytes).putInt(at);
            at += bytes;
        }
        for (int n : sizes) {
            Bitmap bitmap = Bitmap.createBitmap(n, n, Bitmap.Config.ARGB_8888);
            d.setBounds(0, 0, n, n);
            d.draw(new Canvas(bitmap));
            int[] px = new int[n * n];
            bitmap.getPixels(px, 0, n, 0, 0, n, n);
            bitmap.recycle();
            // BITMAPINFOHEADER, twice the height for the mask after the picture; rows bottom up.
            b.putInt(40).putInt(n).putInt(2 * n).putShort((short) 1).putShort((short) 32);
            for (int i = 0; i < 6; i++) b.putInt(0);
            for (int y = n - 1; y >= 0; y--) for (int x = 0; x < n; x++) b.putInt(px[y * n + x]);
            b.position(b.position() + (n + 31) / 32 * 4 * n);
        }
        byte[] ico = java.util.Arrays.copyOf(b.array(), b.position());
        byte[] sum = java.security.MessageDigest.getInstance("SHA-256").digest(ico);
        String name = java.util.HexFormat.of().formatHex(sum, 0, 8) + ".ico";
        iconDir().mkdirs();
        File f = new File(iconDir(), name);
        if (!f.isFile()) Files.write(f.toPath(), ico);
        return name;
    }

    /** The app's jump list: each entry's link, label and .ico ("" for the app's own). None takes the list away. */
    private static native void nativePublish(String[] urls, String[] labels, String[] icons);
}

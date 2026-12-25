// ManifestCompare.java -- every APK given read twice, by Win.apk's own manifest reader
// (com.macapk.loader.Manifest) and by AOSP 14's parser (ParsingPackageUtils, lib/aosp-app.jar's), and
// the two compared field by field: the package, each component's exported, enabled, permission,
// process and intent filters, an activity's launch mode, orientation, configChanges, soft input
// mode, task affinity, parent and alias target, a provider's authority and permissions, the
// permissions used, the permissions and permission groups declared. docs/research/core-compat.md, section 6; run.sh beside this file runs it.
//
//   ManifestCompare <app.apk>...        -Dwinapk.test.host=<libplainjvm_host.so>
//
// Prints a DIFF line per field that differs, an APP line per app, an APPINFO-DIFF line per field of
// the application's record that differs between the two (appRecord() below), an COMPONENT-DIFF line
// per field of an activity's, receiver's, service's or provider's (componentRecords() below), a REGISTRY line per
// answer of the permission registry (registry() below) and a SUMMARY at the end, where
// representation is set aside: AOSP gives every package android.app.AppDetailsActivity, resolves
// an absent task affinity to the package name, Win.apk's
// reader says "" for no application class and keeps a <data> value given as a resource as the
// reference. Informational: exit 0 unless nothing could be read.
import java.io.File; import java.util.*;
import com.android.server.pm.pkg.parsing.ParsingPackageUtils;
import com.android.server.pm.parsing.pkg.ParsedPackage;
import com.android.server.pm.pkg.component.*;
import android.content.pm.parsing.result.*;
import com.macapk.loader.Manifest;
public class ManifestCompare {
    static Map<String,String> a = new TreeMap<>(), o = new TreeMap<>();
    static String filt(List<ParsedIntentInfo> l){ List<String> s=new ArrayList<>(); for(ParsedIntentInfo i:l){ TreeSet<String> t=new TreeSet<>(); var f=i.getIntentFilter(); for(int k=0;k<f.countActions();k++) t.add(f.getAction(k)); for(int k=0;k<f.countCategories();k++) t.add("c:"+f.getCategory(k)); for(int k=0;k<f.countDataSchemes();k++) t.add("s:"+f.getDataScheme(k)); s.add(t+"p"+f.getPriority()); } Collections.sort(s); return s.toString(); }
    static String filtO(List<Manifest.IntentFilterEntry> l){ List<String> s=new ArrayList<>(); for(var f:l){ TreeSet<String> t=new TreeSet<>(f.actions); for(String c:f.categories) t.add("c:"+c); for(String c:f.schemes) t.add("s:"+c); s.add(t+"p"+f.priority); } Collections.sort(s); return s.toString(); }
    public static void main(String[] args) throws Throwable {
        String host = System.getProperty("winapk.test.host");   // the host's log native, on a plain JVM
        if (host != null) System.load(new File(host).getAbsolutePath());
        // The framework's resources, as AospRes loads them for an app.
        java.lang.reflect.Method ins = Class.forName("com.winapk.aospres.AospRes").getDeclaredMethod("installSystemAssets"); ins.setAccessible(true); ins.invoke(null);
        int apps = 0, failed = 0, fields = 0, same = 0, real = 0; Map<String,Integer> byField = new TreeMap<>();
        for (String f : args) { a.clear(); o.clear(); String app=new File(f).getName();
            try {
                ParseResult<ParsedPackage> r = ParsingPackageUtils.parseDefault(ParseTypeImpl.forParsingWithoutPlatformCompat(), new File(f), 0, new ArrayList<>(), false);
                if (r.isError()) { System.out.println("AOSP-ERROR\t"+app+"\t"+r.getErrorCode()+" "+r.getErrorMessage()); failed++; continue; }
                ParsedPackage p = r.getResult();
                a.put("package",p.getPackageName()); a.put("versionCode",""+p.getLongVersionCode()); a.put("minSdk",""+p.getMinSdkVersion()); a.put("targetSdk",""+p.getTargetSdkVersion());
                a.put("applicationClass",""+p.getApplicationClassName()); a.put("appComponentFactory",""+p.getAppComponentFactory()); a.put("sharedUserId",""+p.getSharedUserId());
                a.put("usesPermissions",new TreeSet<>(p.getRequestedPermissions()).toString());
                for(ParsedPermission x: p.getPermissions()){ String k="declares "+x.getName()+" "; a.put(k+"permission","group="+x.getGroup()+" level="+x.getProtectionLevel()+" flags="+x.getFlags()+" label="+x.getLabelRes()+" description="+x.getDescriptionRes()+" background="+x.getBackgroundPermission()+" tree="+x.isTree()); }
                for(ParsedPermissionGroup x: p.getPermissionGroups()){ a.put("declares "+x.getName()+" permissionGroup","priority="+x.getPriority()+" flags="+x.getFlags()+" label="+x.getLabelRes()+" description="+x.getDescriptionRes()); }
                for(ParsedActivity x: p.getActivities()) act("activity",x);
                for(ParsedActivity x: p.getReceivers()) act("receiver",x);
                for(ParsedService x: p.getServices()){ String k="service "+x.getName()+" "; a.put(k+"exported",""+x.isExported()); a.put(k+"enabled",""+x.isEnabled()); a.put(k+"permission",""+x.getPermission()); a.put(k+"isolated",""+((x.getFlags()&android.content.pm.ServiceInfo.FLAG_ISOLATED_PROCESS)!=0)); a.put(k+"filters",filt(x.getIntents())); a.put(k+"process",""+x.getProcessName()); }
                for(ParsedProvider x: p.getProviders()){ String k="provider "+x.getName()+" "; a.put(k+"authority",""+x.getAuthority()); a.put(k+"exported",""+x.isExported()); a.put(k+"enabled",""+x.isEnabled()); a.put(k+"grantUri",""+x.isGrantUriPermissions()); a.put(k+"readPermission",""+x.getReadPermission()); a.put(k+"writePermission",""+x.getWritePermission()); a.put(k+"multiprocess",""+x.isMultiProcess()); a.put(k+"initOrder",""+x.getInitOrder()); a.put(k+"process",""+x.getProcessName()); }
            } catch (Throwable t) { System.out.println("AOSP-THROW\t"+app+"\t"+t); t.printStackTrace(System.out); failed++; continue; }
            try {
                Manifest m = Manifest.parseApk(f);
                o.put("package",m.packageName); o.put("versionCode",""+m.versionCode); o.put("minSdk",""+m.minSdk); o.put("targetSdk",""+m.targetSdk);
                o.put("applicationClass",""+m.applicationClass); o.put("appComponentFactory",""+m.appComponentFactory); o.put("sharedUserId",""+m.sharedUserId);
                TreeSet<String> up=new TreeSet<>(); for(var u:m.usesPermissions) up.add(u.name); o.put("usesPermissions",up.toString());
                Set<String> defined=new HashSet<>(); for(var x: m.definedPermissionInfos(0)) defined.add(x.name);
                for(var x: m.permissionInfos(0)){ String k="declares "+x.name+" "; o.put(k+"permission","group="+x.group+" level="+x.protectionLevel+" flags="+x.flags+" label="+x.labelRes+" description="+x.descriptionRes+" background="+x.backgroundPermission+" tree="+!defined.contains(x.name)); }
                for(var x: m.permissionGroupInfos(0)){ o.put("declares "+x.name+" permissionGroup","priority="+x.priority+" flags="+x.flags+" label="+x.labelRes+" description="+x.descriptionRes); }
                for(var x: m.activities.values()) actO("activity",x,m);
                for(var x: m.receivers.values()) actO("receiver",x,m);
                for(var x: m.services.values()){ String k="service "+x.name+" "; o.put(k+"exported",""+x.exported); o.put(k+"enabled",""+x.enabled); o.put(k+"permission",""+x.permission); o.put(k+"isolated",""+x.isolatedProcess); o.put(k+"filters",filtO(x.filters)); o.put(k+"process",""+m.processNameOf(x.name)); }
                for(var x: m.providers){ String k="provider "+x.name+" "; o.put(k+"authority",""+x.authorities); o.put(k+"exported",""+x.exported); o.put(k+"enabled",""+x.enabled); o.put(k+"grantUri",""+x.grantUriPermissions); o.put(k+"readPermission",""+x.readPermission); o.put(k+"writePermission",""+x.writePermission); o.put(k+"multiprocess",""+x.multiprocess); o.put(k+"initOrder",""+x.initOrder); o.put(k+"process",""+m.processNameOf(x.name)); }
            } catch (Throwable t) { System.out.println("OWN-THROW\t"+app+"\t"+t); t.printStackTrace(System.out); failed++; continue; }
            TreeSet<String> keys=new TreeSet<>(a.keySet()); keys.addAll(o.keySet()); int sameHere=0; String pkg=a.get("package");
            for(String k: keys){ String x=a.get(k), y=o.get(k);
                if(Objects.equals(x,y)){ sameHere++; continue; }
                System.out.println("DIFF\t"+app+"\t"+k+"\taosp="+x+"\town="+y);
                if(representation(k,x,y,pkg)) continue;
                String[] w=k.split(" "); byField.merge(w.length>1? w[0]+"."+w[w.length-1] : k, 1, Integer::sum); real++; }
            System.out.println("APP\t"+app+"\tfields="+keys.size()+"\tsame="+sameHere);
            appRecord(f, app); componentRecords(f, app);
            apps++; fields+=keys.size(); same+=sameHere;
        }
        registry(args.length>0? args[0] : null);
        System.out.println("SUMMARY\tapps="+apps+"\tnot read="+failed+"\tfields="+fields+"\tsame="+same+"\tdiffer beyond representation="+real);
        for(var e: byField.entrySet()) System.out.println("SUMMARY-FIELD\t"+e.getKey()+"\t"+e.getValue());
        System.out.println("SUMMARY-APPINFO\trecords="+records+"\tfields that differ="+recordDiffs+"\t"+recordFields);
        System.out.println("SUMMARY-COMPONENTS\trecords="+componentRecords+"\tfields that differ="+componentDiffs+"\t"+componentFields);
        if(apps==0) System.exit(1);
    }
    static int records, recordDiffs; static Map<String,Integer> recordFields = new TreeMap<>();
    /** The application's record of a package manager, getApplicationInfo with GET_META_DATA, made by
     *  AOSP's PackageInfoUtils from its parse, against the one filled from Win.apk's reading, which
     *  an app whose file AOSP's parser does not read still gets (the manifest's `aosp` taken away,
     *  here only): an APPINFO-DIFF line per field that differs. */
    static void appRecord(String apk, String app) {
        try {
            Manifest m = Manifest.parseApk(apk);
            Map<String,String> first = record(apk, m, false), second = record(apk, m, true);
            records++;
            for (String k : first.keySet()) { String x = first.get(k), y = second.get(k);
                if (Objects.equals(x, y)) continue;
                System.out.println("APPINFO-DIFF\t"+app+"\t"+k+"\taosp="+x+"\town="+y); recordDiffs++; recordFields.merge(k, 1, Integer::sum); }
        } catch (Throwable t) { System.out.println("APPINFO-THROW\t"+app+"\t"+t); t.printStackTrace(System.out); }
    }
    static int componentRecords, componentDiffs; static Map<String,Integer> componentFields = new TreeMap<>();
    /** The same of every activity's, receiver's, service's and provider's record in getPackageInfo: an COMPONENT-DIFF line per
     *  field that differs. */
    static void componentRecords(String apk, String app) {
        try {
            Manifest m = Manifest.parseApk(apk);
            Map<String,Map<String,String>> first = components(apk, m, false), second = components(apk, m, true);
            if (!first.keySet().equals(second.keySet())) System.out.println("COMPONENT-DIFF\t"+app+"\tthe components\taosp="+first.keySet()+"\town="+second.keySet());
            for (String c : first.keySet()) { var x = first.get(c); var y = second.get(c); if (y == null) continue; componentRecords++;
                for (String k : x.keySet()) if (!Objects.equals(x.get(k), y.get(k))) {
                    System.out.println("COMPONENT-DIFF\t"+app+"\t"+c+"\t"+k+"\taosp="+x.get(k)+"\town="+y.get(k)); componentDiffs++; componentFields.merge(k, 1, Integer::sum); } }
        } catch (Throwable t) { System.out.println("COMPONENT-THROW\t"+app+"\t"+t); t.printStackTrace(System.out); }
    }
    static Map<String,Map<String,String>> components(String apk, Manifest m, boolean own) throws Throwable {
        var pi = packageManager(apk, m, own).getPackageInfo(m.packageName, android.content.pm.PackageManager.GET_ACTIVITIES
            | android.content.pm.PackageManager.GET_RECEIVERS | android.content.pm.PackageManager.GET_SERVICES | android.content.pm.PackageManager.GET_PROVIDERS
            | android.content.pm.PackageManager.GET_URI_PERMISSION_PATTERNS | android.content.pm.PackageManager.GET_META_DATA | android.content.pm.PackageManager.MATCH_DISABLED_COMPONENTS);
        Map<String,Map<String,String>> all = new TreeMap<>(); List<android.content.pm.ComponentInfo> l = new ArrayList<>();
        if (pi.activities != null) l.addAll(Arrays.asList(pi.activities));
        if (pi.receivers != null) l.addAll(Arrays.asList(pi.receivers));
        if (pi.services != null) l.addAll(Arrays.asList(pi.services));
        if (pi.providers != null) l.addAll(Arrays.asList(pi.providers));
        for (var ai : l) { Map<String,String> r = new TreeMap<>();
            for (var f : ai.getClass().getFields()) { if (java.lang.reflect.Modifier.isStatic(f.getModifiers()) || f.getName().equals("applicationInfo") || f.getName().equals("metaData")) continue; r.put(f.getName(), text(f.get(ai))); }
            r.put("metaData", bundle(ai.metaData)); r.put("application", ""+(ai.applicationInfo == null ? null : ai.applicationInfo.packageName));
            all.put(ai.getClass().getSimpleName()+" "+ai.name, r); }
        return all;
    }
    static String text(Object v) { if (!(v instanceof Object[])) return ""+v; List<String> l = new ArrayList<>(); for (Object o : (Object[]) v) l.add(o instanceof android.content.pm.PathPermission p ? p+" "+p.getReadPermission()+" "+p.getWritePermission() : ""+o); return l.toString(); }
    static String bundle(android.os.Bundle b) { if (b == null) return "null"; TreeMap<String,String> md = new TreeMap<>(); for (String k : b.keySet()) { Object v = b.get(k); md.put(k, v == null ? "null" : v.getClass().getSimpleName()+":"+v); } return md.toString(); }
    /** A package manager of the app; `own`, one whose manifest has no AOSP parse. */
    static com.macapk.loader.MacApkPackageManager packageManager(String apk, Manifest m, boolean own) throws Throwable {
        var pm = new com.macapk.loader.MacApkPackageManager(m.packageName, apk, null, null, m.applicationMetaData, m.services, new LinkedHashMap<>());
        pm.macapkSetVersionInfo(m.minSdk, m.targetSdk, null, 0); pm.macapkSetApplicationMetaTypes(m.applicationMetaDataTypes);   // as Boot tells it
        if (own) {
            var its = com.macapk.loader.MacApkPackageManager.class.getDeclaredMethod("manifest"); its.setAccessible(true);
            var fa = Manifest.class.getDeclaredField("aosp"); fa.setAccessible(true); fa.set(its.invoke(pm), null);
        }
        return pm;
    }
    static Map<String,String> record(String apk, Manifest m, boolean own) throws Throwable {
        var ai = packageManager(apk, m, own).getApplicationInfo(m.packageName, android.content.pm.PackageManager.GET_META_DATA);
        Map<String,String> r = new TreeMap<>();
        r.put("className",""+ai.className); r.put("processName",""+ai.processName); r.put("taskAffinity",""+ai.taskAffinity); r.put("permission",""+ai.permission);
        r.put("theme",""+ai.theme); r.put("icon",""+ai.icon); r.put("labelRes",""+ai.labelRes); r.put("nonLocalizedLabel",""+ai.nonLocalizedLabel); r.put("descriptionRes",""+ai.descriptionRes);
        r.put("flags",Integer.toHexString(ai.flags)); r.put("enabled",""+ai.enabled); r.put("minSdkVersion",""+ai.minSdkVersion); r.put("targetSdkVersion",""+ai.targetSdkVersion);
        r.put("backupAgentName",""+ai.backupAgentName); r.put("manageSpaceActivityName",""+ai.manageSpaceActivityName); r.put("appComponentFactory",""+ai.appComponentFactory);
        r.put("networkSecurityConfigRes",""+ai.networkSecurityConfigRes); r.put("uid",""+ai.uid); r.put("sourceDir",""+ai.sourceDir); r.put("dataDir",""+ai.dataDir); r.put("nativeLibraryDir",""+ai.nativeLibraryDir);
        r.put("metaData", bundle(ai.metaData));
        return r;
    }

    /** The permission registry's answers of a package manager, for the platform's permissions (the
     *  platform's manifest is framework-res-34.apk's) and for the first app's own: a REGISTRY line
     *  each, ok or what was expected. */
    static void registry(String apk) {
        try {
            Manifest m = Manifest.parseApk(apk);
            var pm = new com.macapk.loader.MacApkPackageManager(m.packageName, apk, null, null, m.applicationMetaData, m.services, new LinkedHashMap<>());
            var camera = pm.getPermissionInfo("android.permission.CAMERA", 0);
            check("platform permission", camera.packageName+" "+camera.getProtection()+" "+camera.group+" installed="+((camera.flags&android.content.pm.PermissionInfo.FLAG_INSTALLED)!=0),
                    "android 1 android.permission-group.UNDEFINED installed=true");
            var net = pm.getPermissionInfo("android.permission.INTERNET", 0);
            check("normal permission", net.packageName+" "+net.getProtection()+" instant="+((net.getProtectionFlags()&android.content.pm.PermissionInfo.PROTECTION_FLAG_INSTANT)!=0), "android 0 instant=true");
            var group = pm.getPermissionGroupInfo("android.permission-group.CAMERA", 0);
            check("platform group", group.packageName, "android");
            check("all groups", ""+(pm.getAllPermissionGroups(0).size()>=15), "true");
            // Informational: AOSP's parser refuses the platform's own file while the API level presented
            // is below its minSdkVersion, and the records then carry no label.
            System.out.println("REGISTRY\tinfo\tplatform labels\tpermission="+(camera.labelRes!=0)+" group="+(group.labelRes!=0));
            String unknown; try { pm.getPermissionInfo("no.such.PERMISSION", 0); unknown="found"; } catch (android.content.pm.PackageManager.NameNotFoundException e) { unknown="not found"; }
            check("unknown permission", unknown, "not found");
            try { pm.queryPermissionsByGroup("no.such.GROUP", 0); unknown="found"; } catch (android.content.pm.PackageManager.NameNotFoundException e) { unknown="not found"; }
            check("unknown group", unknown, "not found");
            check("undefined group's permissions", ""+(pm.queryPermissionsByGroup("android.permission-group.UNDEFINED", 0).size()>=30), "true");
            for (var own : m.definedPermissionInfos(0)) {
                if (pm.getPermissionInfo("android.permission.CAMERA", 0).name.equals(own.name)) continue;
                var got = pm.getPermissionInfo(own.name, 0);
                boolean platform = "android".equals(got.packageName);
                check("own permission "+own.name, got.packageName+" "+got.protectionLevel, platform ? "android "+got.protectionLevel : m.packageName+" "+own.protectionLevel);
                break;
            }
        } catch (Throwable t) { System.out.println("REGISTRY\tTHROW\t"+t); t.printStackTrace(System.out); }
    }
    static void check(String what, String got, String want) { System.out.println("REGISTRY\t"+(got.equals(want)? "ok" : "DIFFERS")+"\t"+what+"\t"+got+(got.equals(want)? "" : "\twanted "+want)); }

    /** A difference that is how the two say the same thing (the header has the list). */
    static boolean representation(String k, String x, String y, String pkg){
        if(k.startsWith("activity android.app.AppDetailsActivity ")) return true;
        if(k.endsWith(" taskAffinity") && "null".equals(y) && Objects.equals(x,pkg)) return true;
        // A <data> value given as a resource stays a reference in Win.apk's model and is resolved where it is used.
        if(k.endsWith(" filters") && y!=null && y.contains(":@0x")) return true;
        if(k.equals("applicationClass") && "null".equals(x) && "".equals(y)) return true;
        return false;
    }
    static void act(String kind, ParsedActivity x){ String k=kind+" "+x.getName()+" "; a.put(k+"exported",""+x.isExported()); a.put(k+"enabled",""+x.isEnabled()); a.put(k+"permission",""+x.getPermission()); a.put(k+"filters",filt(x.getIntents())); a.put(k+"process",""+x.getProcessName());
        if(kind.equals("activity")){ a.put(k+"launchMode",""+x.getLaunchMode()); a.put(k+"screenOrientation",""+x.getScreenOrientation()); a.put(k+"configChanges",""+x.getConfigChanges()); a.put(k+"softInputMode",""+x.getSoftInputMode()); a.put(k+"uiOptions",""+x.getUiOptions()); a.put(k+"documentLaunchMode",""+x.getDocumentLaunchMode()); a.put(k+"taskAffinity",""+x.getTaskAffinity()); a.put(k+"parent",""+x.getParentActivityName()); a.put(k+"target",""+x.getTargetActivity()); a.put(k+"directBootAware",""+x.isDirectBootAware()); } }
    static void actO(String kind, Manifest.ActivityEntry x, Manifest m){ String k=kind+" "+x.name+" "; o.put(k+"exported",""+x.exported); o.put(k+"enabled",""+x.enabled); o.put(k+"permission",""+x.permission); o.put(k+"filters",filtO(x.filters)); o.put(k+"process",""+m.processNameOf(x.name));
        if(kind.equals("activity")){ o.put(k+"launchMode",""+x.launchMode); o.put(k+"screenOrientation",""+x.screenOrientation); o.put(k+"configChanges",""+x.configChanges); o.put(k+"softInputMode",""+x.softInputMode); o.put(k+"uiOptions",""+x.uiOptions); o.put(k+"documentLaunchMode",""+x.documentLaunchMode); o.put(k+"taskAffinity",""+x.taskAffinity); o.put(k+"parent",""+x.parentActivityName); o.put(k+"target",""+x.targetActivity); o.put(k+"directBootAware",""+x.directBootAware); } }
}

// IPackageManager in this process ("package"), for what AOSP's ActivityThread and LoadedApk ask
// PackageManagerService directly (ActivityThread.getPackageManager(), not a Context's
// PackageManager, which stays Win.apk's MacApkPackageManager): the packages of a uid and the app's own
// ApplicationInfo. Methods with no answer here return their type's zero
// (com.winapk.aospapp.gen.IPackageManagerImpl logs each once).
package com.winapk.aospapp;

import android.content.pm.ApplicationInfo;
import android.os.Process;

public final class PackageService {
    private final AospApp app;

    PackageService(AospApp app) { this.app = app; }

    /** The packages of a uid as a Context's PackageManager answers them (PackageManager.getPackagesForUid):
     *  with Google services on, every package the uid table has at it, a shared uid's and another app's
     *  too; else the app's uid has the app's package. */
    public String[] getPackagesForUid(int uid) {
        if (com.macapk.loader.AppUids.enabled()) {
            String[] known = com.macapk.loader.AppUids.packagesFor(uid);
            if (known != null) return known;
        }
        return uid == Process.myUid() || uid == app.info.uid ? new String[] {app.info.packageName} : null;
    }

    public ApplicationInfo getApplicationInfo(String packageName, long flags, int userId) {
        return app.info.packageName.equals(packageName) ? new ApplicationInfo(app.info) : null;
    }
}

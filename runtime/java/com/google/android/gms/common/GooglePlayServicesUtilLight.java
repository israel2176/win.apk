// com.google.android.gms.common.GooglePlayServicesUtilLight -- whether Google Play services are there, for
// an app that names this class and bundles no play-services-basement of its own.
//
// An app that bundles it gets its own copy, as the rest of the GMS family does (AppClassLoader,
// GMS_CHILD_FIRST_PREFIXES) and as on a phone, whose platform has no such class. That copy asks
// PackageManager for com.android.vending and com.google.android.gms and compares their certificates with
// the ones it carries; MacApkPackageManager answers both, with Google services on or off, with Google's
// certificate (com.macapk.gms.GoogleGmsCertificate), so it reaches SUCCESS by itself (issue #384).
package com.google.android.gms.common;

import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.res.Resources;

import com.macapk.loader.PlayServices;

import java.util.concurrent.atomic.AtomicBoolean;

public class GooglePlayServicesUtilLight {
    public static final String GOOGLE_PLAY_SERVICES_PACKAGE      = "com.google.android.gms";
    public static final String GOOGLE_PLAY_STORE_PACKAGE         = "com.android.vending";
    public static final String GOOGLE_PLAY_GAMES_PACKAGE         = "com.google.android.play.games";
    public static final String GOOGLE_SERVICES_FRAMEWORK_PACKAGE = "com.google.android.gsf";

    public static final int GOOGLE_PLAY_SERVICES_VERSION_CODE = PlayServices.VERSION_CODE;

    // Package-private in basement.
    public static final int GMS_AVAILABILITY_NOTIFICATION_ID  = 10436;
    public static final int GMS_GENERAL_ERROR_NOTIFICATION_ID = 10437;

    public static final AtomicBoolean sCanceledAvailabilityNotification = new AtomicBoolean();

    // GMS internals write these directly.
    public static boolean zza;
    public static boolean zzb;

    public GooglePlayServicesUtilLight() {}

    /** THE answer. See PlayServices.availability() for what it means and why. */
    public static int isGooglePlayServicesAvailable(Context context) {
        return PlayServices.availability();
    }

    /**
     * minApkVersion is deliberately IGNORED. Our provider is in-process and
     * always current, so there is no "installed services are out of date" state
     * to report; comparing against our own constant would hand
     * SERVICE_VERSION_UPDATE_REQUIRED(2) to any app built against a newer
     * basement than ours, which is a failure mode a real device would not have.
     */
    public static int isGooglePlayServicesAvailable(Context context, int minApkVersion) {
        return PlayServices.availability();
    }

    // Must stay false: the caller remaps a true here into SERVICE_UPDATING(18),
    // i.e. "ask the user to wait", which would be a lie about a transient state.
    public static boolean isPlayServicesPossiblyUpdating(Context context, int errorCode) { return false; }
    public static boolean isPlayStorePossiblyUpdating(Context context, int errorCode)    { return false; }
    public static boolean isUninstalledAppPossiblyUpdating(Context context, String pkg)  { return false; }
    public static boolean zza(Context context, String pkg)                               { return false; }

    public static int getApkVersion(Context context)    { return PlayServices.VERSION_CODE; }
    public static int getClientVersion(Context context) { return PlayServices.VERSION_CODE; }

    public static String getErrorString(int errorCode) {
        switch (errorCode) {
            case ConnectionResult.SUCCESS:         return "SUCCESS";
            case ConnectionResult.SERVICE_MISSING: return "SERVICE_MISSING";
            default:                               return "ConnectionResult: " + errorCode;
        }
    }

    /** SERVICE_MISSING is nominally user-resolvable on a real device (install
     *  Play Services from the Store). There is no Store here to resolve against
     *  and getGooglePlayServicesAvailabilityRecoveryIntent returns null, so
     *  offering a resolution that cannot resolve is worse than letting the app
     *  take its degrade path. */
    public static boolean isUserRecoverableError(int errorCode) { return false; }

    public static void cancelAvailabilityErrorNotifications(Context context) {}
    public static void enableUsingApkIndependentContext() {}

    /** Throws only when the device reports unavailable, which under the default
     *  stance it does not. NB: the thrown types are OUR classes, so an app that
     *  catches its OWN copy would not match -- harmless while availability()
     *  returns SUCCESS, and the reason this method is not a verdict path. */
    public static void ensurePlayServicesAvailable(Context context, int minApkVersion)
            throws GooglePlayServicesRepairableException, GooglePlayServicesNotAvailableException {
        int result = PlayServices.availability();
        if (result != ConnectionResult.SUCCESS) {
            throw new GooglePlayServicesNotAvailableException(result);
        }
    }

    public static PendingIntent getErrorPendingIntent(int errorCode, Context context, int requestCode) {
        return null;
    }

    public static Intent getGooglePlayServicesAvailabilityRecoveryIntent(int errorCode) { return null; }

    // Play services' own: createPackageContext("com.google.android.gms",
    // INCLUDE_CODE | IGNORE_SECURITY), null only when the package is missing. This
    // answered null while availability() says SUCCESS, and a Maps client that falls
    // back to it threw in Application.onCreate (Moovit: a blank window).
    public static Context getRemoteContext(Context context) {
        try {
            return context.createPackageContext("com.google.android.gms",
                    Context.CONTEXT_INCLUDE_CODE | Context.CONTEXT_IGNORE_SECURITY);
        } catch (Exception e) {
            return null;
        }
    }
    public static Resources getRemoteResource(Context context) {
        Context c = getRemoteContext(context);
        return c == null ? null : c.getResources();
    }

    public static boolean honorsDebugCertificates(Context context)               { return false; }
    public static boolean isGooglePlayServicesUid(Context context, int uid)      { return false; }
    public static boolean isRestrictedUserProfile(Context context)               { return false; }
    public static boolean isSidewinderDevice(Context context)                    { return false; }

    /** "Does this uid own this package?" -- the real library's answer, not a
     *  constant. play-services-basement (read from Temple Run 2's own copy):
     *  GooglePlayServicesUtilLight.uidHasPackageName -> UidVerifier
     *  .uidHasPackageName -> Wrappers.packageManager(ctx).zza(uid, pkg), which
     *  is AppOpsManager.checkPackage(uid, pkg) with SecurityException mapped to
     *  false and a null app-ops service thrown as an NPE with this message. */
    public static boolean uidHasPackageName(Context context, int uid, String pkg) {
        android.app.AppOpsManager ops =
                (android.app.AppOpsManager) context.getSystemService(Context.APP_OPS_SERVICE);
        if (ops == null) {
            throw new NullPointerException("context.getSystemService(Context.APP_OPS_SERVICE) is null");
        }
        try {
            ops.checkPackage(uid, pkg);
            return true;
        } catch (SecurityException e) {
            return false;
        }
    }
}

// android.security.keystore.recovery.RecoveryController (@SystemApi, API 28): the
// recoverable keystore, keys a recovery agent (Google Play services' Folsom) syncs to
// a server, wrapped by the lock screen's secret. On a device each call goes to
// LockSettingsService, and a failure there reaches the caller as an
// InternalRecoveryServiceException. Win.apk has no recoverable keystore service, so
// every call fails that way, as on a device whose service fails; the class must exist
// because Play services loads it when its module starts and dies of the missing class.
//
// Source: frameworks/base/core/java/android/security/keystore/recovery/RecoveryController.java
package android.security.keystore.recovery;

import android.app.KeyguardManager;
import android.app.PendingIntent;
import android.content.Context;

import java.security.Key;
import java.util.List;

public class RecoveryController {
    public static final int RECOVERY_STATUS_SYNCED = 0;
    public static final int RECOVERY_STATUS_SYNC_IN_PROGRESS = 1;
    public static final int RECOVERY_STATUS_PERMANENT_FAILURE = 3;
    public static final int ERROR_SERVICE_INTERNAL_ERROR = 22;
    public static final int ERROR_NO_SNAPSHOT_PENDING = 21;
    public static final int ERROR_INSECURE_USER = 23;
    public static final int ERROR_SESSION_EXPIRED = 24;
    public static final int ERROR_BAD_CERTIFICATE_FORMAT = 25;
    public static final int ERROR_DECRYPTION_FAILED = 26;
    public static final int ERROR_INVALID_KEY_FORMAT = 27;
    public static final int ERROR_INVALID_CERTIFICATE = 28;
    public static final int ERROR_DOWNGRADE_CERTIFICATE = 29;
    public static final int ERROR_KEY_NOT_FOUND = 30;

    private RecoveryController() {}

    public static RecoveryController getInstance(Context context) {
        return new RecoveryController();
    }

    /** As AOSP: the recoverable keystore works only behind a secure lock screen. */
    public static boolean isRecoverableKeyStoreEnabled(Context context) {
        KeyguardManager keyguardManager = context.getSystemService(KeyguardManager.class);
        return keyguardManager != null && keyguardManager.isDeviceSecure();
    }

    static InternalRecoveryServiceException noService() {
        return new InternalRecoveryServiceException("Win.apk has no recoverable keystore service");
    }

    public void initRecoveryService(String rootCertificateAlias, byte[] certificateFile, byte[] signatureFile)
            throws java.security.cert.CertificateException, InternalRecoveryServiceException {
        throw noService();
    }

    public KeyChainSnapshot getKeyChainSnapshot() throws InternalRecoveryServiceException { throw noService(); }

    public void setSnapshotCreatedPendingIntent(PendingIntent intent) throws InternalRecoveryServiceException {
        throw noService();
    }

    public void setServerParams(byte[] serverParams) throws InternalRecoveryServiceException { throw noService(); }

    public List<String> getAliases() throws InternalRecoveryServiceException { throw noService(); }

    public void setRecoveryStatus(String alias, int status) throws InternalRecoveryServiceException {
        throw noService();
    }

    public int getRecoveryStatus(String alias) throws InternalRecoveryServiceException { throw noService(); }

    public void setRecoverySecretTypes(int[] secretTypes) throws InternalRecoveryServiceException {
        throw noService();
    }

    public int[] getRecoverySecretTypes() throws InternalRecoveryServiceException { throw noService(); }

    public Key generateKey(String alias) throws InternalRecoveryServiceException { throw noService(); }

    public Key generateKey(String alias, byte[] metadata) throws InternalRecoveryServiceException {
        throw noService();
    }

    public Key importKey(String alias, byte[] keyBytes) throws InternalRecoveryServiceException {
        throw noService();
    }

    public Key importKey(String alias, byte[] keyBytes, byte[] metadata) throws InternalRecoveryServiceException {
        throw noService();
    }

    public Key getKey(String alias) throws InternalRecoveryServiceException { throw noService(); }

    public void removeKey(String alias) throws InternalRecoveryServiceException { throw noService(); }

    public RecoverySession createRecoverySession() { return new RecoverySession(); }
}

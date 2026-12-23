// android.security.keystore.recovery.RecoverySession (@SystemApi, API 28): one attempt to
// recover a key chain from its server. Win.apk has no recoverable keystore service
// (RecoveryController), so starting one fails as a failing service does on a device.
//
// Source: frameworks/base/core/java/android/security/keystore/recovery/RecoverySession.java
package android.security.keystore.recovery;

import java.security.Key;
import java.security.cert.CertPath;
import java.util.List;
import java.util.Map;

public class RecoverySession implements AutoCloseable {
    RecoverySession() {}

    public byte[] start(String rootCertificateAlias, CertPath verifierCertPath, byte[] vaultParams,
            byte[] vaultChallenge, List<KeyChainProtectionParams> secrets)
            throws java.security.cert.CertificateException, InternalRecoveryServiceException {
        throw RecoveryController.noService();
    }

    public Map<String, Key> recoverKeyChainSnapshot(byte[] recoveryKeyBlob,
            List<WrappedApplicationKey> applicationKeys) throws InternalRecoveryServiceException {
        throw RecoveryController.noService();
    }

    @Override public void close() {}
}

// android.security.keystore.recovery.KeyChainSnapshot (@SystemApi, API 28): a recoverable
// key chain as the recovery agent uploads it. Only the recoverable keystore service makes
// one, and Win.apk has none (RecoveryController), so no instance ever exists; the class is
// here for the agent's code that reads one.
//
// Source: frameworks/base/core/java/android/security/keystore/recovery/KeyChainSnapshot.java
package android.security.keystore.recovery;

import android.os.Parcel;
import android.os.Parcelable;

import java.security.cert.CertPath;
import java.util.List;

public final class KeyChainSnapshot implements Parcelable {
    private int mSnapshotVersion;
    private int mMaxAttempts = 10;
    private long mCounterId = 1L;
    private byte[] mServerParams;
    private CertPath mCertPath;
    private List<KeyChainProtectionParams> mKeyChainProtectionParams;
    private List<WrappedApplicationKey> mEntryRecoveryData;
    private byte[] mEncryptedRecoveryKeyBlob;

    private KeyChainSnapshot() {}

    public int getSnapshotVersion() { return mSnapshotVersion; }
    public int getMaxAttempts() { return mMaxAttempts; }
    public long getCounterId() { return mCounterId; }
    public byte[] getServerParams() { return mServerParams; }
    public CertPath getTrustedHardwareCertPath() { return mCertPath; }
    public List<KeyChainProtectionParams> getKeyChainProtectionParams() { return mKeyChainProtectionParams; }
    public List<WrappedApplicationKey> getWrappedApplicationKeys() { return mEntryRecoveryData; }
    public byte[] getEncryptedRecoveryKeyBlob() { return mEncryptedRecoveryKeyBlob; }

    public static final Creator<KeyChainSnapshot> CREATOR = new Creator<KeyChainSnapshot>() {
        @Override public KeyChainSnapshot createFromParcel(Parcel in) {
            throw new UnsupportedOperationException("Win.apk has no recoverable keystore service");
        }
        @Override public KeyChainSnapshot[] newArray(int size) { return new KeyChainSnapshot[size]; }
    };

    @Override public void writeToParcel(Parcel out, int flags) {
        throw new UnsupportedOperationException("Win.apk has no recoverable keystore service");
    }

    @Override public int describeContents() { return 0; }
}

// android.security.keystore.recovery.KeyChainProtectionParams (@SystemApi, API 28): the
// secret (lock screen PIN, pattern or password) that protects a recoverable key chain,
// and how it is derived. A data holder.
//
// Source: frameworks/base/core/java/android/security/keystore/recovery/KeyChainProtectionParams.java
package android.security.keystore.recovery;

import android.os.Parcel;
import android.os.Parcelable;

import java.util.Arrays;

public final class KeyChainProtectionParams implements Parcelable {
    public static final int TYPE_LOCKSCREEN = 100;
    public static final int UI_FORMAT_PIN = 1;
    public static final int UI_FORMAT_PATTERN = 2;
    public static final int UI_FORMAT_PASSWORD = 3;

    private Integer mUserSecretType;
    private Integer mLockScreenUiFormat;
    private KeyDerivationParams mKeyDerivationParams;
    private byte[] mSecret;

    private KeyChainProtectionParams() {}

    public int getUserSecretType() { return mUserSecretType; }
    public int getLockScreenUiFormat() { return mLockScreenUiFormat; }
    public KeyDerivationParams getKeyDerivationParams() { return mKeyDerivationParams; }
    public byte[] getSecret() { return mSecret; }

    /** As AOSP: overwrites the secret in memory. */
    public void clearSecret() { Arrays.fill(mSecret, (byte) 0); }

    public static class Builder {
        private final KeyChainProtectionParams mInstance = new KeyChainProtectionParams();

        public Builder setUserSecretType(int userSecretType) {
            mInstance.mUserSecretType = userSecretType;
            return this;
        }

        public Builder setLockScreenUiFormat(int lockScreenUiFormat) {
            mInstance.mLockScreenUiFormat = lockScreenUiFormat;
            return this;
        }

        public Builder setKeyDerivationParams(KeyDerivationParams keyDerivationParams) {
            mInstance.mKeyDerivationParams = keyDerivationParams;
            return this;
        }

        public Builder setSecret(byte[] secret) {
            mInstance.mSecret = secret;
            return this;
        }

        /** As AOSP: the UI format and the derivation are required; the type defaults to the lock screen. */
        public KeyChainProtectionParams build() {
            if (mInstance.mUserSecretType == null) mInstance.mUserSecretType = TYPE_LOCKSCREEN;
            if (mInstance.mLockScreenUiFormat == null) throw new NullPointerException("lockScreenUiFormat");
            if (mInstance.mKeyDerivationParams == null) throw new NullPointerException("keyDerivationParams");
            if (mInstance.mSecret == null) mInstance.mSecret = new byte[0];
            return mInstance;
        }
    }

    public static final Creator<KeyChainProtectionParams> CREATOR = new Creator<KeyChainProtectionParams>() {
        @Override public KeyChainProtectionParams createFromParcel(Parcel in) {
            KeyChainProtectionParams p = new KeyChainProtectionParams();
            p.mUserSecretType = in.readInt();
            p.mLockScreenUiFormat = in.readInt();
            p.mKeyDerivationParams = KeyDerivationParams.CREATOR.createFromParcel(in);
            p.mSecret = in.createByteArray();
            return p;
        }
        @Override public KeyChainProtectionParams[] newArray(int size) { return new KeyChainProtectionParams[size]; }
    };

    @Override public void writeToParcel(Parcel out, int flags) {
        out.writeInt(mUserSecretType);
        out.writeInt(mLockScreenUiFormat);
        mKeyDerivationParams.writeToParcel(out, flags);
        out.writeByteArray(mSecret);
    }

    @Override public int describeContents() { return 0; }
}

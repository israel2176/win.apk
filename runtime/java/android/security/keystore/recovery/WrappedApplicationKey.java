// android.security.keystore.recovery.WrappedApplicationKey (@SystemApi, API 28): one
// application key of a recoverable key chain, encrypted by the recovery key. A data holder.
//
// Source: frameworks/base/core/java/android/security/keystore/recovery/WrappedApplicationKey.java
package android.security.keystore.recovery;

import android.os.Parcel;
import android.os.Parcelable;

public final class WrappedApplicationKey implements Parcelable {
    private String mAlias;
    private byte[] mEncryptedKeyMaterial;
    private byte[] mMetadata;

    private WrappedApplicationKey() {}

    public String getAlias() { return mAlias; }
    public byte[] getEncryptedKeyMaterial() { return mEncryptedKeyMaterial; }
    public byte[] getMetadata() { return mMetadata; }

    public static class Builder {
        private final WrappedApplicationKey mInstance = new WrappedApplicationKey();

        public Builder setAlias(String alias) {
            mInstance.mAlias = alias;
            return this;
        }

        public Builder setEncryptedKeyMaterial(byte[] encryptedKeyMaterial) {
            mInstance.mEncryptedKeyMaterial = encryptedKeyMaterial;
            return this;
        }

        public Builder setMetadata(byte[] metadata) {
            mInstance.mMetadata = metadata;
            return this;
        }

        public WrappedApplicationKey build() {
            if (mInstance.mAlias == null) throw new NullPointerException("alias");
            if (mInstance.mEncryptedKeyMaterial == null) throw new NullPointerException("encryptedKeyMaterial");
            return mInstance;
        }
    }

    public static final Creator<WrappedApplicationKey> CREATOR = new Creator<WrappedApplicationKey>() {
        @Override public WrappedApplicationKey createFromParcel(Parcel in) {
            WrappedApplicationKey k = new WrappedApplicationKey();
            k.mAlias = in.readString();
            k.mEncryptedKeyMaterial = in.createByteArray();
            k.mMetadata = in.createByteArray();
            return k;
        }
        @Override public WrappedApplicationKey[] newArray(int size) { return new WrappedApplicationKey[size]; }
    };

    @Override public void writeToParcel(Parcel out, int flags) {
        out.writeString(mAlias);
        out.writeByteArray(mEncryptedKeyMaterial);
        out.writeByteArray(mMetadata);
    }

    @Override public int describeContents() { return 0; }
}

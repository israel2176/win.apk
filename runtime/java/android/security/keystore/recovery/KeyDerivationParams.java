// android.security.keystore.recovery.KeyDerivationParams (@SystemApi, API 28): how the
// lock screen's secret is turned into the key that protects a key chain. A data holder.
//
// Source: frameworks/base/core/java/android/security/keystore/recovery/KeyDerivationParams.java
package android.security.keystore.recovery;

import android.os.Parcel;
import android.os.Parcelable;

public final class KeyDerivationParams implements Parcelable {
    public static final int ALGORITHM_SHA256 = 1;
    public static final int ALGORITHM_SCRYPT = 2;

    private final int mAlgorithm;
    private final byte[] mSalt;
    private final int mMemoryDifficulty;

    private KeyDerivationParams(int algorithm, byte[] salt, int memoryDifficulty) {
        if (salt == null) throw new NullPointerException("salt");
        mAlgorithm = algorithm;
        mSalt = salt;
        mMemoryDifficulty = memoryDifficulty;
    }

    public static KeyDerivationParams createSha256Params(byte[] salt) {
        return new KeyDerivationParams(ALGORITHM_SHA256, salt, -1);
    }

    public static KeyDerivationParams createScryptParams(byte[] salt, int memoryDifficulty) {
        return new KeyDerivationParams(ALGORITHM_SCRYPT, salt, memoryDifficulty);
    }

    public int getAlgorithm() { return mAlgorithm; }
    public byte[] getSalt() { return mSalt; }
    public int getMemoryDifficulty() { return mMemoryDifficulty; }

    public static final Creator<KeyDerivationParams> CREATOR = new Creator<KeyDerivationParams>() {
        @Override public KeyDerivationParams createFromParcel(Parcel in) {
            int algorithm = in.readInt();
            byte[] salt = in.createByteArray();
            return new KeyDerivationParams(algorithm, salt, in.readInt());
        }
        @Override public KeyDerivationParams[] newArray(int size) { return new KeyDerivationParams[size]; }
    };

    @Override public void writeToParcel(Parcel out, int flags) {
        out.writeInt(mAlgorithm);
        out.writeByteArray(mSalt);
        out.writeInt(mMemoryDifficulty);
    }

    @Override public int describeContents() { return 0; }
}

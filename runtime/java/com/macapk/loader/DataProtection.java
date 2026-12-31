// com.macapk.loader.DataProtection -- secrets at rest sealed for the Windows user
// (windows/host/data_protection.h: DPAPI, current user, Win.apk's entropy), as the
// launcher seals the app-ops signing key.
//
// Used for the files that hold the Google account's master token and its tokens:
// com.macapk.gms.GmsStore's gms\tokens.dat and the system broker's accounts table
// (com.macapk.accounts.AccountStore.sealedAt). Those have their own pair, sealAccount and
// unsealAccount, which the host answers only in a process that owns the account
// (accountOwner(): decided by the host from how the process was started, the launcher's
// `--gms` verbs and the system broker; nothing in Java makes a process one). An app's
// process seals what is its own (its saved task, its shortcuts) with seal and unseal,
// which do not open the account's files.
//
// What sealing does not do: stop code running as the same Windows user. Every app runs
// with the user's rights and its native code is not confined, so in principle it can open
// what this seals. Sealing keeps the token out of plain files, backups and a copy of the
// data folder taken to another account or PC; keeping it from the apps is the work of who
// reads it (docs/ARCHITECTURE.md, "Google services").
package com.macapk.loader;

import java.io.IOException;

public final class DataProtection {
    private DataProtection() {}

    /** How the bytes are sealed: DPAPI on Windows; a test's own stand-in on a plain JVM. */
    public interface Codec {
        byte[] seal(byte[] plain) throws IOException;
        byte[] unseal(byte[] sealed) throws IOException;
    }

    private static volatile Codec sCodec;

    /** A plain JVM's test has no DPAPI: it seals with this instead. Null goes back to DPAPI. */
    public static void setCodecForTest(Codec c) { sCodec = c; }

    /** `plain` sealed for this Windows user. Throws when it cannot be: the caller then
     *  writes nothing (a secret is never written in the clear instead). */
    public static byte[] seal(byte[] plain) throws IOException {
        Codec c = sCodec;
        if (c != null) return c.seal(plain);
        byte[] out;
        try {
            out = nativeSeal(plain);
        } catch (UnsatisfiedLinkError e) {
            throw new IOException("no data protection in this process (" + e.getMessage() + ")");
        }
        if (out == null) throw new IOException("Windows refused to protect the data");
        return out;
    }

    /** A blob {@link #seal} made, opened. Throws when it is not one, was changed, or
     *  belongs to another Windows user or PC. */
    public static byte[] unseal(byte[] sealed) throws IOException {
        Codec c = sCodec;
        if (c != null) return c.unseal(sealed);
        byte[] out;
        try {
            out = nativeUnseal(sealed);
        } catch (UnsatisfiedLinkError e) {
            throw new IOException("no data protection in this process (" + e.getMessage() + ")");
        }
        if (out == null) throw new IOException("the data could not be opened (changed, or another user's)");
        return out;
    }

    // ---- the Google account's files ------------------------------------------------

    /** A plain JVM's test has no host to say who owns the account: it says so here. Counts
     *  only where no host answers (accountOwner()). */
    private static volatile boolean sOwnerForTest;

    public static void setAccountOwnerForTest(boolean on) { sOwnerForTest = on; }

    /** Whether this process holds the Google account, as Play services and system_server
     *  do on a device: the host's answer, from how the process was started. */
    public static boolean accountOwner() {
        try {
            return nativeAccountOwner();
        } catch (UnsatisfiedLinkError e) {
            return sOwnerForTest;   // no host: a test on a plain JVM
        }
    }

    /** {@link #seal} for a file of the Google account's. Throws anywhere but in the
     *  account's owner. */
    public static byte[] sealAccount(byte[] plain) throws IOException {
        if (!accountOwner()) throw new IOException("only the account's owner writes the account's files");
        Codec c = sCodec;
        if (c != null) return c.seal(plain);
        byte[] out;
        try {
            out = nativeSealAccount(plain);
        } catch (UnsatisfiedLinkError e) {
            throw new IOException("no data protection in this process (" + e.getMessage() + ")");
        }
        if (out == null) throw new IOException("Windows refused to protect the data");
        return out;
    }

    /** {@link #unseal} for a file of the Google account's. Throws anywhere but in the
     *  account's owner. {@code older[0]} is set when the file is one an earlier Win.apk
     *  sealed as every sealed file was: the caller writes it again, as the account's. */
    public static byte[] unsealAccount(byte[] sealed, boolean[] older) throws IOException {
        if (!accountOwner()) throw new IOException("only the account's owner opens the account's files");
        Codec c = sCodec;
        if (c != null) return c.unseal(sealed);
        byte[] out;
        try {
            out = nativeUnsealAccount(sealed, older);
        } catch (UnsatisfiedLinkError e) {
            throw new IOException("no data protection in this process (" + e.getMessage() + ")");
        }
        if (out == null) throw new IOException("the data could not be opened (changed, or another user's)");
        return out;
    }

    private static native boolean nativeAccountOwner();
    private static native byte[] nativeSealAccount(byte[] plain);
    private static native byte[] nativeUnsealAccount(byte[] sealed, boolean[] older);
    private static native byte[] nativeSeal(byte[] plain);
    private static native byte[] nativeUnseal(byte[] sealed);
}

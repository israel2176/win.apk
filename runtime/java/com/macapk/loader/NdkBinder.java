package com.macapk.loader;

import android.os.BadParcelableException;
import android.os.Binder;
import android.os.DeadObjectException;
import android.os.IBinder;
import android.os.Parcel;
import android.os.ParcelFileDescriptor;
import android.os.RemoteException;
import java.io.FileDescriptor;
import java.lang.ref.Cleaner;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.NoSuchElementException;
import java.util.WeakHashMap;

/**
 * The Java side of the NDK's libbinder_ndk (windows/host/ndk_binder.cpp). An instance is the IBinder that Java code
 * and other processes see of a binder made in native code (AIBinder_new), as BinderProxy is on a device; the static
 * methods are what native code asks of a Java binder.
 */
public final class NdkBinder extends Binder {
    // utils/Errors.h, android/binder_status.h
    static final int OK = 0;
    static final int UNKNOWN_ERROR = Integer.MIN_VALUE;
    static final int NO_MEMORY = -12;
    static final int INVALID_OPERATION = -38;
    static final int BAD_VALUE = -22;
    static final int BAD_TYPE = UNKNOWN_ERROR + 1;
    static final int NAME_NOT_FOUND = -2;
    static final int PERMISSION_DENIED = -1;
    static final int DEAD_OBJECT = -32;
    static final int BAD_INDEX = -75;
    static final int NOT_ENOUGH_DATA = -61;
    static final int UNKNOWN_TRANSACTION = -74;
    static final int UNEXPECTED_NULL = UNKNOWN_ERROR + 8;

    private static final int EXTENSION_TRANSACTION = ('_' << 24) | ('E' << 16) | ('X' << 8) | 'T';

    private static final Cleaner CLEANER = Cleaner.create();

    private final long mBinder;

    /** The IBinder of the native binder, which holds one strong reference to it until it is collected. */
    static NdkBinder make(long binder, String descriptor) {
        final NdkBinder b = new NdkBinder(binder, descriptor);
        CLEANER.register(b, () -> nativeRelease(binder));
        return b;
    }

    private NdkBinder(long binder, String descriptor) {
        super(descriptor);
        mBinder = binder;
    }

    /** The native binder behind an IBinder, or 0 for one made in Java or in another process. */
    static long nativeOf(IBinder b) {
        return b instanceof NdkBinder ? ((NdkBinder) b).mBinder : 0;
    }

    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
        if (code > LAST_CALL_TRANSACTION && code != EXTENSION_TRANSACTION) {
            return super.onTransact(code, data, reply, flags);
        }
        final int status = nativeTransact(mBinder, code, data, reply != null ? reply : Parcel.obtain(), flags);
        if (status == OK) return true;
        if (status == UNKNOWN_TRANSACTION) return false;
        throw exceptionFor(status);
    }

    /** What BinderProxy.transact throws for a status: android_util_Binder.cpp, signalExceptionForError. */
    private static RuntimeException exceptionFor(int status) throws RemoteException {
        switch (status) {
            case UNKNOWN_ERROR: return new RuntimeException("Unknown error");
            case NO_MEMORY: throw new OutOfMemoryError();
            case INVALID_OPERATION: return new UnsupportedOperationException();
            case BAD_VALUE:
            case BAD_TYPE: return new IllegalArgumentException();
            case BAD_INDEX: return new IndexOutOfBoundsException();
            case NAME_NOT_FOUND: return new NoSuchElementException();
            case PERMISSION_DENIED: return new SecurityException();
            case NOT_ENOUGH_DATA: return new android.os.ParcelFormatException("Not enough data");
            case UNEXPECTED_NULL: return new NullPointerException();
            case DEAD_OBJECT: throw new DeadObjectException();
            default:
                throw new RemoteException("Unknown binder error code. 0x" + Integer.toHexString(status));
        }
    }

    @Override
    protected void dump(FileDescriptor fd, java.io.PrintWriter out, String[] args) {
        out.flush();
        nativeDump(mBinder, NativeOs.fdOf(fd), args != null ? args : new String[0]);
    }

    // ---- what native code asks of a binder that is not its own ----

    static boolean isRemote(IBinder b) {
        return !(b instanceof Binder);
    }

    /** IBinder::transact: a binder_status_t. What a Java binder's onTransact throws goes into the reply
     *  (Binder.execTransact), as it does when the caller is another process. */
    static int transact(IBinder b, int code, Parcel data, Parcel reply, int flags) {
        try {
            return b.transact(code, data, reply, flags) ? OK : UNKNOWN_TRANSACTION;
        } catch (DeadObjectException e) {
            return DEAD_OBJECT;
        } catch (RemoteException | RuntimeException e) {
            if (isRemote(b)) return UNKNOWN_ERROR + 2;  // FAILED_TRANSACTION
            if ((flags & FLAG_ONEWAY) != 0) return OK;
            reply.setDataSize(0);
            reply.setDataPosition(0);
            try {
                reply.writeException(e);
            } catch (RuntimeException unsupported) {
                System.err.println("[win.apk] binder: " + b + " threw " + unsupported);
                return UNKNOWN_ERROR;
            }
            reply.setDataPosition(0);
            return OK;
        } finally {
            if (isRemote(b)) closeWritten(data);
        }
    }

    static String descriptorOf(IBinder b) {
        try {
            final String s = b.getInterfaceDescriptor();
            return s != null ? s : "";
        } catch (RemoteException e) {
            return "";
        }
    }

    static int dump(IBinder b, int fd, String[] args) {
        try (ParcelFileDescriptor pfd = ParcelFileDescriptor.fromFd(fd)) {
            b.dump(pfd.getFileDescriptor(), args);
            return OK;
        } catch (DeadObjectException e) {
            return DEAD_OBJECT;
        } catch (RemoteException | java.io.IOException | RuntimeException e) {
            return UNKNOWN_ERROR;
        }
    }

    private static final class Death implements IBinder.DeathRecipient {
        final long link;

        Death(long link) { this.link = link; }

        @Override
        public void binderDied() { nativeDied(link); }
    }

    /** A death link of a remote binder; null when it is dead already. */
    static Object linkToDeath(IBinder b, long link) {
        final Death death = new Death(link);
        try {
            b.linkToDeath(death, 0);
            return death;
        } catch (RemoteException e) {
            return null;
        }
    }

    static int unlinkToDeath(IBinder b, Object death) {
        try {
            return b.unlinkToDeath((Death) death, 0) && b.isBinderAlive() ? OK : DEAD_OBJECT;
        } catch (NoSuchElementException e) {
            return NAME_NOT_FOUND;
        }
    }

    // ---- a ParcelFileDescriptor in a parcel, as AIDL's Java code writes one ----

    private static final Map<Parcel, List<ParcelFileDescriptor>> sWritten = new WeakHashMap<>();

    private static void closeWritten(Parcel p) {
        final List<ParcelFileDescriptor> written;
        synchronized (sWritten) {
            written = sWritten.remove(p);
        }
        if (written == null) return;
        for (ParcelFileDescriptor pfd : written) {
            pfd.close();
        }
    }

    static int writeFd(Parcel p, int fd) {
        try {
            // The parcel holds the copy itself: whoever reads it in this process has it, and a parcel sent to
            // another one is done with it (transact).
            final ParcelFileDescriptor pfd = fd < 0 ? null : ParcelFileDescriptor.fromFd(fd);
            p.writeTypedObject(pfd, 0);
            if (pfd != null) {
                synchronized (sWritten) {
                    sWritten.computeIfAbsent(p, k -> new ArrayList<>()).add(pfd);
                }
            }
            return OK;
        } catch (java.io.IOException e) {
            return BAD_VALUE;
        }
    }

    /** The descriptor read, the caller's to close: -1 for none, -2 when what is there is not one. */
    static int readFd(Parcel p) {
        try {
            if (p.dataAvail() < 4) return -2;
            final int present = p.readInt();
            if (present == 0) return -1;
            final ParcelFileDescriptor pfd = ParcelFileDescriptor.CREATOR.createFromParcel(p);
            return pfd != null ? pfd.detachFd() : -2;
        } catch (BadParcelableException e) {
            return -2;
        }
    }

    private static native int nativeTransact(long binder, int code, Parcel data, Parcel reply, int flags);
    private static native void nativeDump(long binder, int fd, String[] args);
    private static native void nativeRelease(long binder);
    private static native void nativeDied(long link);
}
